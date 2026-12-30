function New-Zip([string]$Source, [string]$Output) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::CreateFromDirectory($Source,$Output,[IO.Compression.CompressionLevel]::Optimal,$false)
    $archive = [IO.Compression.ZipFile]::OpenRead($Output)
    try {
        if ($archive.Entries.Count -eq 0) { throw "The ZIP is empty: $Output" }
    } finally { $archive.Dispose() }
}

function Assert-ArchiveHash([string]$Path, [string]$Expected) {
    if ((Get-Sha256 $Path) -ne $Expected) {
        throw "SHA-256 mismatch: $Path"
    }
}

function New-DistributionSources([string]$Job, [string]$QtSource) {
    $stage = Join-Path $Job 'sources'
    New-Directory $stage
    $qtCopy = Join-Path $stage 'qtbase-everywhere-opensource-src-5.15.19.tar.xz'
    [IO.File]::Copy($QtSource,$qtCopy)
    Assert-ArchiveHash $qtCopy $qtSourceHash
    $libraw = Join-Path $stage 'LibRaw-0.22.3.tar.gz'
    $cachedLibRaw = Join-Path (Get-BuildPath (@(Get-Configurations | Where-Object Name -eq 'Windows-x64-Release')[0])) '_deps/libraw-subbuild/libraw-populate-prefix/src/LibRaw-0.22.3.tar.gz'
    if (Test-Path -LiteralPath $cachedLibRaw -PathType Leaf) {
        [IO.File]::Copy($cachedLibRaw,$libraw)
    } else {
        $curl = Require-File (Find-Program 'curl.exe') 'Windows curl'
        Invoke-Tool $curl @('--fail','--location','--silent','--show-error','--max-time','120',
            'https://www.libraw.org/data/LibRaw-0.22.3.tar.gz','--output',$libraw) | Out-Host
    }
    Assert-ArchiveHash $libraw '789f3c33466210a1a0907f747a97c715d21bbf4af712f257fcbbd90111b227e4'
    foreach ($name in 'LICENSE','THIRD_PARTY_NOTICES.md','CMakeLists.txt','VERSION') {
        [IO.File]::Copy((Require-File (Join-Path $repoRoot $name) $name),(Join-Path $stage $name))
    }
    $tar = Require-File (Find-Program 'tar.exe') 'Windows tar'
    $licenses = Join-Path $Job 'qt-notices'
    New-Directory $licenses
    # The upstream tarball owns its member names. Extract only Qt's license texts.
    $listed = @(Invoke-Tool $tar @('-tf',$qtCopy))
    $members = @($listed | Where-Object { $_ -match '^[A-Za-z0-9_.-]+/LICENSE\.(LGPL3|GPL3)$' })
    if ($members.Count -ne 2) { throw 'Could not locate the Qt LGPL and GPL texts in the source archive.' }
    Invoke-Tool $tar (@('-xf',$qtCopy,'-C',$licenses) + $members) | Out-Host
    foreach ($member in $members) {
        $name = Split-Path -Leaf $member
        [IO.File]::Copy((Join-Path $licenses $member),(Join-Path $stage "QT-$name"))
    }
    $zip = Join-Path $Job 'Corresponding-source.zip'
    New-Zip $stage $zip
    return $zip
}

