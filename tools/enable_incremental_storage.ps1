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
    $match = Select-String -Path $Path -Pattern $Pattern -Quiet
    if (-not $match) {
        throw $Message
    }
}

Require-Text ".\tools\templates\bareiron_storage.c" "JOURNAL_COMPACT_BYTES" `
    "The v14.6 storage template is not installed."
Require-Text ".\tools\templates\bareiron_storage.h" "BAREIRON_STORAGE_PAGE_SIZE" `
    "The v14.6 storage header is not installed."
Require-Text ".\src\external_world.c" "WORLD_NAND_MAX_TRANSFER_SIZE \(32 \* 1024\)" `
    "external_world.c is not configured for 32 KiB NAND transfers."
Require-Text ".\sdkconfig.defaults" "CONFIG_FATFS_IMMEDIATE_FSYNC=n" `
    "sdkconfig.defaults does not contain the v14.6 FATFS sync profile."

Write-Host "Applying the generated Bareiron storage adapter..."
python .\tools\bootstrap_bareiron.py
if ($LASTEXITCODE -ne 0) {
    throw "bootstrap_bareiron.py failed"
}

$RegistryC = ".\components\bareiron\src\registries.c"
$RegistryH = ".\components\bareiron\include\registries.h"
if (-not (Test-Path $RegistryC) -or -not (Test-Path $RegistryH)) {
    throw "Bareiron registries are missing. Run: python tools\generate_registries.py"
}

Remove-Item ".\sdkconfig.esp32s3_n16r8" -Force -ErrorAction SilentlyContinue
Remove-Item ".\.pio" -Recurse -Force -ErrorAction SilentlyContinue

Write-Host "v14.6 incremental storage installed and build cache removed."
Write-Host "  journal page: 2048 bytes"
Write-Host "  base I/O buffer: 32768 bytes"
Write-Host "  AP DMA fallback: 32768 / 16384 / 8192 bytes"
Write-Host "  NAND max transfer: 32768 bytes"

if ($UploadPort) {
    pio run -t upload --upload-port $UploadPort
    exit $LASTEXITCODE
}
if ($Build) {
    pio run
    exit $LASTEXITCODE
}
