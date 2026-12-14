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

# Watch-face asset is stored on the FAT32 SD card as /sdcard/blackhole.bin.
# Use tools\append_anim.py only for the legacy app-tail layout.

idf.py -p $Port flash
