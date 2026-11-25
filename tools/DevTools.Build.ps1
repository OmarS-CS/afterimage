function Get-Configurations {
    foreach ($arch in 'x64','x86') {
        foreach ($mode in 'Debug','Release') {
            [pscustomobject]@{ Name = "Windows-$arch-$mode"; Platform = 'Windows'; Architecture = $arch; Mode = $mode }
        }
    }
    if (Test-VMConfigured 'Linux') {
        foreach ($mode in 'Debug','Release') {
            [pscustomobject]@{ Name = "Linux-x64-$mode"; Platform = 'Linux'; Architecture = 'x64'; Mode = $mode }
        }
    }
}

function Get-BuildPath($Config) {
    $path = Join-Path $stateRoot "build/$($Config.Name)"
    Assert-PlainPath $path
    if (Test-Path -LiteralPath $path) {
        $marker = Join-Path $path '.darkroom-build'
        Assert-PlainPath $marker
        if (-not (Test-Path -LiteralPath $marker -PathType Leaf) -or
            (Get-Content -LiteralPath $marker -Raw).Trim() -ne $settings.WorkspaceId) {
            throw "The tool does not own this build directory: $path"
        }
    }
    return $path
}

function Get-QtPrefix($Config) {
    $prefix = $settings.("Qt" + $Config.Architecture)
    if (-not $prefix) { throw "Configure the $($Config.Architecture) QtBase SDK first." }
    $debugSuffix = if ($Config.Mode -eq 'Debug') { 'd' } else { '' }
    Require-File (Join-Path $prefix 'lib/cmake/Qt5/Qt5Config.cmake') 'Qt5Config.cmake' | Out-Null
    $core = Require-File (Join-Path $prefix "bin/Qt5Core$debugSuffix.dll") 'Matching Qt Core'
    if ((Get-ExecutableArchitecture $core) -ne $Config.Architecture) {
        throw "The Qt SDK at $prefix has the wrong architecture."
    }
    $qmake = Require-File (Join-Path $prefix 'bin/qmake.exe') 'qmake'
    if ((Read-Tool $qmake @('-query','QT_VERSION')) -ne '5.15.19') {
        throw 'The Qt SDK must be version 5.15.19.'
    }
    return $prefix
}

