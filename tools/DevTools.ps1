[CmdletBinding()]
param(
    [string]$RepositoryRoot,
    [ValidateSet('Menu','Check','Status','Pull','Build','Test','BuildTest','Configure','Clear','Cache','Package','Win7','Qt')]
    [string]$Action = 'Menu',
    [string[]]$Configuration
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 2.0
$processLock = $null

function Read-Helper([string]$Name) {
    return [IO.File]::ReadAllText((Join-Path $repoRoot "tools/$Name"))
}

function Show-VMStatus([string]$Platform, [switch]$VerifyQt) {
    $name = if ($Platform -eq 'Win7') { 'Windows 7' } else { 'Linux' }
    if ($settings.($Platform + 'Disabled')) {
        Write-Host "$name SSH is disabled."
        return $true
    }
    $target = $settings.($Platform + 'Host')
    $key = $settings.($Platform + 'Key')
    if (-not ($target -or $key)) {
        Write-Host "$name SSH is not configured."
        return $true
    }

    $diagnostics = [System.Collections.Generic.List[string]]::new()
    try {
        if (-not $target) { throw 'Set an SSH alias or user@host in Configuration.' }
        [void](Require-File $key 'SSH identity file')
        Verify-VM $Platform -SshOnly 2>&1 | ForEach-Object { $diagnostics.Add($_.ToString()) }
    } catch {
        $detail = $diagnostics -join [Environment]::NewLine
        if ($detail -match 'connect to (?:host|address)|could not resolve hostname|connection (?:closed|reset|refused|timed out)|no route to host') {
            Write-Warning "$name SSH is unreachable at '$target'. Check that the VM and SSH server are running."
        } else {
            Write-Warning "$name SSH verification failed for '$target'. Check the host, identity, and key authorization in Configuration."
        }
        if ($detail) { Write-Host $detail }
        Write-Host $_.Exception.Message
        return $false
    }

    if ($Platform -eq 'Linux') {
        if (-not $settings.LinuxQt) {
            Write-Host 'A QtBase SDK is required to enable Linux builds.'
        } elseif ($VerifyQt) {
            try { Verify-VM 'Linux' | Out-Host }
            catch {
                Write-Warning "Linux build configuration verification failed. $($_.Exception.Message)"
                return $false
            }
        }
    }
    return $true
}

function Show-SetupStatus([switch]$VerifyQt) {
    $missing = @(Test-LocalSettings)
    if ($missing.Count) { Write-Host ('Configure or repair: ' + ($missing -join ', ')) }
    else { Write-Host 'Local Windows build configuration is ready.' }
    $problems = $missing.Count
    foreach ($name in 'Linux','Win7') {
        if (-not (Show-VMStatus $name -VerifyQt:$VerifyQt)) { $problems++ }
    }
    return $problems
}

function Select-Configurations([string]$Mode, [string[]]$Names) {
    $choices = @(Get-Configurations -Recovery:($Mode -in @('Clear','Cache')))
    if ($Mode -eq 'Package') { $choices = @($choices | Where-Object Mode -eq Release) }
    if ($Mode -eq 'Restore') { $choices = @($choices | Where-Object Platform -eq Windows) }
    foreach ($name in (Select-Options @($choices.Name) $Names)) {
        $choices | Where-Object Name -eq $name
    }
}

function Select-Options([string[]]$Choices, [string[]]$Names) {
    if ($Names) {
        if ($Names.Count -eq 1 -and $Names[0] -eq 'all') { return $choices }
        foreach ($name in $Names | Select-Object -Unique) {
            if ($choices -notcontains $name) { throw "Unknown or unavailable target: $name" }
            $choices | Where-Object { $_ -eq $name }
        }
        return
    }
    if (-not [Console]::IsInputRedirected) {
        $selected = [System.Collections.Generic.HashSet[int]]::new()
        Clear-MenuScreen
        try {
            $numbers = @(for ($i = 1; $i -le $choices.Count; $i++) { [string]$i })
            while ($true) {
                Write-Host ''
                for ($index = 0; $index -lt $choices.Count; $index++) {
                    $marker = if ($selected.Contains($index)) { 'x' } else { ' ' }
                    Write-Host ("[{0}] [{1}] {2}" -f ($index + 1),$marker,$choices[$index])
                }
                $keys = $numbers + @('A','E')
                $options = '  [A] Run all  [E] Cancel'
                if ($selected.Count) {
                    $keys += 'G'
                    $options = '  [G] Run selected' + $options
                }
                Write-Host ('Toggle a number  |' + $options)
                switch (Read-MenuOption $keys) {
                    'A' { return $choices }
                    'E' { return }
                    'G' { return $selected | Sort-Object | ForEach-Object { $choices[$_] } }
                    default {
                        $index = [int]$_ - 1
                        if (-not $selected.Remove($index)) { [void]$selected.Add($index) }
                    }
                }
            }
        } finally {
            Clear-MenuScreen
        }
    }
    for ($index = 0; $index -lt $choices.Count; $index++) {
        Write-Host ("{0}. {1}" -f ($index + 1),$choices[$index])
    }
    Write-Host 'Enter numbers separated by commas, all, or E to cancel.'
    while ($true) {
        $line = [Console]::ReadLine()
        if ($null -eq $line) { return }
        $answer = $line.Trim()
        if ($answer -eq 'E') { return }
        if ($answer -eq 'all') { return $choices }
        if ($answer -notmatch '^\d{1,2}(?:[\s,]+\d{1,2})*$') { continue }
        $numbers = @($answer -split '[\s,]+' | ForEach-Object { [int]$_ } | Select-Object -Unique)
        if ($numbers | Where-Object { $_ -lt 1 -or $_ -gt $choices.Count }) { continue }
        return $numbers | ForEach-Object { $choices[$_ - 1] }
    }
}

function Invoke-BuildOrTestConfigurations([string]$Mode, [object[]]$Configs) {
    $results = [ordered]@{}
    foreach ($config in $Configs) { $results[$config.Name] = 'NOT RUN' }
    $label = if ($Mode -eq 'BuildTest') { 'Build and test' } else { $Mode }
    $summary = if ($Mode -eq 'Build') { 'Build summary' } else { 'Test summary' }
    try {
        foreach ($config in $Configs) {
            Write-Host ''
            Write-Host "$label $($config.Name)"
            $results[$config.Name] = 'FAILED'
            if ($config.Platform -eq 'Linux') {
                Invoke-LinuxAction $config $Mode.ToLowerInvariant()
            } else {
                if ($Mode -ne 'Test') { Build-Windows $config }
                if ($Mode -ne 'Build') { Test-Windows $config }
            }
            $results[$config.Name] = 'PASSED'
        }
    } finally {
        Write-Host ''
        Write-Host "--- $summary ---"
        foreach ($name in $results.Keys) {
            Write-Host ('  {0,-22} {1}' -f $name,$results[$name])
        }
        $passed = @($results.Values | Where-Object { $_ -eq 'PASSED' }).Count
        $failed = @($results.Values | Where-Object { $_ -eq 'FAILED' }).Count
        Write-Host ''
        Write-Host ("  Passed {0}   Failed {1}   Not run {2}" -f $passed,$failed,($results.Count - $passed - $failed))
    }
}

function Invoke-BuildAction([string]$Mode, [string[]]$Names) {
    $configs = @(Select-Configurations $Mode $Names)
    if (-not $configs.Count) { return }
    if ($Mode -eq 'Package') { Package-Configurations $configs; return }
    if ($Mode -in @('Build','BuildTest','Test')) { Invoke-BuildOrTestConfigurations $Mode $configs; return }
    $confirmation = switch ($Mode) {
        'Clear' {
            Write-Host 'This includes previous build directories and local copies of Linux binaries.'
            'Move the selected build trees to recovery?'
        }
        'Cache' {
            Write-Host 'This includes matching previous Windows build directories. App and test executables at the build root stay available.'
            'Move CMakeCache.txt, CMakeFiles, and build readiness markers to recovery?'
        }
        'Configure' { 'Reconfigure the selected builds and keep recovery copies of previous build trees?' }
    }
    if ($confirmation -and -not (Confirm-Task $confirmation)) { return }
    foreach ($config in $configs) {
        Write-Host ''
        if ($Mode -in @('Clear','Cache')) {
            Write-Host $config.Name
            Invoke-BuildRecovery $config $Mode
            continue
        }
        Write-Host "$Mode $($config.Name)"
        if ($config.Platform -eq 'Linux') {
            Invoke-LinuxAction $config $Mode.ToLowerInvariant()
            continue
        }
        switch ($Mode) {
            'Configure' { Configure-Windows $config }
            'Restore' { Restore-WindowsBuild $config }
            default { throw "Unknown build action: $Mode" }
        }
    }
}

function Open-GitMenu {
    Clear-MenuScreen
    while ($true) {
        Write-Host @'

--- Git ---
Inspect the checkout or sync the current branch.
  [S] Status       [D] Diff       [L] Recent commits
  [F] Fetch        [P] Pull       [U] Push
  [E] Back
'@
        switch (Read-MenuOption @('S','D','L','F','P','U','E')) {
            'S' { Invoke-MenuAction { Invoke-Git @('status','--short','--branch') | Out-Host } }
            'D' { Invoke-MenuAction { Invoke-Git @('--no-pager','diff','HEAD') | Out-Host } }
            'L' { Invoke-MenuAction { Invoke-Git @('--no-pager','log','-12','--oneline') | Out-Host } }
            'F' {
                Invoke-MenuAction {
                    $tracking = Get-TrackingBranch
                    Invoke-Git @('fetch',$tracking.Remote) | Out-Host
                }
            }
            'P' {
                $updated = Invoke-MenuAction {
                    if (Confirm-Task 'Fast-forward the current branch from its upstream?') {
                        Update-Checkout | Out-Host
                        return $true
                    }
                }
                if ($updated) { return $true }
            }
            'U' {
                Invoke-MenuAction {
                    $tracking = Get-TrackingBranch
                    if (Confirm-Task "Push HEAD to $($tracking.Remote) $($tracking.Target)?") {
                        Invoke-Git @('push',$tracking.Remote,('HEAD:' + $tracking.Target)) | Out-Host
                    }
                }
            }
            'E' { Clear-MenuScreen; return $false }
        }
    }
}

function Open-ConfigurationMenu {
    Clear-MenuScreen
    while ($true) {
        Write-Host @'

--- Configuration ---
Review this machine or connect optional SSH targets.
  [S] Saved settings          [V] Verify configuration
  [W] Windows tools and SDKs  [D] QtBase dependencies
  [L] Linux SSH target         [7] Windows 7 SSH target
'@
        $keys = @('S','V','W','L','7','D','E')
        if ($settings.LinuxHost -or $settings.LinuxKey) {
            $keys += 'P'
            $verb = if ($settings.LinuxDisabled) { 'Enable' } else { 'Disable' }
            Write-Host "  [P] $verb Linux SSH"
        }
        if ($settings.Win7Host -or $settings.Win7Key) {
            $keys += 'T'
            $verb = if ($settings.Win7Disabled) { 'Enable' } else { 'Disable' }
            Write-Host "  [T] $verb Windows 7 SSH"
        }
        Write-Host '  [E] Back'
        switch (Read-MenuOption $keys) {
            'S' { Invoke-MenuAction { $settings | Format-List | Out-Host } }
            'V' {
                Invoke-MenuAction {
                    [void](Show-SetupStatus -VerifyQt)
                    if ($settings.QtSourceArchive) {
                        [void](Get-QtSourceArchive)
                        Write-Host 'QtBase source SHA-256 verified.'
                    }
                }
            }
            'W' { Invoke-MenuAction { Edit-LocalSettings; [void](Show-SetupStatus) } }
            'L' { Invoke-MenuAction { Edit-VM 'Linux' } }
            '7' { Invoke-MenuAction { Edit-VM 'Win7' } }
            'P' {
                Invoke-MenuAction {
                    Set-VMSshDisabled 'Linux' (-not $settings.LinuxDisabled)
                    [void](Show-VMStatus 'Linux')
                }
            }
            'T' {
                Invoke-MenuAction {
                    Set-VMSshDisabled 'Win7' (-not $settings.Win7Disabled)
                    [void](Show-VMStatus 'Win7')
                }
            }
            'D' { Open-DependenciesMenu }
            'E' { Clear-MenuScreen; return }
        }
    }
}

function Open-DependenciesMenu {
    Clear-MenuScreen
    while ($true) {
        Write-Host @'

--- QtBase dependencies ---
Build a verified SDK from source or select a local source archive.
  [B] Build QtBase SDKs
  [S] Select QtBase source archive
  [E] Back
'@
        switch (Read-MenuOption @('B','S','E')) {
            'B' { Invoke-MenuAction { Install-Qt } }
            'S' {
                Invoke-MenuAction {
                    $path = Read-SetupPath 'QtBase source archive' $settings.QtSourceArchive 'Select the official QtBase 5.15.19 archive. Leave this unset to download it automatically.'
                    if ($path) { Assert-ArchiveHash $path $qtSourceHash }
                    Save-PathSetting 'QtSourceArchive' $path
                }
            }
            'E' { Clear-MenuScreen; return }
        }
    }
}

function Open-BuildMenu {
    Clear-MenuScreen
    while ($true) {
        Write-Host @'

--- Build and test ---
Configure, compile, or test one or more build targets.
  [C] Configure                [B] Build
  [A] Build and test           [T] Test
'@
        $keys = @('C','B','A','T','E')
        if (Test-VMConfigured 'Win7') {
            $keys += '7'
            Write-Host '  [7] Test Windows 7 x64 Release'
        }
        Write-Host '  [E] Back'
        switch (Read-MenuOption $keys) {
            'C' { Invoke-MenuAction { Invoke-BuildAction 'Configure' } }
            'B' { Invoke-MenuAction { Invoke-BuildAction 'Build' } }
            'A' { Invoke-MenuAction { Invoke-BuildAction 'BuildTest' } }
            'T' { Invoke-MenuAction { Invoke-BuildAction 'Test' } }
            '7' { Invoke-MenuAction { Test-Windows7 } }
            'E' { Clear-MenuScreen; return }
        }
    }
}

function Open-RecoveryMenu {
    Clear-MenuScreen
    while ($true) {
        Write-Host @'

--- Recovery ---
Clear build output or CMake caches with recovery copies.
  [T] Clear build trees        [C] Clear CMake caches
  [R] Restore a Windows build  [E] Back
'@
        switch (Read-MenuOption @('T','C','R','E')) {
            'T' { Invoke-MenuAction { Invoke-BuildAction 'Clear' } }
            'C' { Invoke-MenuAction { Invoke-BuildAction 'Cache' } }
            'R' { Invoke-MenuAction { Invoke-BuildAction 'Restore' } }
            'E' { Clear-MenuScreen; return }
        }
    }
}

function Open-MainMenu {
    while ($true) {
        Write-Host @'

Untitled Digital Darkroom developer tools

--- Develop ---
  [G] Git                Status, diffs, fetch, pull, and push.
  [B] Build and test     Configure, compile, and run tests.

--- Distribute ---
  [P] Release ZIPs       Create runnable app packages in out/packages.

--- Maintain ---
  [R] Recovery           Clear caches and build trees or restore a build.
  [C] Configuration      Set up tools, QtBase SDKs, and SSH targets.

  [E] Exit
'@
        switch (Read-MenuOption @('G','B','P','R','C','E')) {
            'G' { if (Open-GitMenu) { return } }
            'B' { Open-BuildMenu }
            'P' { Invoke-MenuAction { Invoke-BuildAction 'Package' } }
            'R' { Open-RecoveryMenu }
            'C' { Open-ConfigurationMenu }
            'E' { return }
        }
    }
}

$exitCode = 0
try {
    $windows = Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
    if ([int]$windows.CurrentBuildNumber -lt 22000) { throw 'The developer tools require Windows 11.' }
    if (-not $RepositoryRoot) { $RepositoryRoot = Split-Path -Parent $PSScriptRoot }
    $repoRoot = (Get-Item -LiteralPath $RepositoryRoot).FullName.TrimEnd('\')
    $stateRoot = Join-Path $repoRoot 'out/dev-tools'
    $settingsPath = Join-Path $repoRoot '.darkroom-dev.cfg'
    foreach ($helper in 'DevTools.Common.ps1','DevTools.Build.ps1','DevTools.Remote.ps1','DevTools.Dependencies.ps1','DevTools.Package.ps1','DevTools.Setup.ps1') {
        . ([scriptblock]::Create((Read-Helper $helper)))
    }
    $linuxHelper = Read-Helper 'DevTools.Linux.sh'
    $win7Helper = Read-Helper 'DevTools.Win7.ps1'
    $win7Cleanup = Read-Helper 'DevTools.Win7Cleanup.ps1'
    $win7EnrollHelper = Read-Helper 'DevTools.Win7Enroll.ps1'
    New-Directory $stateRoot
    $lockPath = Join-Path $stateRoot 'session.lock'
    Assert-PlainPath $lockPath
    $processLock = [IO.File]::Open($lockPath,[IO.FileMode]::OpenOrCreate,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
    if (Test-Path -LiteralPath $settingsPath) {
        $settings = Read-Settings
    } else {
        if ($Action -ne 'Menu') { throw 'Run DevTools.bat to configure the checkout first.' }
        $settings = New-Settings
        Save-Settings
        if (Confirm-Task 'Configure the Windows build environment now?') {
            try { Edit-LocalSettings } catch { [Console]::Error.WriteLine($_.Exception.Message) }
        }
    }
    switch ($Action) {
        'Menu' { [void](Show-SetupStatus); Open-MainMenu }
        'Check' { if ((Show-SetupStatus) -ne 0) { $exitCode = 2 } }
        'Status' { Invoke-Git @('status','--short','--branch') }
        'Pull' { Update-Checkout }
        'Win7' { Test-Windows7 }
        'Qt' {
            if (-not $Configuration) { throw 'Specify -Configuration or use the Dependencies menu.' }
            Install-Qt $Configuration
        }
        default {
            if (-not $Configuration) { throw 'Specify -Configuration or use the menu.' }
            Invoke-BuildAction $Action $Configuration
        }
    }
} catch {
    [Console]::Error.WriteLine($_.Exception.Message)
    $exitCode = 1
    if ($_.Exception.Data.Contains('ExitCode')) { $exitCode = [int]$_.Exception.Data['ExitCode'] }
} finally {
    if ($processLock) { $processLock.Dispose() }
}
exit $exitCode
