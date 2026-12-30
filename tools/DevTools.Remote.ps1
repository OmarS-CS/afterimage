function ConvertTo-SshTarget([string]$Target) {
    $target = $Target.Trim()
    if ($target.Length -ge 2 -and $target[0] -in @('"',"'") -and $target[0] -eq $target[$target.Length - 1]) {
        $target = $target.Substring(1,$target.Length - 2).Trim()
    }
    if ($target -cnotmatch '^(?:[A-Za-z0-9_][A-Za-z0-9_.-]*(?: +[A-Za-z0-9_.-]+)*@)?[A-Za-z0-9_][A-Za-z0-9_.-]*$') {
        throw 'Use an SSH alias or user@host. The username may contain spaces. Put custom ports in your OpenSSH config.'
    }
    return $target
}

function Test-VMConfigured([string]$Platform) {
    return (Test-VMSshConfigured $Platform) -and ($Platform -ne 'Linux' -or $settings.LinuxQt)
}

function Test-VMSshConfigured([string]$Platform) {
    $target = $settings.($Platform + 'Host')
    $key = $settings.($Platform + 'Key')
    return (-not $settings.($Platform + 'Disabled') -and $target -and $key -and
        (Test-Path -LiteralPath $key -PathType Leaf))
}

function Set-VMSshDisabled([string]$Platform, [bool]$Disabled) {
    $field = $Platform + 'Disabled'
    $previous = $settings.$field
    $settings.$field = $Disabled
    try { Save-Settings }
    catch {
        $settings.$field = $previous
        throw
    }
}

function Get-SshArguments([string]$Key, [switch]$Interactive) {
    Require-File $Key 'SSH identity file' | Out-Null
    $policy = if ($Interactive) { @('-o','BatchMode=no','-o','StrictHostKeyChecking=ask') }
        else { @('-o','BatchMode=yes','-o','StrictHostKeyChecking=yes','-o','PreferredAuthentications=publickey') }
    return $policy + @('-o','IdentitiesOnly=yes',
        '-o','ConnectTimeout=8','-o','ServerAliveInterval=5','-o','ServerAliveCountMax=2','-i',$Key)
}

function Use-Ssh([string]$Target, [string]$Key, [string]$Command) {
    $ssh = Require-File (Find-Program 'ssh.exe') 'Windows OpenSSH client'
    $destination = ConvertTo-SshTarget $Target
    $options = Get-SshArguments $Key
    Invoke-Tool $ssh (@('-n','-T') + $options + @($destination,$Command))
}

function Use-Scp([string]$Target, [string]$Key, [string[]]$Paths, [switch]$Recursive) {
    $scp = Require-File (Find-Program 'scp.exe') 'Windows OpenSSH SCP client'
    $destination = ConvertTo-SshTarget $Target
    $options = Get-SshArguments $Key
    if ($Recursive) { $options += '-r' }
    if ($destination.Contains(' ')) {
        # SCP rejects spaces in user@host:path. Pass the username to SSH separately.
        $userName,$hostName = $destination -split '@',2
        $options += @('-o',"User='$userName'")
        $Paths = @(foreach ($path in $Paths) {
            if ($path.StartsWith("${destination}:",[StringComparison]::Ordinal)) {
                $hostName + $path.Substring($destination.Length)
            } else { $path }
        })
    }
    Invoke-Tool $scp ($options + $Paths)
}

function Use-Linux([string]$Action, [string]$Mode, [string]$Job, [string]$Qt = $settings.LinuxQt) {
    if ($Action -in @('clear','cache')) { $Qt = '' }
    elseif ($qt -notmatch '^(?:/|~/)[^''"\r\n]+$') { throw 'Use an absolute Linux Qt prefix or a path starting with ~/.' }
    $destination = ConvertTo-SshTarget $settings.LinuxHost
    $options = Get-SshArguments $settings.LinuxKey
    $ssh = Require-File (Find-Program 'ssh.exe') 'Windows OpenSSH client'
    $line = "tr -d '\r' | bash -s -- '$Action' '$($settings.WorkspaceId)' '$Mode' '$qt' '$(Get-CompilerJobs)' '$Job'"
    # This command consumes the helper script on stdin. Probes use -n.
    $oldEncoding = $OutputEncoding
    try {
        $OutputEncoding = New-Object Text.UTF8Encoding($false)
        Invoke-Tool $ssh (@('-T') + $options + @($destination,$line)) $linuxHelper
    } finally { $OutputEncoding = $oldEncoding }
}

