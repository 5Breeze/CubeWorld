param(
    [string]$ProjectRoot = (Get-Location).Path,
    [switch]$Build,
    [string]$UploadPort = ""
)

$ErrorActionPreference = "Stop"
$root = (Resolve-Path $ProjectRoot).Path
$externalWorld = Join-Path $root "src\external_world.c"
$sdkDefaults = Join-Path $root "sdkconfig.defaults"

if (-not (Test-Path (Join-Path $root "platformio.ini"))) {
    throw "ProjectRoot does not contain platformio.ini: $root"
}
if (-not (Test-Path $externalWorld) -or -not (Test-Path $sdkDefaults)) {
    throw "Required project files are missing under: $root"
}

$source = Get-Content $externalWorld -Raw
$defaults = Get-Content $sdkDefaults -Raw

if ($source -notmatch 'WORLD_NAND_CLOCK_HZ\s+\(40 \* 1000 \* 1000\)') {
    throw "external_world.c is not configured for 40 MHz. Apply the v14.5 files first."
}
if ($source -notmatch 'SPI_NAND_IO_MODE_QIO') {
    throw "external_world.c is not configured for QIO. Apply the v14.5 files first."
}
if ($defaults -notmatch 'CONFIG_NAND_FLASH_VERIFY_WRITE=n') {
    throw "sdkconfig.defaults does not disable NAND write verification."
}

$generatedSdkconfig = Join-Path $root "sdkconfig.esp32s3_n16r8"
$pioDir = Join-Path $root ".pio"
Remove-Item $generatedSdkconfig -Force -ErrorAction SilentlyContinue
Remove-Item $pioDir -Recurse -Force -ErrorAction SilentlyContinue

Write-Host "QIO 40 MHz configuration verified."
Write-Host "Removed generated sdkconfig and .pio cache."

Push-Location $root
try {
    if ($UploadPort) {
        & pio run -t upload --upload-port $UploadPort
        if ($LASTEXITCODE -ne 0) { throw "PlatformIO upload failed with exit code $LASTEXITCODE" }
    } elseif ($Build) {
        & pio run
        if ($LASTEXITCODE -ne 0) { throw "PlatformIO build failed with exit code $LASTEXITCODE" }
    }
} finally {
    Pop-Location
}
