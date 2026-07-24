param(
    [switch]$Build
)

$ErrorActionPreference = "Stop"
$ProjectRoot = Split-Path -Parent $PSScriptRoot
Set-Location $ProjectRoot

if (-not (Test-Path -LiteralPath ".\platformio.ini")) {
    throw "platformio.ini not found in $ProjectRoot"
}

$CMakePath = ".\src\CMakeLists.txt"
$CMakeText = Get-Content -LiteralPath $CMakePath -Raw

if ($CMakeText -match "EMBED_FILES|portal-bg\.webp") {
    throw "src/CMakeLists.txt is still the old v14 file. Use the v14.2 project or overwrite src/CMakeLists.txt."
}
if ($CMakeText -notmatch '"portal_bg\.c"') {
    throw "portal_bg.c is not registered in src/CMakeLists.txt."
}
if (-not (Test-Path -LiteralPath ".\src\portal_bg.c")) {
    throw "src/portal_bg.c is missing."
}

Write-Host "CMake background embedding configuration: OK"
Write-Host "Project: $ProjectRoot"

if (Test-Path -LiteralPath ".\.pio") {
    Write-Host "Removing stale .pio build directory..."
    Remove-Item -LiteralPath ".\.pio" -Recurse -Force
}

if ($Build) {
    $Pio = Get-Command pio -ErrorAction SilentlyContinue
    if ($null -ne $Pio) {
        & $Pio.Source run
    } else {
        $Fallback = Join-Path $env:USERPROFILE ".platformio\penv\Scripts\platformio.exe"
        if (-not (Test-Path -LiteralPath $Fallback)) {
            throw "PlatformIO executable not found."
        }
        & $Fallback run
    }
    if ($LASTEXITCODE -ne 0) {
        exit $LASTEXITCODE
    }
}
