param([string]$ProjectDir = $PSScriptRoot)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $ProjectDir).Path
$files = @('zlauncher.exe', 'zl-install.dll', 'window-lock.jar')
foreach ($name in $files) {
    $path = Join-Path $root $name
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Missing $path. Build v1.0.0 first." }
}
$out = Join-Path $root 'Zlauncher-v1.0.0-portable.zip'
$paths = @($files | ForEach-Object { Join-Path $root $_ })
Compress-Archive -LiteralPath $paths -DestinationPath $out -Force
Write-Host "Created $out"
