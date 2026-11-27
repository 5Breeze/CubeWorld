param(
    [switch]$Build,
    [string]$UploadPort = ""
)

$ErrorActionPreference = "Stop"
$ProjectRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
Set-Location $ProjectRoot

function Require-Text([string]$Path, [string]$Pattern, [string]$Message) {
    if (-not (Test-Path $Path)) {
        throw "Missing file: $Path"
    }
    if (-not (Select-String -Path $Path -Pattern $Pattern -Quiet)) {
        throw $Message
    }
}

Require-Text ".\tools\templates\worldgen_tail_esp.c" "prepareChunkColumn" `
    "The v14.7 optimized worldgen template is missing."
Require-Text ".\tools\templates\bareiron_block_index.c" "BLOCK_INDEX_BUCKETS" `
    "The v14.7 block index template is missing."
Require-Text ".\tools\templates\bareiron_chunk_cache.c" "BAREIRON_CHUNK_CACHE_ENTRIES" `
    "The v14.7 chunk cache template is missing."
Require-Text ".\tools\templates\bareiron_chunk_stream.c" "CHUNK_STREAM_PREFERRED_BYTES" `
    "The v14.7 chunk stream template is missing."
Require-Text ".\tools\bootstrap_bareiron.py" "_patch_worldgen" `
    "bootstrap_bareiron.py does not contain the v14.7 patches."

Write-Host "Applying v14.7 generated Bareiron patches..."
python .\tools\bootstrap_bareiron.py
if ($LASTEXITCODE -ne 0) {
    throw "bootstrap_bareiron.py failed"
}

$RequiredGenerated = @(
    ".\components\bareiron\src\bareiron_chunk_cache.c",
    ".\components\bareiron\src\bareiron_block_index.c",
    ".\components\bareiron\src\bareiron_chunk_stream.c",
    ".\components\bareiron\src\bareiron_recent_chunks.c"
)
foreach ($Path in $RequiredGenerated) {
    if (-not (Test-Path $Path)) {
        throw "Generated file missing: $Path"
    }
}

$RegistryC = ".\components\bareiron\src\registries.c"
$RegistryH = ".\components\bareiron\include\registries.h"
if (-not (Test-Path $RegistryC) -or -not (Test-Path $RegistryH)) {
    throw "Bareiron registries are missing. Run: python tools\generate_registries.py"
}

python .\tools\validate_chunk_loading.py
if ($LASTEXITCODE -ne 0) {
    throw "validate_chunk_loading.py failed"
}

Remove-Item ".\.pio" -Recurse -Force -ErrorAction SilentlyContinue
Write-Host "v14.7 fast chunk loading installed and .pio removed."
Write-Host "  cache entries: 16 complete chunk columns (~1.25 MiB PSRAM)"
Write-Host "  block index: 512 buckets"
Write-Host "  recent centers: 64 per player, transient"
Write-Host "  TCP aggregation: 32 / 16 / 8 KiB fallback"

if ($UploadPort) {
    pio run -t upload --upload-port $UploadPort
    exit $LASTEXITCODE
}
if ($Build) {
    pio run
    exit $LASTEXITCODE
}
