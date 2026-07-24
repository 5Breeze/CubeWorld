param(
    [Parameter(Mandatory = $true)]
    [string]$ProjectRoot,
    [switch]$Build,
    [string]$UploadPort = ""
)

$ErrorActionPreference = "Stop"
$PatchRoot = (Resolve-Path -LiteralPath $PSScriptRoot).Path
$ProjectRoot = (Resolve-Path -LiteralPath $ProjectRoot).Path

if (-not (Test-Path -LiteralPath (Join-Path $ProjectRoot "platformio.ini"))) {
    throw "ProjectRoot does not contain platformio.ini: $ProjectRoot"
}

$payload = Join-Path $PatchRoot "payload\src"
$target = Join-Path $ProjectRoot "src"
$files = @(
    "CMakeLists.txt",
    "external_world.c",
    "web_portal.c",
    "portal_bg.c",
    "portal_bg.h"
)

Write-Host "Active project: $ProjectRoot"
Write-Host "Patch payload:  $payload"

foreach ($name in $files) {
    $sourcePath = Join-Path $payload $name
    $targetPath = Join-Path $target $name
    if (-not (Test-Path -LiteralPath $sourcePath)) {
        throw "Missing patch payload: $sourcePath"
    }
    Copy-Item -LiteralPath $sourcePath -Destination $targetPath -Force
    Write-Host "Replaced src\$name"
}

$oldAsset = Join-Path $ProjectRoot "src\assets\portal-bg.webp"
if (Test-Path -LiteralPath $oldAsset) {
    Remove-Item -LiteralPath $oldAsset -Force
    Write-Host "Removed obsolete src\assets\portal-bg.webp"
}

# Verify the exact files which PlatformIO will compile.
$cmakePath = Join-Path $ProjectRoot "src\CMakeLists.txt"
$cmakeText = Get-Content -LiteralPath $cmakePath -Raw
if ($cmakeText -match "EMBED_FILES|EMBED_TXTFILES|portal-bg\.webp") {
    throw "src/CMakeLists.txt still contains the obsolete embedded-file rule."
}
if ($cmakeText -notmatch '"portal_bg\.c"') {
    throw "src/CMakeLists.txt does not compile portal_bg.c."
}

$externalPath = Join-Path $ProjectRoot "src\external_world.c"
$externalText = Get-Content -LiteralPath $externalPath -Raw
if ($externalText -match "const\s+spi_nand_flash_config_t\s+nand_config") {
    throw "src/external_world.c is still the old const version."
}
if ($externalText -notmatch "spi_nand_flash_config_t\s+nand_config") {
    throw "Could not find the corrected NAND configuration declaration."
}

$configFiles = Get-ChildItem -LiteralPath $ProjectRoot -Recurse -File -ErrorAction SilentlyContinue |
    Where-Object {
        $_.FullName -notlike "*\.pio\*" -and
        $_.FullName -notlike "*\__pycache__\*" -and
        ($_.Name -eq "CMakeLists.txt" -or $_.Name -eq "platformio.ini" -or $_.Extension -eq ".cmake" -or $_.Extension -eq ".py")
    }
$bad = $configFiles | Select-String -Pattern "EMBED_FILES|EMBED_TXTFILES|portal-bg\.webp" -ErrorAction SilentlyContinue
if ($bad) {
    $bad | ForEach-Object {
        Write-Host ("OBSOLETE REFERENCE: {0}:{1}: {2}" -f $_.Path, $_.LineNumber, $_.Line.Trim())
    }
    throw "Another active build configuration still registers portal-bg.webp."
}

$buildDir = Join-Path $ProjectRoot ".pio"
if (Test-Path -LiteralPath $buildDir) {
    Remove-Item -LiteralPath $buildDir -Recurse -Force
}
if (Test-Path -LiteralPath $buildDir) {
    throw "Could not remove .pio. Close PlatformIO monitor/build tasks and retry."
}

Write-Host ""
Write-Host "FORCE FIX APPLIED AND VERIFIED"
Write-Host "- no EMBED_FILES references in active build configs"
Write-Host "- portal_bg.c is compiled directly"
Write-Host "- NAND config is non-const"
Write-Host "- .pio was deleted"

if ($Build -or $UploadPort) {
    $pio = Join-Path $env:USERPROFILE ".platformio\penv\Scripts\platformio.exe"
    if (-not (Test-Path -LiteralPath $pio)) {
        throw "PlatformIO executable not found: $pio"
    }
    Push-Location -LiteralPath $ProjectRoot
    try {
        if ($UploadPort) {
            & $pio run --target upload --upload-port $UploadPort
        } else {
            & $pio run
        }
        if ($LASTEXITCODE -ne 0) {
            throw "PlatformIO returned exit code $LASTEXITCODE"
        }
    }
    finally {
        Pop-Location
    }
}
