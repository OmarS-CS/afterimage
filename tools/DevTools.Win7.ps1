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
function Run-Test([string]$Name, [string[]]$Arguments) {
    $ErrorActionPreference = 'Continue'
    & (Join-Path $dir $Name) @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Name failed with exit code $LASTEXITCODE." }
}
Run-Test 'darkroom-tests.exe' @('--gtest_brief=1')
Run-Test 'darkroom-qt-probe.exe' @('-platform','offscreen')
Run-Test 'darkroom-qt-shell-test.exe' @('-platform','offscreen')
$env:QT_QPA_FONTDIR = ''
Run-Test 'darkroom-qt-probe.exe' @('-platform','windows')
'Windows 7 SP1 runtime checks passed.'