function Verify-VM([string]$Platform, [switch]$SshOnly) {
    if ($Platform -eq 'Linux') {
        if ($settings.LinuxQt -and -not $SshOnly) {
            Use-Linux 'verify' 'Release' ('0' * 32)
        } else {
            $system = (Use-Ssh $settings.LinuxHost $settings.LinuxKey 'uname -sm') -join ''
            if ($system.Trim() -ne 'Linux x86_64') { throw 'The build target must be Linux x86_64.' }
            Write-Host 'Linux SSH is ready.'
        }
    } else {
        $version = (Use-Ssh $settings.Win7Host $settings.Win7Key 'cmd.exe /d /c ver') -join ' '
        if ($version -notmatch '6\.1\.7601') { throw "Expected Windows 7 SP1, got $version" }
        $arch = (Use-Ssh $settings.Win7Host $settings.Win7Key 'cmd.exe /d /c set PROCESSOR_ARCHITECTURE') -join ' '
        if ($arch -notmatch 'PROCESSOR_ARCHITECTURE=AMD64') { throw 'The Windows 7 VM must be x64.' }
        Write-Host 'Windows 7 SP1 x64 is available.'
    }
}

function Test-SshAgentConnection([string]$SshAdd) {
    try {
        Invoke-Tool $SshAdd @('-l') 2>$null | Out-Null
        return $true
    } catch {
        # An empty but reachable agent also returns 1 when listing identities.
        switch ($_.Exception.Data['ExitCode']) {
            1 { return $true }
            2 { return $false }
            default { throw }
        }
    }
}