function Publish-Zip($Config, [string]$File) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [IO.Compression.ZipFile]::OpenRead($File)
    try {
        $entries = @($archive.Entries | ForEach-Object { $_.FullName.Replace('\','/') -replace '^\./','' })
        $files = if ($Config.Platform -eq 'Windows') {
            @('afterimage.exe','afterimage-libraw.dll','Qt5Core.dll','Qt5Gui.dll','Qt5Widgets.dll','vcruntime140.dll',
                'plugins/platforms/qwindows.dll','plugins/platforms/qoffscreen.dll','plugins/imageformats/qjpeg.dll')
        } else {
            @('afterimage','bin/afterimage','lib/libafterimage-libraw.so','lib/libQt5Core.so.5',
                'plugins/platforms/libqxcb.so','plugins/platforms/libqoffscreen.so','plugins/imageformats/libqjpeg.so')
        }
        foreach ($expected in ($files + @('libraw-notices/LICENSE.CDDL','lcms-notices/LICENSE',
            'metadata-notices/Adobe-XMP.txt','metadata-notices/RSA-MD5.txt','metadata-notices/Expat.txt',
            'metadata-notices/zlib.txt','metadata-notices/utf8proc.txt','sources/Corresponding-source.zip',
            'LICENSE','THIRD_PARTY_NOTICES.md','VERSION','QUICK-START.md','README.txt'))) {
            if ($entries -notcontains $expected) { throw "Package is missing $expected." }
        }
        if ($entries -match '(^|/)afterimage-(tests|qt-probe|qt-shell-test|mvp-qualification)(\.exe)?$') {
            throw 'An end-user package contains a test executable.'
        }
    } finally { $archive.Dispose() }
    $output = Join-Path $repoRoot 'out/packages'
    New-Directory $output
    $version = (Get-Content -LiteralPath (Join-Path $repoRoot 'VERSION') -Raw).Trim()
    if ($version -notmatch '^\d+\.\d+\.\d+(?:-[A-Za-z0-9.-]+)?$') { throw 'Invalid package version.' }
    $filename = 'afterimage-' + $version + '-' + $Config.Name + '-' + [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss') + '-' +
        [guid]::NewGuid().ToString('N').Substring(0,8) + '.zip'
    $destination = Join-Path $output $filename
    [IO.File]::Move($File,$destination)
    Write-Host "Package: $destination"
}

function Add-WindowsRuntime([string]$Stage) {
    $redist = Join-Path $settings.VisualStudio 'VC/Redist/MSVC'
    $candidates = @(Get-ChildItem -LiteralPath $redist -Directory -Filter '14.29.*' | Sort-Object Name -Descending)
    foreach ($version in $candidates) {
        $directory = Join-Path $version.FullName 'x64/Microsoft.VC142.CRT'
        if (-not (Test-Path -LiteralPath (Join-Path $directory 'vcruntime140.dll'))) { continue }
        foreach ($dll in Get-ChildItem -LiteralPath $directory -File -Filter '*.dll') {
            [IO.File]::Copy($dll.FullName,(Join-Path $Stage $dll.Name))
        }
        return
    }
    throw 'Install the v142 Release redistributable files in Build Tools before packaging.'
}

function Package-Windows($Config, [string]$Job, [string]$Sources) {
    Test-Windows $Config
    $qt = Get-QtPrefix $Config
    $build = Get-BuildPath $Config
    $stage = Join-Path $Job 'app'
    foreach ($folder in 'sources','libraw-notices','lcms-notices','metadata-notices','plugins/platforms','plugins/imageformats') {
        New-Directory (Join-Path $stage $folder)
    }
    foreach ($file in 'afterimage.exe','afterimage-libraw.dll','libraw-notices/COPYRIGHT','libraw-notices/LICENSE.CDDL',
        'lcms-notices/LICENSE','metadata-notices/Adobe-XMP.txt','metadata-notices/RSA-MD5.txt',
        'metadata-notices/Expat.txt','metadata-notices/zlib.txt','metadata-notices/utf8proc.txt') {
        [IO.File]::Copy((Require-File (Join-Path $build $file) $file),(Join-Path $stage $file))
    }
    foreach ($dll in 'Qt5Core.dll','Qt5Gui.dll','Qt5Widgets.dll') {
        [IO.File]::Copy((Require-File (Join-Path $qt "bin/$dll") $dll),(Join-Path $stage $dll))
    }
    foreach ($plugin in 'platforms/qwindows.dll','platforms/qoffscreen.dll','imageformats/qjpeg.dll') {
        [IO.File]::Copy((Require-File (Join-Path $qt "plugins/$plugin") $plugin),(Join-Path $stage "plugins/$plugin"))
    }
    Add-WindowsRuntime $stage
    foreach ($binary in Get-ChildItem -LiteralPath $stage -File -Recurse) {
        if ($binary.Extension -in @('.dll','.exe') -and (Get-ExecutableArchitecture $binary.FullName) -ne 'x64') {
            throw "Expected an x64 Windows package binary: $($binary.Name)"
        }
    }
    [IO.File]::Copy($Sources,(Join-Path $stage 'sources/Corresponding-source.zip'))
    Copy-Item -LiteralPath (Join-Path $build 'libraw-compat') -Destination (Join-Path $stage 'sources/modified-libraw-files') -Recurse
    foreach ($name in 'LICENSE','THIRD_PARTY_NOTICES.md','VERSION') {
        [IO.File]::Copy((Join-Path $repoRoot $name),(Join-Path $stage $name))
    }
    [IO.File]::Copy((Join-Path $repoRoot 'docs/package-quick-start.md'),(Join-Path $stage 'QUICK-START.md'))
    Set-Content -LiteralPath (Join-Path $stage 'qt.conf') -Encoding ASCII -Value @('[Paths]','Prefix=.','Plugins=plugins')
    Set-Content -LiteralPath (Join-Path $stage 'README.txt') -Encoding ASCII -Value @(
        ('Afterimage ' + (Get-Content -LiteralPath (Join-Path $repoRoot 'VERSION') -Raw).Trim() + ' - Windows x64'),
        'Extract the ZIP and run afterimage.exe. See QUICK-START.md.',
        'Windows 7 SP1 requires its installed Universal CRT.',
        'Sources and third-party license notices are in the sources directory.')
    $zip = Join-Path $Job 'package.zip'
    New-Zip $stage $zip
    Publish-Zip $Config $zip
}

function Package-Linux($Config, [string]$Job, [string]$Sources) {
    $id = [guid]::NewGuid().ToString('N')
    $prepared = $false
    try {
        Use-Linux 'prepare' $Config.Mode $id
        $prepared = $true
        Use-Scp $settings.LinuxHost $settings.LinuxKey @($Sources,(Get-LinuxRemotePath "incoming/$id-sources.zip"))
        Use-Linux 'package' $Config.Mode $id
        $zip = Join-Path $Job 'package.zip'
        Use-Scp $settings.LinuxHost $settings.LinuxKey @((Get-LinuxRemotePath "jobs/job-$id/package.zip"),$zip)
        Publish-Zip $Config $zip
    } finally {
        if ($prepared) { Close-LinuxJob $Config $id }
    }
}

function Package-Configurations([object[]]$Configs) {
    foreach ($config in $Configs) {
        if ($config.Mode -ne 'Release' -or $config.Architecture -ne 'x64' -or
            $config.Platform -notin @('Windows','Linux') -or $config.Name -ne "$($config.Platform)-x64-Release") {
            throw 'Packages require Windows or Linux x64 Release builds.'
        }
    }
    if (-not (Confirm-Task 'Confirm the selected Qt SDKs were built from the official QtBase 5.15.19 archive without source changes?')) { return }
    $source = Get-QtSourceArchive
    $sourceJob = New-JobDirectory
    try {
        $sources = New-DistributionSources $sourceJob $source
        foreach ($config in $Configs) {
            $job = New-JobDirectory
            try {
                if ($config.Platform -eq 'Windows') { Package-Windows $config $job $sources }
                else { Package-Linux $config $job $sources }
            } finally { Remove-JobDirectory $job }
        }
    } finally { Remove-JobDirectory $sourceJob }
}
