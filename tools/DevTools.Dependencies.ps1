$qtSourceName = 'qtbase-everywhere-opensource-src-5.15.19.tar.xz'
$qtSourceHash = '51e91c73abacab81e64efd01bf95794e79c0e605ad80947a024769f0dd620a32'

function Get-QtSourceArchive {
    if ($settings.QtSourceArchive) {
        $archive = Require-File $settings.QtSourceArchive 'Selected QtBase source archive'
        Assert-ArchiveHash $archive $qtSourceHash
        return $archive
    }

    $downloads = Join-Path $stateRoot 'downloads'
    New-Directory $downloads
    $archive = Join-Path $downloads $qtSourceName
    Assert-PlainPath $archive
    if (Test-Path -LiteralPath $archive -PathType Leaf) {
        Assert-ArchiveHash $archive $qtSourceHash
        return $archive
    }

    $temporary = $archive + '.' + [guid]::NewGuid().ToString('N') + '.part'
    $curl = Require-File (Find-Program 'curl.exe') 'Windows curl'
    $url = 'https://download.qt.io/archive/qt/5.15/5.15.19/submodules/' + $qtSourceName
    try {
        Write-Host 'Downloading QtBase 5.15.19 source.'
        Invoke-Tool $curl @('--fail','--location','--proto','=https','--proto-redir','=https',
            '--retry','2','--max-time','300','--output',$temporary,$url) | Out-Host
        Assert-ArchiveHash $temporary $qtSourceHash
        [IO.File]::Move($temporary,$archive)
    } finally {
        if (Test-Path -LiteralPath $temporary) { Remove-Item -LiteralPath $temporary }
    }
    return $archive
}

