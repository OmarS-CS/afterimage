function Confirm-Task([string]$Prompt) {
    $answer = Read-MenuOption @('Y','N','YES','NO') -Prompt "$Prompt [y/N]" -EscapeOption 'N' -DefaultOption 'N'
    Write-Host ''
    return $answer -match '^(y|yes)$'
}

function Clear-MenuScreen {
    if (-not [Console]::IsInputRedirected -and -not [Console]::IsOutputRedirected) {
        Clear-Host
    }
}

function Invoke-MenuAction([scriptblock]$Work) {
    Write-Host ''
    try {
        & $Work
    } catch {
        [Console]::Error.WriteLine($_.Exception.Message)
        Write-Host 'The selected action stopped.'
    } finally {
        if (-not [Console]::IsInputRedirected -and -not [Console]::IsOutputRedirected) {
            Write-Host ''
            Write-Host 'Press any key to continue...' -NoNewline
            [void][Console]::ReadKey($true)
            Clear-MenuScreen
        }
    }
}

function Read-InputLine([string]$Prompt) {
    $line = if ([Console]::IsInputRedirected) { [Console]::ReadLine() } else { Read-Host $Prompt }
    if ($null -ne $line) { Write-Host '' }
    return $line
}

function Read-MenuOption([string[]]$Options, [string]$Prompt = 'Select an option',
    [string]$EscapeOption = 'E', [string]$DefaultOption, [switch]$NumberInput) {
    if ([Console]::IsInputRedirected) {
        while ($true) {
            $line = [Console]::ReadLine()
            if ($null -eq $line) { return $EscapeOption }
            $answer = $line.Trim()
            if ($Options -contains $answer) {
                if ($NumberInput) { Write-Host '' }
                return $answer
            }
            if (-not $answer -and $DefaultOption) { return $DefaultOption }
        }
    }

    Write-Host "${Prompt}: " -NoNewline
    $number = ''
    while ($true) {
        $key = [Console]::ReadKey($true)
        if ($key.Modifiers -band ([ConsoleModifiers]::Alt -bor [ConsoleModifiers]::Control)) { continue }
        if ($key.Key -eq 'Escape') { Write-Host ''; return $EscapeOption }
        if ($key.Key -eq 'Enter') {
            if ($number -and $Options -contains $number) {
                Write-Host ''
                Write-Host ''
                return $number
            }
            if (-not $number -and $DefaultOption) { Write-Host ''; return $DefaultOption }
            continue
        }
        if ($NumberInput -and $key.Key -eq 'Backspace' -and $number) {
            $number = $number.Substring(0,$number.Length - 1)
            Write-Host "`b `b" -NoNewline
            continue
        }

        $character = [string]$key.KeyChar
        if ($NumberInput -and $character -match '^[0-9]$') {
            $candidate = $number + $character
            if ($Options -like "$candidate*") {
                $number = $candidate
                Write-Host $character -NoNewline
            }
        } elseif ($Options -contains $character) {
            Write-Host $character
            return $character
        }
    }
}

function Require-File([string]$Path, [string]$Description) {
    if (-not $Path -or -not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "$Description is missing. See Configuration."
    }
    return (Get-Item -LiteralPath $Path).FullName
}

function Find-Program([string]$Name) {
    $program = Get-Command $Name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($program) { return $program.Source }
    return ''
}

function Invoke-Tool([string]$Program, [string[]]$Arguments, [string]$InputText) {
    # In Windows PowerShell, redirected native stderr can otherwise interrupt cleanup.
    $ErrorActionPreference = 'Continue'
    if ($PSBoundParameters.ContainsKey('InputText')) {
        $InputText | & $Program @Arguments
    } else {
        & $Program @Arguments
    }
    $code = $LASTEXITCODE
    if ($code -ne 0) {
        $failure = [InvalidOperationException]::new("$(Split-Path -Leaf $Program) exited with code $code.")
        $failure.Data['ExitCode'] = $code
        throw $failure
    }
}

function Read-Tool([string]$Program, [string[]]$Arguments) {
    $result = Invoke-Tool $Program $Arguments
    return ($result -join [Environment]::NewLine).Trim()
}

