#requires -Version 5.1
param(
    [string]$Port = "COM7",
    [switch]$NoBuild
)

# One-time USB update of the partition table (0x8000) and recovery app
# (0x20000) only. NVS (0x9000), otadata (0xf000), phy_init (0x11000),
# diag (0x12000), and both OTA slots are left untouched.

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
chcp 65001 | Out-Null

$Root = Split-Path -Parent $PSScriptRoot
$Env:IDF_PATH = "C:\esp\v5.4.4\esp-idf"
& "$Env:IDF_PATH\export.ps1" | Out-Null

if (-not $NoBuild) {
    Write-Host "Building main project (partition table)..." -ForegroundColor Cyan
    Push-Location $Root
    try {
        idf.py build
        if ($LASTEXITCODE -ne 0) { throw "main build failed" }
    } finally {
        Pop-Location
    }

    Write-Host "Building recovery firmware..." -ForegroundColor Cyan
    Push-Location (Join-Path $Root "recovery")
    try {
        idf.py build
        if ($LASTEXITCODE -ne 0) { throw "recovery build failed" }
    } finally {
        Pop-Location
    }
}

$RecoveryBin = Join-Path $Root "recovery\build\smartwatch_recovery.bin"
$PartitionBin = Join-Path $Root "build\partition_table\partition-table.bin"
foreach ($f in @($RecoveryBin, $PartitionBin)) {
    if (-not (Test-Path $f)) {
        throw "Missing image: $f (build main and recovery first or omit -NoBuild)"
    }
}

if ((Get-Item $RecoveryBin).Length -gt 0x120000) {
    throw "Recovery image is too large: $((Get-Item $RecoveryBin).Length) > 1179648"
}

Write-Host "Flashing partition table @0x8000 + recovery @0x20000 to $Port (NVS/otadata preserved)..." -ForegroundColor Green
& python -m esptool --chip esp32s3 -p $Port -b 460800 `
    --before default_reset --after hard_reset write_flash `
    --flash_mode dio --flash_freq 80m --flash_size 16MB `
    0x8000 $PartitionBin `
    0x20000 $RecoveryBin
if ($LASTEXITCODE -ne 0) { throw "flash failed" }

Write-Host "Layout update complete. Install factory 1.9.0, then custom 1.9.1." -ForegroundColor Green
