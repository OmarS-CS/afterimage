$ErrorActionPreference = 'Stop'
$root = '__ROOT__'
if ((Get-Location).Path -ne $root) { throw 'SSH working directory changed.' }
$path = Join-Path $root '__FOLDER__'
$item = Get-Item -LiteralPath $path -Force
if ($item.FullName -ne $path -or $item.Parent.FullName -ne $root -or
    ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'Unexpected staging path.' }
$queue = New-Object 'System.Collections.Generic.Stack[string]'
$queue.Push($path)
while ($queue.Count) {
    $entry = Get-Item -LiteralPath ($queue.Pop()) -Force
    if ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Unexpected reparse point.' }
    if ($entry.PSIsContainer) {
        Get-ChildItem -LiteralPath $entry.FullName -Force | ForEach-Object { $queue.Push($_.FullName) }
    }
}
Remove-Item -LiteralPath $path -Recurse -Force