function Get-Sha256([string]$Path) {
    $stream = [IO.File]::OpenRead($Path)
    try {
        $algorithm = [Security.Cryptography.SHA256]::Create()
        try { return [BitConverter]::ToString($algorithm.ComputeHash($stream)).Replace('-','') }
        finally { $algorithm.Dispose() }
    } finally { $stream.Dispose() }
}

function Assert-PlainPath([string]$Path) {
    for ($current = [IO.Path]::GetFullPath($Path); $current; $current = [IO.Path]::GetDirectoryName($current)) {
        $item = Get-Item -Force -LiteralPath $current -ErrorAction SilentlyContinue
        if ($item -and ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "The tool cannot manage a path through a reparse point: $current"
        }
    }
}

function New-Directory([string]$Path) {
    Assert-PlainPath $Path
    [void][IO.Directory]::CreateDirectory($Path)
}

function Move-RecoveryPath([string]$Source, [string]$Destination) {
    if (Test-Path -LiteralPath $Source -PathType Container) {
        [IO.Directory]::Move($Source, $Destination)
    } else {
        [IO.File]::Move($Source, $Destination)
    }
}

function Move-ToRecovery([string]$Path, [string]$Label) {
    Assert-PlainPath $Path
    if (-not (Test-Path -LiteralPath $Path)) { return }
    $backup = Join-Path $stateRoot ('recovery/' + $Label + '-' + [guid]::NewGuid().ToString('N'))
    New-Directory (Split-Path -Parent $backup)
    Move-RecoveryPath $Path $backup
    Write-Host "Recovery copy: $backup"
    return $backup
}

function Assert-PlainTree([string]$Path) {
    Assert-PlainPath $Path
    $pending = New-Object 'System.Collections.Generic.Stack[string]'
    $pending.Push($Path)
    while ($pending.Count) {
        $entry = Get-Item -Force -LiteralPath ($pending.Pop())
        if ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Managed files retained after finding a reparse point: $($entry.FullName)"
        }
        if ($entry.PSIsContainer) {
            Get-ChildItem -LiteralPath $entry.FullName -Force | ForEach-Object { $pending.Push($_.FullName) }
        }
    }
}

function Remove-JobDirectory([string]$Path) {
    $jobs = [IO.Path]::GetFullPath((Join-Path $stateRoot 'jobs'))
    $full = [IO.Path]::GetFullPath($Path)
    if ([IO.Path]::GetDirectoryName($full) -ne $jobs -or
        [IO.Path]::GetFileName($full) -notmatch '^job-[0-9a-f]{32}$') {
        throw "Invalid temporary job path: $Path"
    }
    Assert-PlainTree $full
    Remove-Item -LiteralPath $full -Force -Recurse
}

function New-JobDirectory {
    $path = Join-Path $stateRoot ('jobs/job-' + [guid]::NewGuid().ToString('N'))
    New-Directory $path
    return $path
}

function New-Settings {
    return [pscustomobject][ordered]@{
        Version = 1
        WorkspaceId = [guid]::NewGuid().ToString('N')
        Git = ''
        CMake = ''
        Ninja = ''
        VisualStudio = ''
        QtX86 = ''
        QtX64 = ''
        Jobs = [Math]::Min(8, [Environment]::ProcessorCount)
        LinuxHost = ''
        LinuxKey = ''
        LinuxQt = ''
        LinuxDisabled = $false
        Win7Host = ''
        Win7Key = ''
        Win7Disabled = $false
        QtSourceArchive = ''
    }
}

