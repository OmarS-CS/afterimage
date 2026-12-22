# This test runs with Windows PowerShell 2.0 on Windows 7.
$ErrorActionPreference = 'Stop'
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
if ([Environment]::OSVersion.Version.ToString() -notmatch '^6\.1\.7601(\.|$)' -or
    $env:PROCESSOR_ARCHITECTURE -ne 'AMD64') { throw 'Expected Windows 7 SP1 x64.' }
Set-Location -LiteralPath $dir
$env:TEMP = (New-Item -ItemType Directory -Path (Join-Path $dir 'tmp')).FullName
$env:TMP = $env:TEMP
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
$env:QT_PLUGIN_PATH = ''
$env:QT_QPA_PLATFORM_PLUGIN_PATH = ''
$env:QT_QPA_FONTDIR = Join-Path $env:SystemRoot 'Fonts'
function Run-Test([string]$Name, [string[]]$Arguments, [switch]$QuietLifecycle) {
    # PowerShell 2.0 can split native stderr lines when merging its streams.
    $stdout = Join-Path $env:TEMP "$Name.stdout"
    $stderr = Join-Path $env:TEMP "$Name.stderr"
    $process = Start-Process -FilePath (Join-Path $dir $Name) -ArgumentList $Arguments -WorkingDirectory $dir `
        -NoNewWindow -Wait -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
    try {
        $process.WaitForExit()
        $code = $process.ExitCode
    } finally { $process.Dispose() }
    # The JPEG fixtures contain single digits, "invalid JPEG contents", "sample", or "source".
    $fixtureWarning = '^Not a JPEG file: starts with 0x(31 0xff|33 0xff|69 0x6e|73 0x61|73 0x6f)$'
    foreach ($message in (Get-Content -LiteralPath $stdout,$stderr)) {
        $text = $message.Trim()
        if ($QuietLifecycle -and $code -eq 0 -and
            ($text -ceq 'This plugin does not support propagateSizeHints()' -or $text -cmatch $fixtureWarning)) {
            continue
        }
        $message
    }
    if ($code -ne 0) { throw "$Name failed with exit code $code." }
}
Run-Test 'afterimage-tests.exe' @('--gtest_brief=1')
Run-Test 'afterimage-qt-probe.exe' @('-platform','offscreen')
Run-Test 'afterimage-qt-shell-test.exe' @('-platform','offscreen') -QuietLifecycle
'Qt catalog lifecycle passed.'
$env:QT_QPA_FONTDIR = ''
Run-Test 'afterimage-qt-probe.exe' @('-platform','windows')
'Windows 7 SP1 runtime checks passed.'
