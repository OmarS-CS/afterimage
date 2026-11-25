# Runs in Windows PowerShell 2.0 on the VM.
$ErrorActionPreference = 'Stop'
$keyType = '__TYPE__'
$keyBlob = '__BLOB__'

function Assert-KeyPath([string]$Path) {
    for ($part = $Path; $part; $part = [IO.Path]::GetDirectoryName($part)) {
        $item = Get-Item -Force -LiteralPath $part -ErrorAction SilentlyContinue
        if ($item -and ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Refusing to change an authorized-key path with a reparse point: $part"
        }
    }
}

function Get-AuthorizedKeyPaths {
    $service = Get-WmiObject -Class Win32_Service -Filter "Name='sshd'"
    if (-not $service -or $service.PathName -notmatch '^\s*(?:"([^"]+)"|(.+?\.exe))(.*)$') {
        throw 'Could not identify the OpenSSH server executable.'
    }
    $server = if ($Matches[1]) { $Matches[1] } else { $Matches[2] }
    $serviceOptions = $Matches[3].Trim()
    $server = [Environment]::ExpandEnvironmentVariables($server)
    if ((Split-Path -Leaf $server) -ine 'sshd.exe' -or -not (Test-Path -LiteralPath $server -PathType Leaf)) {
        throw 'Could not identify the OpenSSH server executable.'
    }

    $options = @('-T')
    $configFlag = [regex]::Match($serviceOptions,'(?:^|\s)-f\s+(?:"([^"]+)"|(\S+))')
    if ($configFlag.Success) {
        $config = if ($configFlag.Groups[1].Success) { $configFlag.Groups[1].Value } else { $configFlag.Groups[2].Value }
        $options += @('-f',[Environment]::ExpandEnvironmentVariables($config))
        $serviceOptions = $serviceOptions.Remove($configFlag.Index,$configFlag.Length).Trim()
    }
    if ($serviceOptions -and $serviceOptions -notmatch '^(?:-[De](?:\s+|$))+$') {
        throw 'The OpenSSH service has startup options that require manual key enrollment.'
    }

    $connection = $env:SSH_CONNECTION -split ' '
    if ($connection.Count -ne 4 -or -not $env:USERNAME) { throw 'Could not identify the current SSH session.' }
    $context = 'user={0},host={1},addr={1},laddr={2},lport={3}' -f $env:USERNAME.ToLowerInvariant(),
        $connection[0],$connection[2],$connection[3]
    $effective = & $server @options -C $context
    if ($LASTEXITCODE -ne 0) { throw 'Could not read the effective OpenSSH server configuration for this account.' }
    if ($effective -notcontains 'pubkeyauthentication yes' -or $effective -contains 'usedns yes') {
        throw 'The OpenSSH authentication configuration requires manual key enrollment.'
    }
    $entry = @($effective | Where-Object { $_ -match '^authorizedkeysfile\s+' })
    if ($entry.Count -ne 1) { throw 'Could not identify the configured AuthorizedKeysFile.' }
    $paths = ($entry[0] -replace '^authorizedkeysfile\s+','').Replace('\','/')
    $paths = [regex]::Replace($paths,[regex]::Escape($env:USERPROFILE.Replace('\','/')),'%h','IgnoreCase')
    $paths = [regex]::Replace($paths,[regex]::Escape($env:ProgramData.Replace('\','/')),'__PROGRAMDATA__','IgnoreCase')
    foreach ($path in $paths.Trim() -split '\s+') {
        if ($path -match '^(?:%h/|~/)?\.ssh/authorized_keys2?$') {
            Join-Path $env:USERPROFILE ($path -replace '^(?:%h/|~/)','')
        } elseif ($path -ieq '__PROGRAMDATA__/ssh/administrators_authorized_keys') {
            Join-Path $env:ProgramData 'ssh/administrators_authorized_keys'
        } else {
            throw "AuthorizedKeysFile uses a custom location. Enroll the key manually using the server configuration."
        }
    }
}

function Test-KeyListed([string]$Contents) {
    $pattern = '(?:^|\s)' + [regex]::Escape($keyType) + '\s+' + [regex]::Escape($keyBlob) + '(?:\s|$)'
    foreach ($line in ($Contents -split '\r?\n')) {
        if ($line -cnotmatch '^\s*#' -and $line -cmatch $pattern) { return $true }
    }
    return $false
}

function Open-KeyFile([string]$Path, [bool]$Shared) {
    if ([IO.File]::Exists($Path)) {
        return [IO.File]::Open($Path,[IO.FileMode]::Open,[IO.FileAccess]::ReadWrite,[IO.FileShare]::Read)
    }
    $admin = New-Object Security.Principal.SecurityIdentifier 'S-1-5-32-544'
    $system = New-Object Security.Principal.SecurityIdentifier 'S-1-5-18'
    $security = New-Object Security.AccessControl.FileSecurity
    $security.SetAccessRuleProtection($true,$false)
    $principals = @($admin,$system)
    $owner = $admin
    if (-not $Shared) {
        $owner = [Security.Principal.WindowsIdentity]::GetCurrent().User
        $principals += $owner
    }
    $security.SetOwner($owner)
    foreach ($principal in $principals) {
        $rule = New-Object Security.AccessControl.FileSystemAccessRule($principal,'FullControl','Allow')
        $security.AddAccessRule($rule)
    }
    return New-Object IO.FileStream($Path,[IO.FileMode]::CreateNew,[Security.AccessControl.FileSystemRights]::FullControl,
        [IO.FileShare]::Read,4096,[IO.FileOptions]::None,$security)
}

try {
    $files = @(Get-AuthorizedKeyPaths)
    foreach ($file in $files) {
        Assert-KeyPath $file
        if ([IO.File]::Exists($file) -and (Test-KeyListed ([IO.File]::ReadAllText($file)))) {
            Write-Host "The public key is already listed in $file."
            return
        }
    }
    $destination = $files[0]
    $shared = (Split-Path -Leaf $destination) -ieq 'administrators_authorized_keys'
    $parent = Split-Path -Parent $destination
    if (-not $shared) { [void][IO.Directory]::CreateDirectory($parent) }
    $stream = Open-KeyFile $destination $shared
    try {
        $length = $stream.Length
        $reader = New-Object IO.BinaryReader($stream)
        $existing = $reader.ReadBytes([int]$length)
        if ($existing.Length -ne $length -or $existing -contains [byte]0) {
            throw 'AuthorizedKeysFile is unreadable or uses UTF-16. Use an ASCII or UTF-8 key file.'
        }
        if (Test-KeyListed ([Text.Encoding]::UTF8.GetString($existing))) {
            Write-Host "The public key is already listed in $destination."
            return
        }
        $separator = if ($length -and $existing[$existing.Length - 1] -ne 10) { "`r`n" } else { '' }
        $addition = [Text.Encoding]::ASCII.GetBytes("$separator$keyType $keyBlob`r`n")
        try {
            $stream.Write($addition,0,$addition.Length)
            $stream.Flush()
        } catch {
            $stream.SetLength($length)
            throw
        }
        Write-Host "Added the public key to $destination."
    } finally {
        $stream.Dispose()
    }
} catch {
    [Console]::Error.WriteLine($_.Exception.Message)
    [Console]::Error.WriteLine('For manual enrollment, append the .pub key to the configured AuthorizedKeysFile using the VM console, then retry setup.')
    exit 1
}