function Install-WindowsQt([string]$Architecture) {
    if (-not (Get-VsSetup $settings.VisualStudio)) { throw 'MSVC v142 is required to build QtBase.' }
    $config = [pscustomobject]@{ Architecture = $Architecture }
    $archive = Get-QtSourceArchive
    $tar = Require-File (Find-Program 'tar.exe') 'Windows tar'
    $subst = Require-File (Find-Program 'subst.exe') 'Windows subst'
    $job = New-JobDirectory
    $sdkParent = Join-Path $stateRoot 'qt'
    New-Directory $sdkParent
    $prefix = Join-Path $sdkParent "$Architecture-$([guid]::NewGuid().ToString('N'))"
    if ($prefix -match '["%!&|<>^]') { throw 'The Qt install path contains characters unsupported by its Windows configure script.' }

    $used = @([IO.DriveInfo]::GetDrives() | ForEach-Object { $_.Name.Substring(0,2) })
    $drive = 90..68 | ForEach-Object { ([char]$_).ToString() + ':' } |
        Where-Object { $used -notcontains $_ } | Select-Object -First 1
    if (-not $drive) { throw 'Qt requires an unused drive letter for short temporary build paths.' }
    $complete = $false
    Invoke-Tool $subst @($drive,$job)
    try {
        $source = "$drive\s"
        $build = "$drive\b"
        New-Directory $source
        New-Directory $build
        # Qt 5 generates headers with absolute source paths, so compile through a short drive alias.
        Write-Host "Extracting the verified QtBase source for Windows $Architecture."
        Invoke-Tool $tar @('-xf',$archive,'--strip-components','1','-C',$source) | Out-Host
        Require-File "$source\configure.bat" 'QtBase configure.bat' | Out-Null
        Invoke-WithCompiler $config {
            $make = Find-Program 'jom.exe'
            if (-not $make) { $make = Require-File (Find-Program 'nmake.exe') 'MSVC NMake' }
            $makeName = [IO.Path]::GetFileNameWithoutExtension($make)
            $parallel = if ($makeName -eq 'jom') { @('-j',[string]$settings.Jobs) } else { @() }
            $env:_CL_ = ($env:_CL_ + ' /Z7').Trim()
            foreach ($name in 'QMAKESPEC','XQMAKESPEC','QMAKEPATH','QMAKEFEATURES') {
                [Environment]::SetEnvironmentVariable($name,$null,'Process')
            }
            $options = '-opensource -confirm-license -debug-and-release -shared -platform win32-msvc ' +
                '-nomake examples -nomake tests -no-opengl -no-openssl -no-dbus -no-icu -no-sql-sqlite -qt-libjpeg'
            Push-Location -LiteralPath $build
            try {
                Write-Host "Configuring shared QtBase for Windows $Architecture."
                $command = "call $source\configure.bat -prefix `"$prefix`" -make-tool $makeName $options"
                Invoke-Tool $env:ComSpec @('/d','/c',$command) | Out-Host
                Write-Host "Building QtBase with $makeName."
                Invoke-Tool $make $parallel | Out-Host
                Invoke-Tool $make @('install') | Out-Host
            } finally { Pop-Location }
        }
        Assert-WindowsQtSdk $prefix $Architecture
        Save-PathSetting ('Qt' + $Architecture) $prefix
        Write-Host "QtBase is ready at $prefix"
        $complete = $true
    } finally {
        Invoke-Tool $subst @($drive,'/d')
        if ($complete) {
            try { Remove-JobDirectory $job }
            catch { Write-Warning "Qt build files retained at $job. $($_.Exception.Message)" }
        } else { Write-Warning "Qt build files retained at $job." }
    }
}

function Assert-WindowsQtSdk([string]$Prefix, [string]$Architecture) {
    Require-File (Join-Path $Prefix 'lib/cmake/Qt5/Qt5Config.cmake') 'Qt5Config.cmake' | Out-Null
    $qmake = Require-File (Join-Path $Prefix 'bin/qmake.exe') 'qmake'
    if ((Read-Tool $qmake @('-query','QT_VERSION')) -ne '5.15.19') { throw 'Expected QtBase 5.15.19.' }
    foreach ($suffix in '','d') {
        foreach ($name in "bin/Qt5Core$suffix.dll","bin/Qt5Gui$suffix.dll","bin/Qt5Widgets$suffix.dll",
            "plugins/platforms/qwindows$suffix.dll","plugins/platforms/qoffscreen$suffix.dll",
            "plugins/imageformats/qjpeg$suffix.dll") {
            $file = Require-File (Join-Path $Prefix $name) "Qt SDK file $name"
            if ((Get-ExecutableArchitecture $file) -ne $Architecture) {
                throw "Architecture mismatch in Qt SDK file $name."
            }
        }
    }
}

function Install-LinuxQt {
    $id = [guid]::NewGuid().ToString('N')
    $prefix = "~/.cache/darkroom-dev/$($settings.WorkspaceId)/qt/$id"
    Use-Linux 'qt-check' 'Release' $id $prefix
    $archive = Get-QtSourceArchive
    Use-Linux 'prepare' 'Release' $id $prefix
    try {
        Use-Scp $settings.LinuxHost $settings.LinuxKey @($archive,(Get-LinuxRemotePath "incoming/$id.tar"))
        Use-Linux 'qt-build' 'Release' $id $prefix
    } catch {
        Write-Warning "Any uploaded Qt archive and build files are retained on the Linux VM for job $id."
        throw
    }
    Save-PathSetting 'LinuxQt' $prefix
    Close-LinuxJob ([pscustomobject]@{ Mode = 'Release' }) $id
    Write-Host "QtBase is ready at $prefix"
}

function Install-Qt([string[]]$Names) {
    $choices = @('Windows-x64','Windows-x86')
    if (Test-VMSshConfigured 'Linux') { $choices += 'Linux-x64' }
    $targets = @(Select-Options $choices $Names)
    if (-not $targets.Count) { return }
    if (-not (Confirm-Task 'Download and compile QtBase 5.15.19 under its open-source terms for the selected targets?')) { return }
    foreach ($target in $targets) {
        if ($target -eq 'Linux-x64') { Install-LinuxQt }
        else { Install-WindowsQt ($target -replace '^Windows-','') }
    }
}
