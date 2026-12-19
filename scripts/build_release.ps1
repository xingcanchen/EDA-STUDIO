param(
    [string]$OutZip = ""
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path | Split-Path -Parent
if (-not $OutZip) {
    $OutZip = Join-Path $root 'outputs\EDA_Studio_v1.0.0_win64.zip'
}
$stage = 'D:\eda\release_stage_eda_studio\EDA_Studio_v1.0.0'
if (Test-Path -LiteralPath $stage) { Remove-Item -Recurse -Force -LiteralPath $stage }
New-Item -ItemType Directory -Force -Path $stage | Out-Null

# Copy clean source, compiled pyd, docs, examples, pdks, scripts, tests, selected outputs (exclude .venv, build, caches, temp video frames!)
$dirs = @('cpp','python','pdks','examples','tests','scripts','third_party')
foreach ($d in $dirs) {
    Copy-Item -Recurse -Force -LiteralPath (Join-Path $root $d) -Destination (Join-Path $stage $d)
}
# Remove __pycache__ and .pytest_cache inside stage
Get-ChildItem -LiteralPath $stage -Recurse -Directory -Filter '__pycache__' -ErrorAction SilentlyContinue | Remove-Item -Recurse -Force

# Copy root files
Get-ChildItem -LiteralPath $root -File | ForEach-Object {
    Copy-Item -Force -LiteralPath $_.FullName -Destination (Join-Path $stage $_.Name)
}

# Copy key deliverable outputs (benchmarks, screenshots, videos, flagship reports)
New-Item -ItemType Directory -Force -Path "$stage\outputs\benchmarks","$stage\outputs\screenshots","$stage\outputs\videos" | Out-Null
if (Test-Path "$root\outputs\benchmarks") { Copy-Item -Recurse -Force "$root\outputs\benchmarks\*" "$stage\outputs\benchmarks\" }
if (Test-Path "$root\outputs\screenshots") { Copy-Item -Recurse -Force "$root\outputs\screenshots\*" "$stage\outputs\screenshots\" }
if (Test-Path "$root\outputs\videos") { Copy-Item -Recurse -Force "$root\outputs\videos\*.mp4" "$stage\outputs\videos\" -ErrorAction SilentlyContinue }

# Copy test_core.exe binary if built
if (Test-Path 'D:\eda\eda_studio_build\test_core.exe') {
    New-Item -ItemType Directory -Force -Path "$stage\bin" | Out-Null
    Copy-Item -Force 'D:\eda\eda_studio_build\test_core.exe' "$stage\bin\test_core.exe"
}

if (Test-Path -LiteralPath $OutZip) { Remove-Item -Force -LiteralPath $OutZip }
Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::CreateFromDirectory($stage, $OutZip, [System.IO.Compression.CompressionLevel]::Optimal, $false)
$sz = [math]::Round((Get-Item -LiteralPath $OutZip).Length / 1MB, 1)
Write-Output "Release packaged: $OutZip ($sz MB)"