function Start-WindowsSshAgent {
    $service = Get-Service -Name 'ssh-agent' -ErrorAction SilentlyContinue
    if (-not $service) {
        Write-Warning 'The Windows OpenSSH agent service could not be found. Check OpenSSH Client in Windows Optional Features.'
        return $false
    }
    if ($service.Status -eq 'Running') { return $true }

    $enableManual = $service.StartType -eq 'Disabled'
    $prompt = if ($enableManual) {
        'Set the Windows SSH agent service to Manual and start it (administrator approval required)?'
    } else {
        'Start the Windows SSH agent service (administrator approval required)?'
    }
    if (-not (Confirm-Task $prompt)) { return $false }

    # Elevate only the service operation. ssh-add must run as the current user.
    $command = @'
$ErrorActionPreference = 'Stop'
$changed = $false
try {
    $service = Get-Service -Name 'ssh-agent'
    if ($service.StartType -eq 'Disabled') {
        if (-not __ENABLE_MANUAL__) { exit 1 }
        Set-Service -Name 'ssh-agent' -StartupType Manual
        $changed = $true
    }
    Start-Service -Name 'ssh-agent'
} catch {
    if ($changed) {
        try { Set-Service -Name 'ssh-agent' -StartupType Disabled }
        catch { exit 2 }
    }
    exit 1
}
exit 0
'@
    $literal = if ($enableManual) { '$true' } else { '$false' }
    $command = $command.Replace('__ENABLE_MANUAL__',$literal)
    $encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($command))
    $windowsPowerShell = Join-Path $env:SystemRoot 'System32/WindowsPowerShell/v1.0/powershell.exe'
    $process = Start-Process -FilePath $windowsPowerShell -ArgumentList @('-NoProfile','-NonInteractive','-EncodedCommand',$encoded) `
        -Verb RunAs -Wait -PassThru -WindowStyle Hidden
    if ($process.ExitCode -eq 2) { throw 'The SSH agent failed to start and its previous startup type could not be restored.' }
    if ($process.ExitCode -ne 0) { throw 'Windows could not start the SSH agent service.' }
    return $true
}

function Add-SshAgentIdentity([string]$Path) {
    $sshAdd = Find-Program 'ssh-add.exe'
    if (-not $sshAdd -or -not (Confirm-Task 'Load the identity into your SSH agent?')) { return }

    try {
        if (-not (Test-SshAgentConnection $sshAdd) -and
            (-not (Start-WindowsSshAgent) -or -not (Test-SshAgentConnection $sshAdd))) {
            Write-Warning 'The SSH agent is unavailable. Verification will try the selected key file. A passphrase-protected key needs a running agent.'
            return
        }
        Invoke-Tool $sshAdd @($Path) | Out-Host
    } catch {
        Write-Warning "Could not load the SSH key into the agent. Verification will try the selected key file. $($_.Exception.Message)"
    }
}

function Choose-Identity([string]$Platform) {
    if (-not (Confirm-Task "Select or create the $Platform SSH identity?")) { return $settings.($Platform + 'Key') }
    $default = if ($settings.($Platform + 'Key')) { $settings.($Platform + 'Key') }
        else { Join-Path $env:USERPROFILE ".ssh/afterimage-$($Platform.ToLowerInvariant())-ed25519" }
    $path = Read-InputLine "Identity path [$default]"
    if (-not $path) { $path = $default }
    $path = Convert-ToAbsolutePath $path
    Assert-PlainPath $path
    if (-not (Test-Path -LiteralPath $path)) {
        if (-not (Confirm-Task "Generate an Ed25519 identity at ${path}?")) { throw 'Select an existing SSH key or generate one.' }
        if (Test-Path -LiteralPath "$path.pub") { throw "A public key already exists at $path.pub." }
        New-Directory (Split-Path -Parent $path)
        Invoke-Tool (Require-File (Find-Program 'ssh-keygen.exe') 'ssh-keygen') @('-t','ed25519','-f',$path) | Out-Host
    }
    Require-File $path 'SSH private key' | Out-Null
    Add-SshAgentIdentity $path
    return $path
}

function Read-SshPublicKey([string]$PublicKeyPath) {
    $public = [IO.File]::ReadAllText($PublicKeyPath).Trim()
    if ($public -match '[\r\n]' -or
        $public -cnotmatch '^(?<type>(?:ssh|ecdsa|sk)-[A-Za-z0-9@._+-]+)[ \t]+(?<blob>[A-Za-z0-9+/]+={0,2})(?:[ \t].*)?$') {
        throw 'Expected one OpenSSH public key in the .pub file.'
    }
    return @{ Type = $Matches['type']; Blob = $Matches['blob'] }
}

function New-LinuxKeyEnrollmentCommand([string]$PublicKeyPath) {
    $key = Read-SshPublicKey $PublicKeyPath
    $enroll = @'
set -eu
umask 077
type='__TYPE__'
blob='__BLOB__'
dir="$HOME/.ssh"
file="$dir/authorized_keys"
if [[ -L $dir || -L $file ]]; then
    printf '%s\n' 'Refusing to change a symlinked SSH directory or authorized_keys file.' >&2
    exit 1
fi
mkdir -p -- "$dir"
if [[ -e $file && ( ! -f $file || ! -O $file ) ]]; then
    printf '%s\n' 'The existing authorized_keys file must be a regular file owned by the login account.' >&2
    exit 1
fi
exec 9>>"$file"
flock -x 9
[[ -r $file ]]
if awk -v key_type="$type" -v key_data="$blob" '
    !/^[[:space:]]*#/ {
        for (i = 1; i < NF; ++i)
            if ($i == key_type && $(i + 1) == key_data) found = 1
    }
    END { if (!found) exit 1 }
' "$file"; then
    printf '%s\n' 'This public key is already listed on the Linux VM.'
else
    status=$?
    [[ $status -eq 1 ]]
    printf '\n%s %s\n' "$type" "$blob" >&9
    printf '%s\n' 'Added the public key to ~/.ssh/authorized_keys.'
fi
'@
    $enroll = $enroll.Replace('__TYPE__',$key.Type).Replace('__BLOB__',$key.Blob).Replace("`r`n","`n")
    $encoded = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($enroll))
    return "printf %s '$encoded' | base64 -d | bash"
}