function Read-Settings {
    Assert-PlainPath $settingsPath
    $data = Get-Content -LiteralPath $settingsPath -Raw | ConvertFrom-Json
    $defaults = New-Settings
    if (-not $data -or $data.Version -ne 1 -or $data.WorkspaceId -cnotmatch '^[a-f0-9]{32}$') {
        throw "Invalid developer settings. Restore a previous copy or rename $settingsPath."
    }
    foreach ($property in $defaults.PSObject.Properties) {
        $saved = $data.PSObject.Properties[$property.Name]
        if ($property.Value -is [bool]) {
            if (-not $saved) {
                $data | Add-Member -NotePropertyName $property.Name -NotePropertyValue $property.Value
                continue
            }
            if ($saved.Value -isnot [bool]) { throw "Invalid setting: $($property.Name)" }
        }
        if ($property.Value -is [string] -and $property.Value -ceq '') {
            if (-not $saved) {
                $data | Add-Member -NotePropertyName $property.Name -NotePropertyValue ''
                continue
            }
            if ($null -eq $saved.Value -or ($saved.Value -is [string] -and [string]::IsNullOrWhiteSpace($saved.Value))) {
                $saved.Value = ''
            }
        }
        if (-not $saved -or ($property.Value -is [string] -and $saved.Value -isnot [string])) {
            throw "Invalid or missing setting: $($property.Name)"
        }
    }
    if (($data.Jobs -isnot [int] -and $data.Jobs -isnot [long]) -or
        $data.Jobs -lt 1 -or $data.Jobs -gt 64) { throw 'Jobs must be between 1 and 64.' }
    return $data
}

function Save-Settings {
    Assert-PlainPath $settingsPath
    $temporary = $settingsPath + '.' + [guid]::NewGuid().ToString('N') + '.tmp'
    [IO.File]::WriteAllText($temporary, ($settings | ConvertTo-Json), (New-Object Text.UTF8Encoding($false)))
    try {
        if (Test-Path -LiteralPath $settingsPath) {
            $backups = Join-Path $stateRoot 'recovery'
            New-Directory $backups
            $backup = Join-Path $backups ('settings-' + [guid]::NewGuid().ToString('N') + '.cfg')
            [IO.File]::Replace($temporary, $settingsPath, $backup)
            Write-Host "Previous settings: $backup"
        } else {
            [IO.File]::Move($temporary, $settingsPath)
        }
    } finally {
        if (Test-Path -LiteralPath $temporary) { Remove-Item -LiteralPath $temporary }
    }
}

function Get-VsSetup([string]$Root) {
    if (-not $Root) { return '' }
    $batch = Join-Path $Root 'VC/Auxiliary/Build/vcvarsall.bat'
    $tools = Join-Path $Root 'VC/Tools/MSVC'
    if (-not (Test-Path -LiteralPath $batch -PathType Leaf) -or
        -not (Test-Path -LiteralPath $tools -PathType Container)) { return '' }
    foreach ($version in Get-ChildItem -LiteralPath $tools -Directory -Filter '14.29.*') {
        if ((Test-Path -LiteralPath (Join-Path $version.FullName 'bin/HostX64/x64/cl.exe') -PathType Leaf) -and
            (Test-Path -LiteralPath (Join-Path $version.FullName 'bin/HostX64/x86/cl.exe') -PathType Leaf)) {
            return $batch
        }
    }
    return ''
}

function Find-VisualStudio {
    $installer = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio/Installer/vswhere.exe'
    if (Test-Path -LiteralPath $installer -PathType Leaf) {
        # A Build Tools install can provide v142 without a current MSVC toolset.
        foreach ($product in 'Microsoft.VisualStudio.Product.BuildTools','*') {
            $installations = Invoke-Tool $installer @('-products',$product,'-version','[16.0,)','-property','installationPath')
            foreach ($install in $installations) {
                if (Get-VsSetup $install) { return $install }
            }
        }
    }
    return ''
}

function Convert-ToAbsolutePath([string]$Value) {
    return [IO.Path]::GetFullPath([Environment]::ExpandEnvironmentVariables($Value.Trim('" ')))
}

function Read-SetupPath([string]$Label, [string]$Default, [string]$Help) {
    Write-Host $Help
    $value = ([string](Read-InputLine "Path for $Label (Enter keeps '$Default', '-' clears it)")).Trim()
    if (-not $value) { $value = $Default }
    if ($value -eq '-' -or -not $value) { return '' }
    $path = Convert-ToAbsolutePath $value
    if (-not (Test-Path -LiteralPath $path)) { throw "Path does not exist: $path" }
    return $path
}

function Save-PathSetting([string]$Field, [string]$Path) {
    $old = $settings.$Field
    if ($old -ceq $Path) { return }
    $settings.$Field = $Path
    try { Save-Settings } catch { $settings.$Field = $old; throw }
}

