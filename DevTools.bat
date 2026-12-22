@echo off
setlocal
set "AFTERIMAGE_DEV_ROOT=%~dp0"
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -ExecutionPolicy Bypass -Command "$root=$env:AFTERIMAGE_DEV_ROOT; & ([scriptblock]::Create([IO.File]::ReadAllText((Join-Path $root 'tools/DevTools.ps1')))) -RepositoryRoot $root" & exit /b
