# Packages the portable release: copies the release executable into publish\Portable,
# reports its size/hash and lists its DLL imports so unexpected dependencies are visible.
param(
  [string]$Configuration = "release"
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$source = Join-Path $root "build\out\$Configuration\bin\TaskTile.exe"
$targetDir = Join-Path $root "publish\Portable"
$target = Join-Path $targetDir "TaskTile.exe"

if (-not (Test-Path $source)) {
  Write-Error "Release executable not found: $source  (run build\scripts\build.bat release)"
  exit 1
}
New-Item -ItemType Directory -Force -Path $targetDir | Out-Null
Copy-Item $source $target -Force

$item = Get-Item $target
$hash = (Get-FileHash $target -Algorithm SHA256).Hash
Write-Output "packaged: $target"
Write-Output ("size:     {0:N0} bytes ({1:N0} KB)" -f $item.Length, ($item.Length / 1KB))
Write-Output "sha256:   $hash"

$dumpbin = Get-Command dumpbin.exe -ErrorAction SilentlyContinue
if ($dumpbin) {
  Write-Output "--- imports ---"
  & $dumpbin.Source /nologo /dependents $target | Select-String -Pattern "\.dll" | ForEach-Object { $_.Line.Trim() }
} else {
  Write-Output "(dumpbin not on PATH; run from a Developer Command Prompt to list imports)"
}

$dataDir = Join-Path $targetDir "Data"
if (Test-Path $dataDir) {
  Write-Output "note: existing Data\ folder left untouched (user data)"
} else {
  Write-Output "note: Data\ will be created next to the executable on first run"
}