function Get-CompilerEnvironment([string]$Architecture, [string]$Root = $settings.VisualStudio) {
    $setup = Get-VsSetup $Root
    if (-not $setup) { throw 'Configure Build Tools with MSVC v142 first.' }
    if ($setup -match '["%&|<>^!]') { throw 'The Build Tools path cannot be passed safely to cmd.' }
    $arch = if ($Architecture -eq 'x64') { 'x64' } else { 'x64_x86' }
    $command = 'call "' + $setup + '" ' + $arch + ' -vcvars_ver=14.29 >nul && set'
    $variables = @{}
    foreach ($line in (Invoke-Tool $env:ComSpec @('/d','/c',$command))) {
        if ($line -match '^([^=]+)=(.*)$') { $variables[$Matches[1]] = $Matches[2] }
    }
    if ($variables['VCToolsVersion'] -notmatch '^14\.29\.') {
        throw 'Build Tools did not select MSVC v142 (14.29).'
    }
    $sdk = $variables['WindowsSdkDir']
    $sdkVersion = ([string]$variables['WindowsSDKVersion']).TrimEnd('\')
    if (-not $sdk -or -not $sdkVersion) { throw 'Install a Windows SDK for the v142 toolchain.' }
    foreach ($path in "Include/$sdkVersion/um/Windows.h","Include/$sdkVersion/ucrt/corecrt.h",
        "Lib/$sdkVersion/um/x64/kernel32.lib","Lib/$sdkVersion/um/x86/kernel32.lib") {
        if (-not (Test-Path -LiteralPath (Join-Path $sdk $path) -PathType Leaf)) {
            throw "The Windows SDK is incomplete. Missing $path."
        }
    }
    return $variables
}

function Invoke-WithCompiler($Config, [scriptblock]$Work) {
    $variables = Get-CompilerEnvironment $Config.Architecture
    $saved = [Environment]::GetEnvironmentVariables('Process')
    try {
        foreach ($name in $variables.Keys) {
            [Environment]::SetEnvironmentVariable($name,$variables[$name],'Process')
        }
        & $Work
    } finally {
        foreach ($name in [Environment]::GetEnvironmentVariables('Process').Keys) {
            if (-not $saved.Contains($name)) { [Environment]::SetEnvironmentVariable($name,$null,'Process') }
        }
        foreach ($name in $saved.Keys) { [Environment]::SetEnvironmentVariable($name,$saved[$name],'Process') }
    }
}

function Initialize-WindowsBuild($Config, [string]$Build, [string]$Qt) {
    $cmake = Require-File $settings.CMake 'CMake'
    $ninja = Require-File $settings.Ninja 'Ninja'
    if (-not (Test-Path -LiteralPath $Build)) {
        New-Directory $Build
        [IO.File]::WriteAllText((Join-Path $Build '.darkroom-build'),$settings.WorkspaceId)
    }
    Invoke-Tool $cmake @('-S',$repoRoot,'-B',$Build,'-G','Ninja',"-DCMAKE_MAKE_PROGRAM:FILEPATH=$ninja",
        "-DCMAKE_BUILD_TYPE:STRING=$($Config.Mode)","-DQt5_DIR:PATH=$Qt/lib/cmake/Qt5",
        '-DDARKROOM_BUILD_TESTS:BOOL=ON')
    Assert-WindowsCache $Config $Build $Qt
}

function Assert-WindowsCache($Config, [string]$Build, [string]$Qt) {
    $cacheFile = Require-File (Join-Path $Build 'CMakeCache.txt') 'Configured build'
    Assert-PlainPath $cacheFile
    $cache = Get-Content -LiteralPath $cacheFile
    foreach ($value in "CMAKE_BUILD_TYPE:STRING=$($Config.Mode)",'CMAKE_GENERATOR:INTERNAL=Ninja',
        'DARKROOM_BUILD_TESTS:BOOL=ON','CMAKE_PROJECT_NAME:STATIC=Darkroom') {
        if ($cache -notcontains $value) { throw "Build settings differ. Reconfigure $($Config.Name)." }
    }
    # Ninja's MSVC generator can store an 8.3 alias for an otherwise identical path.
    $fileSystem = New-Object -ComObject Scripting.FileSystemObject
    $paths = @{
        'Qt5_DIR:PATH' = Join-Path $Qt 'lib/cmake/Qt5'
        'CMAKE_HOME_DIRECTORY:INTERNAL' = $repoRoot
        'CMAKE_MAKE_PROGRAM:FILEPATH' = $settings.Ninja
    }
    foreach ($key in $paths.Keys) {
        $entry = $cache | Where-Object { $_.StartsWith($key + '=') } | Select-Object -First 1
        if (-not $entry) { throw "CMake cache is missing $key. Reconfigure $($Config.Name)." }
        $actual = $entry.Substring($key.Length + 1).Replace('/','\')
        $expected = $paths[$key].Replace('/','\')
        if ($actual -eq $expected) { continue }
        $matchesPath = if ($key -eq 'CMAKE_MAKE_PROGRAM:FILEPATH') {
            $fileSystem.FileExists($actual) -and $fileSystem.GetFile($actual).ShortPath -eq $fileSystem.GetFile($expected).ShortPath
        } else {
            $fileSystem.FolderExists($actual) -and $fileSystem.GetFolder($actual).ShortPath -eq $fileSystem.GetFolder($expected).ShortPath
        }
        if (-not $matchesPath) { throw "$key changed. Reconfigure $($Config.Name)." }
    }
}

function Save-WindowsBinaries($Config, [string]$Build) {
    $files = @('darkroom.exe','darkroom-libraw.dll','darkroom-tests.exe','darkroom-qt-probe.exe','darkroom-qt-shell-test.exe') |
        Where-Object { Test-Path -LiteralPath (Join-Path $Build $_) -PathType Leaf }
    if (-not $files) { return }
    $backup = Join-Path $stateRoot ('recovery/' + $Config.Name + '-binaries-' + [guid]::NewGuid().ToString('N'))
    New-Directory $backup
    foreach ($file in $files) {
        $source = Join-Path $Build $file
        Assert-PlainPath $source
        [IO.File]::Copy($source,(Join-Path $backup $file))
    }
    Write-Host "Previous binaries: $backup"
}

function Build-Windows($Config) {
    $qt = Get-QtPrefix $Config
    $build = Get-BuildPath $Config
    $cmake = Require-File $settings.CMake 'CMake'
    Invoke-WithCompiler $Config {
        if (Test-Path -LiteralPath $build) { Assert-PlainTree $build }
        if (-not (Test-Path -LiteralPath (Join-Path $build 'CMakeCache.txt'))) {
            Initialize-WindowsBuild $Config $build $qt
        } else {
            Assert-WindowsCache $Config $build $qt
        }
        Require-File (Join-Path $build 'build.ninja') 'Generated Ninja build. Reconfigure if generation failed' | Out-Null
        Save-WindowsBinaries $Config $build
        $ready = Join-Path $build '.darkroom-ready'
        if (Test-Path -LiteralPath $ready) { [void](Move-ToRecovery $ready ($Config.Name + '-ready')) }
        Invoke-Tool $cmake @('--build',$build,'--parallel',[string]$settings.Jobs)
        foreach ($name in 'darkroom.exe','darkroom-libraw.dll','darkroom-tests.exe','darkroom-qt-probe.exe','darkroom-qt-shell-test.exe') {
            if ((Get-ExecutableArchitecture (Join-Path $build $name)) -ne $Config.Architecture) {
                throw "Architecture mismatch in $name"
            }
        }
        [IO.File]::WriteAllText($ready,'built')
    }
}

function Configure-Windows($Config) {
    $qt = Get-QtPrefix $Config
    Require-File $settings.CMake 'CMake' | Out-Null
    Require-File $settings.Ninja 'Ninja' | Out-Null
    $build = Get-BuildPath $Config
    Invoke-WithCompiler $Config {
        $backup = Move-ToRecovery $build ($Config.Name + '-tree')
        try {
            Initialize-WindowsBuild $Config $build $qt
        } catch {
            if (Test-Path -LiteralPath $build) { [void](Move-ToRecovery $build ($Config.Name + '-failed')) }
            if ($backup) { [IO.Directory]::Move($backup,$build) }
            throw
        }
    }
}

function Test-Windows($Config) {
    $qt = Get-QtPrefix $Config
    $build = Get-BuildPath $Config
    Assert-WindowsCache $Config $build $qt
    Assert-PlainTree $build
    Require-File (Join-Path $build '.darkroom-ready') 'Successful build' | Out-Null
    $ctest = Require-File (Join-Path (Split-Path -Parent $settings.CMake) 'ctest.exe') 'CTest'
    $job = New-JobDirectory
    $oldTemp = $env:TEMP
    $oldTmp = $env:TMP
    $testFailed = $false
    try {
        $env:TEMP = (New-Object -ComObject Scripting.FileSystemObject).GetFolder($job).ShortPath
        $env:TMP = $env:TEMP
        Push-Location -LiteralPath $build
        try {
            $listing = Read-Tool $ctest @('-N')
            if ($listing -notmatch 'DarkroomQt\.OffscreenSmoke' -or $listing -notmatch 'DarkroomQt\.CatalogLifecycle') {
                throw 'CTest did not discover the Qt tests.'
            }
            Invoke-Tool $ctest @('--output-on-failure')
        } finally { Pop-Location }
    } catch {
        $testFailed = $true
        throw
    } finally {
        $env:TEMP = $oldTemp
        $env:TMP = $oldTmp
        try { Remove-JobDirectory $job }
        catch {
            if (-not $testFailed) { throw }
            Write-Warning "Test files retained at $job. $($_.Exception.Message)"
        }
    }
}

function Restore-WindowsBuild($Config) {
    $build = Get-BuildPath $Config
    $directory = Join-Path $stateRoot 'recovery'
    if (-not (Test-Path -LiteralPath $directory)) { Write-Host 'There are no recovery copies.'; return }
    Assert-PlainPath $directory
    $trees = @(Get-ChildItem -LiteralPath $directory -Directory -Filter "$($Config.Name)-tree-*" |
        Sort-Object LastWriteTime -Descending)
    if ($trees.Count -eq 0) { Write-Host 'There are no recovery copies for this configuration.'; return }
    Clear-MenuScreen
    try {
        $numbers = @(for ($i = 1; $i -le $trees.Count; $i++) {
            Write-Host ("{0}. {1}" -f $i,$trees[$i - 1].FullName)
            [string]$i
        })
        Write-Host 'Enter the recovery copy number, or E to cancel.'
        $choice = Read-MenuOption ($numbers + 'E') -NumberInput
        if ($choice -eq 'E') { return }
        $source = $trees[[int]$choice - 1].FullName
        Assert-PlainPath $source
        if ((Get-Content -LiteralPath (Join-Path $source '.darkroom-build') -Raw).Trim() -ne $settings.WorkspaceId) {
            throw 'The recovery copy belongs to a different workspace.'
        }
        if (-not (Confirm-Task "Restore $($Config.Name) and keep the current tree in recovery?")) { return }
    } finally {
        Clear-MenuScreen
    }
    New-Directory (Split-Path -Parent $build)
    $previous = Move-ToRecovery $build ($Config.Name + '-tree')
    try { [IO.Directory]::Move($source,$build) }
    catch {
        if ($previous) { [IO.Directory]::Move($previous,$build) }
        throw
    }
}