function New-Win7KeyEnrollmentCommand([string]$PublicKeyPath) {
    $key = Read-SshPublicKey $PublicKeyPath
    $scriptText = $win7EnrollHelper.Replace('__TYPE__',$key.Type).Replace('__BLOB__',$key.Blob)
    $bytes = [Text.Encoding]::UTF8.GetBytes($scriptText)
    $buffer = [IO.MemoryStream]::new()
    try {
        $gzip = [IO.Compression.GZipStream]::new($buffer,[IO.Compression.CompressionMode]::Compress,$true)
        try { $gzip.Write($bytes,0,$bytes.Length) }
        finally { $gzip.Dispose() }
        $payload = [Convert]::ToBase64String($buffer.ToArray())
    } finally { $buffer.Dispose() }

    # Feed the compressed payload on the server side to stay within cmd.exe's command-line limit.
    $loader = @'
$data = [Convert]::FromBase64String([Console]::ReadLine())
$buffer = New-Object IO.MemoryStream -ArgumentList (,$data)
$gzip = New-Object IO.Compression.GZipStream($buffer,[IO.Compression.CompressionMode]::Decompress)
$reader = New-Object IO.StreamReader($gzip)
try { $scriptText = $reader.ReadToEnd() }
finally { $reader.Dispose() }
& ([scriptblock]::Create($scriptText))
'@
    $encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($loader))
    $command = "echo $payload | powershell.exe -NoProfile -NonInteractive -EncodedCommand $encoded"
    if ($command.Length -gt 7800) { throw 'The public key is too large for Windows 7 command-line enrollment.' }
    return $command
}

function Initialize-VMLogin([string]$Platform, [string]$Target, [string]$Key) {
    try {
        Use-Ssh $Target $Key 'exit' 2>$null | Out-Null
        return
    } catch {
        if ($_.Exception.Data['ExitCode'] -ne 255) { throw }
    }

    Write-Host 'Compare any new host fingerprint with the fingerprint shown on the VM console before accepting it.'
    if ($Platform -eq 'Linux') {
        Write-Host 'For an ED25519 host key, run ssh-keygen -lf /etc/ssh/ssh_host_ed25519_key.pub on the VM console.'
    }
    $publicKey = "$Key.pub"
    if ([Console]::IsInputRedirected) {
        Write-Host ('From an interactive Windows terminal, run ssh -o StrictHostKeyChecking=ask -o BatchMode=no -i "{0}" "{1}".' -f $Key,$Target)
        Write-Host "Verify the host fingerprint, sign in, and authorize $publicKey on the VM. See docs/dev-tools.md for the appropriate authorized_keys file."
        throw 'First-time SSH login needs an interactive terminal. Return to setup after completing it.'
    }

    $ssh = Require-File (Find-Program 'ssh.exe') 'Windows OpenSSH client'
    $options = Get-SshArguments $Key -Interactive
    Write-Host 'If the VM disallows password login, use its console to authorize the public key, then retry.'
    if ($Platform -eq 'Linux' -and (Test-Path -LiteralPath $publicKey -PathType Leaf) -and
        (Confirm-Task 'Add the selected public key to ~/.ssh/authorized_keys on the Linux VM?')) {
        Write-Host 'Enter your VM account password if OpenSSH asks. Password input is hidden.'
        Invoke-Tool $ssh ($options + @($Target,(New-LinuxKeyEnrollmentCommand $publicKey)))
        return
    }
    if ($Platform -eq 'Win7' -and (Test-Path -LiteralPath $publicKey -PathType Leaf) -and
        (Confirm-Task 'Add the selected public key to the configured AuthorizedKeysFile on the Windows 7 VM?')) {
        Write-Host 'Enter your VM account password if OpenSSH asks. Password input is hidden.'
        # This session uses the account password so the new key and any agent identities
        # are only offered when checking key-only login afterwards.
        $passwordOptions = @('-o','PreferredAuthentications=password,keyboard-interactive',
            '-o','PubkeyAuthentication=no','-o','PasswordAuthentication=yes')
        try {
            Invoke-Tool $ssh ($options + $passwordOptions + @($Target,(New-Win7KeyEnrollmentCommand $publicKey)))
        } catch {
            if ($_.Exception.Data['ExitCode'] -ne 255) { throw }
            $_.Exception.Message | Write-Host
            throw "Windows 7 SSH enrollment could not connect or sign in as '$Target'. If OpenSSH reports Permission denied, use the VM account password and the same username or alias that works in an SSH shell. You can also authorize '$publicKey' from the VM console and rerun setup. See docs/dev-tools.md."
        }
        return
    }

    Write-Host 'An SSH shell will open here. Enter your VM account password if OpenSSH asks, then type exit to return to setup.'
    if (Test-Path -LiteralPath $publicKey -PathType Leaf) {
        Write-Host "Authorize the public key from $publicKey on the VM before exiting."
    } else {
        Write-Host "The public key file $publicKey is missing. Recover it locally or choose a key with a matching .pub file."
    }
    if ($Platform -eq 'Win7') {
        Write-Host 'The usual locations are %USERPROFILE%\.ssh\authorized_keys and, for administrators, %ProgramData%\ssh\administrators_authorized_keys. Follow the server configuration and permissions in docs/dev-tools.md.'
        Write-Host 'Append the complete line from the .pub file before exiting. Password login by itself does not authorize the key.'
    } else {
        Write-Host 'Add the public key as a single line in ~/.ssh/authorized_keys for your login account.'
    }
    Invoke-Tool $ssh (@('-t') + $options + @($Target))
}

