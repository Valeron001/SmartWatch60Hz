param(
    [string]$Port = "COM14",
    [switch]$SkipBuild
)

$ErrorActionPreference = "Stop"

Get-CimInstance Win32_Process |
    Where-Object { $_.CommandLine -match 'esp_idf_monitor|idf_monitor' -and $_.Name -eq 'python.exe' } |
    ForEach-Object { Stop-Process -Id $_.ProcessId -Force }

& "C:\esp\v5.4.4\esp-idf\export.ps1"
if (-not $SkipBuild) {
    idf.py build
}

python tools\append_anim.py --app build\smartwatch_60hz.bin --asset build\anim\blackhole.bin --offset 0x340000 --slot-size 0x7F0000
if ($LASTEXITCODE -ne 0) {
    throw "append_anim failed"
}

idf.py -p $Port flash
