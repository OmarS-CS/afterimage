function Get-SetupCandidates([string]$Field) {
    if ($settings.$Field) { $settings.$Field }
    if ($Field -eq 'VisualStudio') {
        Find-VisualStudio
        return
    }
    if ($Field -in @('QtX64','QtX86')) {
        $suffix = if ($Field -eq 'QtX64') { '_64' } else { '' }
        Join-Path ($env:SystemDrive + '\') "Qt/5.15.19/msvc2019$suffix"
        return
    }

    $exe = $Field.ToLowerInvariant() + '.exe'
    Find-Program $exe
    if ($settings.VisualStudio -and $Field -in @('CMake','Ninja')) {
        $bundle = Join-Path $settings.VisualStudio 'Common7/IDE/CommonExtensions/Microsoft/CMake'
        if ($Field -eq 'CMake') { Join-Path $bundle 'CMake/bin/cmake.exe' }
        else { Join-Path $bundle 'Ninja/ninja.exe' }
    }

    # A package can update the registry PATH without updating this console.
    foreach ($scope in 'User','Machine') {
        foreach ($directory in ([Environment]::GetEnvironmentVariable('Path',$scope) -split ';')) {
            if (-not $directory) { continue }
            $expanded = [Environment]::ExpandEnvironmentVariables($directory.Trim('" '))
            try {
                if ([IO.Path]::IsPathRooted($expanded)) { [IO.Path]::Combine($expanded,$exe) }
            } catch [ArgumentException] { continue }
        }
    }
    $programs = @(
        [Environment]::GetFolderPath('ProgramFiles')
        [Environment]::GetFolderPath('ProgramFilesX86')
        (Join-Path $env:LOCALAPPDATA 'Programs')
    )
    foreach ($directory in $programs) {
        switch ($Field) {
            'Git' { Join-Path $directory 'Git/cmd/git.exe' }
            'CMake' { Join-Path $directory 'CMake/bin/cmake.exe' }
            'Ninja' { Join-Path $directory 'WinGet/Links/ninja.exe' }
        }
    }
    if ($Field -eq 'Ninja') { Join-Path $env:LOCALAPPDATA 'Microsoft/WinGet/Links/ninja.exe' }
}

function Assert-SetupPath([string]$Field, [string]$Path) {
    switch ($Field) {
        'VisualStudio' { [void](Get-CompilerEnvironment 'x64' $Path) }
        'QtX64' { Assert-WindowsQtSdk $Path 'x64' }
        'QtX86' { Assert-WindowsQtSdk $Path 'x86' }
        default {
            $file = Require-File $Path $Field
            $version = Read-Tool $file @('--version')
            switch ($Field) {
                'Git' { if ($version -notmatch '^git version \d') { throw 'Expected Git for Windows.' } }
                'CMake' {
                    if ($version -notmatch '^cmake version ([0-9]+\.[0-9]+(?:\.[0-9]+)?)' -or
                        [version]$Matches[1] -lt [version]'3.16') { throw 'CMake 3.16 or later is required.' }
                    $ctest = Require-File (Join-Path (Split-Path -Parent $file) 'ctest.exe') 'CTest'
                    if ((Read-Tool $ctest @('--version')) -notmatch '^ctest version \d') { throw 'CTest could not be verified.' }
                }
                'Ninja' { if ($version -notmatch '^\d+\.\d+') { throw 'Expected Ninja.' } }
            }
        }
    }
}

function Find-SetupPath([string]$Field) {
    foreach ($path in Get-SetupCandidates $Field | Where-Object { $_ } | Select-Object -Unique) {
        if (-not (Test-Path -LiteralPath $path)) { continue }
        try {
            Assert-SetupPath $Field $path
            return (Get-Item -LiteralPath $path).FullName
        } catch { continue }
    }
    return ''
}

function Install-WinGetTool([string]$Package) {
    $winget = Find-Program 'winget.exe'
    if (-not $winget) { throw 'Windows Package Manager (WinGet) is unavailable in this session.' }
    Invoke-Tool $winget @('install','--id',$Package,'--exact','--source','winget','--no-upgrade','--silent',
        '--disable-interactivity','--accept-source-agreements','--accept-package-agreements') | Out-Host
}

function Install-V142BuildTools {
    $job = New-JobDirectory
    try {
        $bootstrapper = Join-Path $job 'vs_BuildTools.exe'
        $curl = Require-File (Find-Program 'curl.exe') 'Windows curl'
        Invoke-Tool $curl @('--fail','--location','--proto','=https','--proto-redir','=https',
            '--retry','2','--max-time','300','--output',$bootstrapper,
            'https://aka.ms/vs/17/release/vs_BuildTools.exe') | Out-Host
        $signature = Get-AuthenticodeSignature -LiteralPath $bootstrapper
        if ($signature.Status -ne 'Valid' -or
            $signature.SignerCertificate.Subject -notmatch '(^|,\s*)CN=Microsoft Corporation(,|$)') {
            throw 'The Build Tools installer does not have a valid Microsoft signature.'
        }

        $arguments = @('--passive','--wait','--norestart',
            '--add','Microsoft.VisualStudio.Workload.VCTools',
            '--add','Microsoft.VisualStudio.ComponentGroup.VC.Tools.142.x86.x64',
            '--add','Microsoft.VisualStudio.Component.Windows10SDK.19041')
        $locator = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio/Installer/vswhere.exe'
        if (Test-Path -LiteralPath $locator -PathType Leaf) {
            $existing = Invoke-Tool $locator @('-products','Microsoft.VisualStudio.Product.BuildTools',
                '-version','[17.0,18.0)','-latest','-property','installationPath') | Select-Object -First 1
            if ($existing) { $arguments = @('modify','--installPath',('"' + $existing.TrimEnd('\') + '"')) + $arguments }
        }
        $process = Start-Process -FilePath $bootstrapper -ArgumentList $arguments -Verb RunAs -Wait -PassThru -WindowStyle Hidden
        if ($process.ExitCode -eq 3010) { Write-Warning 'The Build Tools installer requested a restart.' }
        elseif ($process.ExitCode -ne 0) { throw "The Build Tools installer exited with code $($process.ExitCode)." }
    } finally {
        try { Remove-JobDirectory $job }
        catch { Write-Warning "Installer files retained at $job. $($_.Exception.Message)" }
    }
}

function Edit-SetupDependency([string]$Field, [string]$Label, [string]$AutomaticPrompt,
    [scriptblock]$Install, [string]$ManualHelp) {
    Write-Host ''
    try {
        $path = Find-SetupPath $Field
        $prompt = if ($path) { "Use detected $Label at '$path'?" } else { $AutomaticPrompt }
        if (Confirm-Task $prompt) {
            if (-not $path) {
                & $Install
                $path = Find-SetupPath $Field
                if (-not $path) { throw 'Setup did not find a verified installation.' }
            }
            Save-PathSetting $Field $path
            Write-Host "${Label}: $path"
            return
        }

        $default = if ($path) { $path } else { $settings.$Field }
        $manual = Read-SetupPath $Label $default $ManualHelp
        if ($manual) { Assert-SetupPath $Field $manual }
        Save-PathSetting $Field $manual
    } catch {
        Write-Warning "Setup for $Label stopped. $($_.Exception.Message)"
    }
}

function Edit-LocalSettings {
    Edit-SetupDependency 'Git' 'Git for Windows' 'Install Git for Windows with WinGet and accept its package terms?' `
        { Install-WinGetTool 'Git.Git' } 'Install Git for Windows from https://git-scm.com/download/win and select git.exe.'
    Edit-SetupDependency 'VisualStudio' 'MSVC v142 and a Windows SDK' 'Install standalone Build Tools with MSVC v142 and a Windows SDK (administrator approval may be required)?' `
        { Install-V142BuildTools } 'Install standalone Visual Studio Build Tools with the Desktop development with C++ workload, MSVC v142 (14.29), and a Windows SDK. Select the installation root.'
    Edit-SetupDependency 'CMake' 'CMake 3.16 or later' 'Install CMake and CTest with WinGet and accept the package terms?' `
        { Install-WinGetTool 'Kitware.CMake' } 'Install CMake with CTest from https://cmake.org/download/, or select the copy bundled with the C++ CMake tools component.'
    Edit-SetupDependency 'Ninja' 'Ninja' 'Install Ninja with WinGet and accept the package terms?' `
        { Install-WinGetTool 'Ninja-build.Ninja' } 'Install Ninja from https://github.com/ninja-build/ninja/releases, or select the copy bundled with the C++ CMake tools component.'

    Write-Host ''
    if (Confirm-Task 'Configure build parallelism?') {
        $value = Read-InputLine "Jobs [$($settings.Jobs)]"
        if ($value) {
            $count = 0
            if (-not [int]::TryParse($value,[ref]$count) -or $count -lt 1 -or $count -gt 64) {
                throw 'Jobs must be between 1 and 64.'
            }
            $previous = $settings.Jobs
            $settings.Jobs = $count
            try { Save-Settings } catch { $settings.Jobs = $previous; throw }
        }
    }
    foreach ($arch in 'x64','x86') {
        Edit-SetupDependency "Qt$arch" "QtBase 5.15.19 $arch" "Download and build QtBase for Windows $arch under its open-source terms?" `
            { Install-WindowsQt $arch } 'Select the install prefix of an existing shared QtBase 5.15.19 SDK for this architecture.'
    }
}