function Edit-LinuxQtSettings {
    $current = $settings.LinuxQt
    if ($current) {
        if (-not (Confirm-Task 'Change the configured QtBase SDK on Linux?')) { return }
        $entered = ([string](Read-InputLine "QtBase prefix (Enter keeps '$current', '-' starts first-time setup)")).Trim()
        if (-not $entered) { return }
        if ($entered -ne '-') {
            Use-Linux 'verify' 'Release' ('0' * 32) $entered
            Save-PathSetting 'LinuxQt' $entered
            return
        }
        Save-PathSetting 'LinuxQt' ''
    }

    Write-Host 'Linux QtBase first-time setup.'
    $detected = '~/.local/opt/qt-5.15.19'
    try { Use-Linux 'verify' 'Release' ('0' * 32) $detected 2>$null | Out-Null }
    catch { $detected = '' }
    if ($detected -and (Confirm-Task "Use the verified QtBase SDK at '$detected'?")) {
        Save-PathSetting 'LinuxQt' $detected
    } elseif (Confirm-Task 'Build and install QtBase 5.15.19 on the Linux VM now under its open-source terms?') {
        Install-LinuxQt
    } else {
        $entered = ([string](Read-InputLine 'Existing QtBase install prefix (Enter leaves QtBase unconfigured)')).Trim()
        if (-not $entered -or $entered -eq '-') { return }
        Use-Linux 'verify' 'Release' ('0' * 32) $entered
        Save-PathSetting 'LinuxQt' $entered
    }
}

function Edit-VM([string]$Platform) {
    $hostField = $Platform + 'Host'
    $keyField = $Platform + 'Key'
    if (-not (Confirm-Task "Change the $Platform VM configuration?")) { return }
    $oldTarget = $settings.$hostField
    $oldKey = $settings.$keyField
    $oldQt = $settings.LinuxQt
    $target = ([string](Read-InputLine "SSH alias or user@host (Enter keeps '$oldTarget', '-' disables SSH)")).Trim()
    if ($target -eq '-') {
        if ($oldTarget -or $oldKey) { Set-VMSshDisabled $Platform $true }
        Write-Host "$Platform SSH is disabled. Saved settings have been kept."
        return
    }
    if (-not $target) { $target = $oldTarget }
    $target = ConvertTo-SshTarget $target
    $key = Choose-Identity $Platform
    if (-not $key) { throw 'Select an SSH identity first.' }
    if (-not (Confirm-Task "Connect to $target and verify key-only login before saving the VM configuration?")) { return }
    Initialize-VMLogin $Platform $target $key
    try {
        $settings.$hostField = $target
        $settings.$keyField = $key
        if ($Platform -eq 'Linux' -and $target -cne $oldTarget) { $settings.LinuxQt = '' }
        Verify-VM $Platform -SshOnly
        Save-Settings
    } catch {
        $settings.$hostField = $oldTarget
        $settings.$keyField = $oldKey
        $settings.LinuxQt = $oldQt
        throw
    }
    if ($settings.($Platform + 'Disabled')) {
        Write-Host "$Platform SSH is disabled. Re-enable it from Configuration when ready."
    } elseif ($Platform -eq 'Linux') { Edit-LinuxQtSettings }
}

