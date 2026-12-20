#requires -Version 5.1
param(
    [string]$Port = "COM7"
)

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
chcp 65001 | Out-Null

$Root = Split-Path -Parent $PSScriptRoot

Write-Host "Flashing recovery + main to $Port..." -ForegroundColor Green
& (Join-Path $Root "tools\flash_all.ps1") -Port $Port -NoBuild

Write-Host "Monitor $Port (2 Mbaud)..." -ForegroundColor Green
$Env:IDF_PATH = "C:\esp\v5.4.4\esp-idf"
& "$Env:IDF_PATH\export.ps1" | Out-Null
Push-Location $Root
try {
    idf.py -p $Port monitor
} finally {
    Pop-Location
}