function Test-LocalSettings {
    $missing = [System.Collections.Generic.List[string]]::new()
    foreach ($tool in 'Git','CMake','Ninja') {
        if (-not $settings.$tool -or -not (Test-Path -LiteralPath $settings.$tool -PathType Leaf)) {
            $missing.Add($tool)
        } else {
            try { $versionText = Read-Tool $settings.$tool @('--version') }
            catch { $missing.Add("$tool (could not run)"); continue }
            if ($tool -eq 'CMake' -and
                ($versionText -notmatch 'cmake version ([0-9]+\.[0-9]+(?:\.[0-9]+)?)' -or
                    [version]$Matches[1] -lt [version]'3.17')) { $missing.Add('CMake 3.17+') }
        }
    }
    if (-not (Get-VsSetup $settings.VisualStudio)) { $missing.Add('MSVC v142 x86/x64') }
    else {
        try { [void](Get-CompilerEnvironment 'x64') }
        catch { $missing.Add($_.Exception.Message) }
    }
    if ($settings.CMake -and -not (Test-Path -LiteralPath (Join-Path (Split-Path -Parent $settings.CMake) 'ctest.exe'))) {
        $missing.Add('CTest')
    }
    foreach ($arch in 'x86','x64') {
        $prefix = $settings.("Qt$arch")
        if (-not $prefix -or -not (Test-Path -LiteralPath (Join-Path $prefix 'lib/cmake/Qt5/Qt5Config.cmake') -PathType Leaf)) {
            $missing.Add("QtBase $arch")
        } else {
            try {
                $qmake = Require-File (Join-Path $prefix 'bin/qmake.exe') 'qmake'
                if ((Read-Tool $qmake @('-query','QT_VERSION')) -ne '5.15.19') { throw 'Qt version mismatch' }
                if ($arch -ne (Get-ExecutableArchitecture (Join-Path $prefix 'bin/Qt5Core.dll'))) { throw 'Qt architecture mismatch' }
            } catch { $missing.Add("QtBase 5.15.19 $arch ($($_.Exception.Message))") }
        }
    }
    return $missing.ToArray()
}

function Get-ExecutableArchitecture([string]$Path) {
    $reader = [IO.BinaryReader]::new([IO.File]::OpenRead($Path))
    try {
        $reader.BaseStream.Position = 0x3c
        $reader.BaseStream.Position = $reader.ReadInt32()
        if ($reader.ReadUInt32() -ne 0x4550) { throw "Invalid PE file: $Path" }
        switch ($reader.ReadUInt16()) {
            0x14c { return 'x86' }
            0x8664 { return 'x64' }
            default { throw "Unsupported PE architecture: $Path" }
        }
    } finally { $reader.Dispose() }
}

function Invoke-Git([string[]]$Arguments) {
    Invoke-Tool (Require-File $settings.Git 'Git') (@('-C', $repoRoot) + $Arguments)
}

function Read-Git([string[]]$Arguments) {
    return Read-Tool (Require-File $settings.Git 'Git') (@('-C', $repoRoot) + $Arguments)
}

function Get-TrackingBranch {
    $branch = Read-Git @('symbolic-ref','--quiet','--short','HEAD')
    $tracked = Read-Git @('for-each-ref','--format=%(upstream:remotename)|%(upstream:remoteref)',"refs/heads/$branch")
    if ($tracked -notmatch '^([A-Za-z0-9_][A-Za-z0-9._/-]*)\|(refs/heads/.+)$' -or $Matches[1] -eq '.') {
        throw 'Set an upstream branch before pulling or pushing.'
    }
    return @{ Remote = $Matches[1]; Target = $Matches[2] }
}

function Update-Checkout {
    if (Read-Git @('status','--porcelain','--untracked-files=normal')) {
        throw 'Commit or otherwise preserve working tree changes before pulling.'
    }
    $tracking = Get-TrackingBranch
    $backup = 'refs/afterimage-dev/pre-pull/' + [guid]::NewGuid().ToString('N')
    Invoke-Git @('update-ref',$backup,'HEAD')
    Write-Host "Pre-pull recovery ref: $backup"
    Invoke-Git @('pull','--ff-only','--no-rebase','--no-autostash',$tracking.Remote,$tracking.Target)
    Write-Host 'Pull complete. Reopen DevTools.bat to load the updated tools.'
}