function New-LinuxSourceArchive([string]$JobDirectory) {
    $paths = @(Invoke-Git @('-c','core.quotepath=false','ls-files','--cached','--others','--exclude-standard','--',
        'CMakeLists.txt','VERSION','LICENSE','THIRD_PARTY_NOTICES.md','docs/package-quick-start.md','src','tests','cmake')) | Sort-Object -Unique
    $files = @(
        foreach ($entry in $paths) {
            if ($entry -notmatch '^(?:CMakeLists\.txt|VERSION|LICENSE|THIRD_PARTY_NOTICES\.md|docs/package-quick-start\.md|(?:src|tests|cmake)/[A-Za-z0-9._ /-]+)$' -or
                $entry -match '(^|/)\.\.?(/|$)') { throw "Cannot safely archive this path: $entry" }
            $full = Join-Path $repoRoot $entry
            Assert-PlainPath $full
            if (Test-Path -LiteralPath $full -PathType Leaf) { $entry }
        }
    )
    if ($files -notcontains 'CMakeLists.txt') { throw 'CMakeLists.txt is missing from the source snapshot.' }
    $manifest = Join-Path $JobDirectory 'source-files.txt'
    [IO.File]::WriteAllLines($manifest,[string[]]$files,(New-Object Text.UTF8Encoding($false)))
    $archive = Join-Path $JobDirectory 'source.tar'
    $tar = Require-File (Find-Program 'tar.exe') 'Windows tar'
    Invoke-Tool $tar @('-cf',$archive,'-C',$repoRoot,'-T',$manifest) | Out-Host
    return $archive
}

function Get-LinuxRemotePath([string]$Relative) {
    return (ConvertTo-SshTarget $settings.LinuxHost) + ':.cache/darkroom-dev/' + $settings.WorkspaceId + '/' + $Relative
}

function Close-LinuxJob($Config, [string]$Id) {
    try { Use-Linux 'cleanup' $Config.Mode $Id }
    catch { Write-Warning "Linux job $Id retained: $($_.Exception.Message)" }
}

function Copy-LinuxBinaries($Config, [string]$Job, [string]$Id) {
    $destination = Get-BuildPath $Config
    $archive = Join-Path $Job 'binaries.tar'
    Use-Scp $settings.LinuxHost $settings.LinuxKey @((Get-LinuxRemotePath "jobs/job-$Id/binaries.tar"),$archive)
    $tar = Require-File (Find-Program 'tar.exe') 'Windows tar'
    $files = @('afterimage','afterimage-tests','afterimage-qt-probe','afterimage-qt-shell-test','libafterimage-libraw.so','SHA256SUMS')
    $entries = @(Invoke-Tool $tar @('-tf',$archive))
    if ($entries.Count -ne $files.Count -or ($files | Where-Object { $entries -cnotcontains $_ })) {
        throw 'The Linux build archive does not contain the expected binaries.'
    }
    $stage = Join-Path $Job 'binaries'
    New-Directory $stage
    Invoke-Tool $tar @('-xf',$archive,'-C',$stage)
    Assert-PlainTree $stage
    $checksums = @(Get-Content -LiteralPath (Join-Path $stage 'SHA256SUMS'))
    foreach ($file in $files | Where-Object { $_ -ne 'SHA256SUMS' }) {
        $path = Require-File (Join-Path $stage $file) $file
        $hash = Get-Sha256 $path
        if ($checksums -notcontains "$hash  $file") { throw "Linux binary did not pass verification: $file" }
    }
    [IO.File]::WriteAllText((Join-Path $stage '.darkroom-build'),$settings.WorkspaceId)
    New-Directory (Split-Path -Parent $destination)
    $backup = Move-ToRecovery $destination ($Config.Name + '-build-binaries')
    try { [IO.Directory]::Move($stage,$destination) }
    catch {
        if ($backup) { [IO.Directory]::Move($backup,$destination) }
        throw
    }
    Write-Host "Linux binaries: $destination"
}

