#requires -Version 5.1
param(
    [string]$Port = "COM7",
    [switch]$NoBuild
)

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
chcp 65001 | Out-Null

$Root = Split-Path -Parent $PSScriptRoot
$Env:IDF_PATH = "C:\esp\v5.4.4\esp-idf"
& "$Env:IDF_PATH\export.ps1" | Out-Null

if (-not $NoBuild) {
    Write-Host "Building recovery firmware..." -ForegroundColor Cyan
    Push-Location (Join-Path $Root "recovery")
    try {
        idf.py build
        if ($LASTEXITCODE -ne 0) { throw "recovery build failed" }
    } finally {
        Pop-Location
    }

    Write-Host "Building main firmware 1.4.0..." -ForegroundColor Cyan
    Push-Location $Root
    try {
        idf.py build
        if ($LASTEXITCODE -ne 0) { throw "main build failed" }
    } finally {
        Pop-Location
    }
}

$RecoveryBin = Join-Path $Root "recovery\build\smartwatch_recovery.bin"
$MainBin = Join-Path $Root "build\smartwatch_60hz.bin"
$BootloaderBin = Join-Path $Root "build\bootloader\bootloader.bin"
$PartitionBin = Join-Path $Root "build\partition_table\partition-table.bin"
$OtaData = Join-Path $Root "build\ota_data_main.bin"

foreach ($f in @($RecoveryBin, $MainBin, $BootloaderBin, $PartitionBin)) {
    if (-not (Test-Path $f)) {
        throw "Missing image: $f (build recovery and main first)"
    }
}

$recoverySize = (Get-Item $RecoveryBin).Length
if ($recoverySize -gt 0x120000) {
    throw "Recovery image is too large: $recoverySize > 1179648"
}
if ((Get-Item $MainBin).Length -gt 0x760000) {
    throw "Main image is too large: $((Get-Item $MainBin).Length) > 7733248"
}

& python (Join-Path $Root "tools\make_ota_data.py") $OtaData
if ($LASTEXITCODE -ne 0) { throw "failed to generate otadata" }

Write-Host "Flashing recovery + main 1.4.0 to $Port..." -ForegroundColor Green
& python -m esptool --chip esp32s3 -p $Port -b 460800 `
    --before default_reset --after hard_reset write_flash `
    --flash_mode dio --flash_freq 80m --flash_size 16MB `
    0x0 $BootloaderBin `
    0x8000 $PartitionBin `
    0xf000 $OtaData `
    0x20000 $RecoveryBin `
    0x140000 $MainBin
if ($LASTEXITCODE -ne 0) { throw "flash failed" }

Write-Host "Flash complete." -ForegroundColor Green
