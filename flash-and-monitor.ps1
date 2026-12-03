#requires -Version 5.1
param(
    [string]$Port = "COM7"
)

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
chcp 65001 | Out-Null

$env:IDF_PATH = "C:\esp\v5.4.4\esp-idf"
& "$env:IDF_PATH\export.ps1"

Write-Host "Flashing $Port..." -ForegroundColor Green
idf.py -p $Port flash

Write-Host "Monitor $Port (2 Mbaud)..." -ForegroundColor Green
idf.py -p $Port monitor