function Invoke-LinuxAction($Config, [string]$Action) {
    $id = [guid]::NewGuid().ToString('N')
    if ($Action -notin @('build','buildtest','configure')) {
        Use-Linux $Action $Config.Mode $id
        return
    }
    $job = New-JobDirectory
    $prepared = $false
    try {
        $archive = New-LinuxSourceArchive $job
        Use-Linux 'prepare' $Config.Mode $id
        $prepared = $true
        Use-Scp $settings.LinuxHost $settings.LinuxKey @($archive,(Get-LinuxRemotePath "incoming/$id.tar"))
        Use-Linux $Action $Config.Mode $id
        if ($Action -in @('build','buildtest')) { Copy-LinuxBinaries $Config $job $id }
    } finally {
        if ($prepared) { Close-LinuxJob $Config $id }
        Remove-JobDirectory $job
    }
}

function Test-Windows7 {
    if ($settings.Win7Disabled) { throw 'Windows 7 SSH is disabled. Re-enable it from Configuration.' }
    if (-not (Test-VMConfigured 'Win7')) { throw 'Configure the Windows 7 VM first.' }
    $config = Get-Configurations | Where-Object Name -eq 'Windows-x64-Release'
    Test-Windows $config
    Invoke-Windows7Runtime $config
}

# Stage only the already tested x64 Release binaries. No guest-side build.
function Invoke-Windows7Runtime($Config) {
    if ($Config.Name -ne 'Windows-x64-Release' -or $Config.Architecture -ne 'x64') {
        throw 'Windows 7 requires the Windows x64 Release configuration.'
    }
    if (-not (Test-VMConfigured 'Win7')) { throw 'Configure the Windows 7 VM first.' }
    Verify-VM 'Win7'
    $target = ConvertTo-SshTarget $settings.Win7Host
    $key = $settings.Win7Key
    $qt = Get-QtPrefix $config
    $build = Get-BuildPath $config
    $job = New-JobDirectory
    $folder = 'afterimage-test-' + [guid]::NewGuid().ToString('N')
    $stage = Join-Path $job $folder
    $remoteCreated = $false
    try {
        New-Directory $stage
        New-Directory (Join-Path $stage 'plugins/platforms')
        New-Directory (Join-Path $stage 'plugins/imageformats')
        foreach ($file in 'afterimage-tests.exe','afterimage-qt-probe.exe','afterimage-qt-shell-test.exe','afterimage-libraw.dll') {
            [IO.File]::Copy((Require-File (Join-Path $build $file) $file),(Join-Path $stage $file))
        }
        foreach ($file in 'Qt5Core.dll','Qt5Gui.dll','Qt5Widgets.dll') {
            [IO.File]::Copy((Require-File (Join-Path $qt "bin/$file") $file),(Join-Path $stage $file))
        }
        foreach ($file in 'platforms/qoffscreen.dll','platforms/qwindows.dll','imageformats/qjpeg.dll') {
            [IO.File]::Copy((Require-File (Join-Path $qt "plugins/$file") $file),(Join-Path $stage "plugins/$file"))
        }
        Set-Content -LiteralPath (Join-Path $stage 'qt.conf') -Encoding ASCII -Value @('[Paths]','Prefix=.','Plugins=plugins')
        [IO.File]::WriteAllText((Join-Path $stage 'run.ps1'),$win7Helper)
        $root = ((Use-Ssh $target $key 'cmd.exe /d /c cd') -join '').Trim()
        if ($root -notmatch '^[A-Za-z]:\\[^"\r\n]+$') { throw 'Could not verify the Windows 7 SSH home directory.' }
        Use-Ssh $target $key "cmd.exe /d /c mkdir $folder"
        $remoteCreated = $true
        Use-Scp $target $key @($stage,($target + ':.')) -Recursive
        Use-Ssh $target $key "powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $folder\run.ps1"
    } finally {
        if ($remoteCreated) {
            $body = $win7Cleanup.Replace('__ROOT__',$root.Replace("'","''")).Replace('__FOLDER__',$folder)
            $encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($body))
            try { Use-Ssh $target $key "powershell.exe -NoProfile -NonInteractive -EncodedCommand $encoded" }
            catch { Write-Warning "Windows 7 staging retained: $root\$folder" }
        }
        Remove-JobDirectory $job
    }
}
