<#
.SYNOPSIS
Flash prebuilt TouchVault binaries to an ESP32-U using esptool.
.PARAMETER Port
Optional serial port (for example COM3). If omitted, esptool auto-detects.
.PARAMETER Baud
Upload baud rate (default 460800).
#>
[CmdletBinding()]
param(
    [string]$Port = "",
    [int]$Baud = 460800
)

$ErrorActionPreference = "Stop"

$RepoRoot = Split-Path -Parent $PSScriptRoot
$PrebuiltDir = Join-Path $RepoRoot "firmware\prebuilt"

$Bootloader = Join-Path $PrebuiltDir "bootloader.bin"
$PartTable = Join-Path $PrebuiltDir "partition-table.bin"
$AppBin = Join-Path $PrebuiltDir "touchvault.bin"

foreach ($file in @($Bootloader, $PartTable, $AppBin)) {
    if (-not (Test-Path -LiteralPath $file)) {
        Write-Error "Missing prebuilt binary: $file. Build firmware first or download release binaries."
        exit 1
    }
}

$EsptoolCmd = $null
$EsptoolBaseArgs = @()

if (Get-Command "esptool.py" -ErrorAction SilentlyContinue) {
    $EsptoolCmd = "esptool.py"
} elseif (Get-Command "esptool" -ErrorAction SilentlyContinue) {
    $EsptoolCmd = "esptool"
} elseif (Get-Command "python" -ErrorAction SilentlyContinue) {
    $EsptoolCmd = "python"
    $EsptoolBaseArgs = @("-m", "esptool")
} else {
    Write-Error "Neither esptool.py, esptool, nor python was found on PATH. Activate ESP-IDF or install esptool."
    exit 1
}

$ArgsList = @() + $EsptoolBaseArgs + @("--chip", "esp32")
if ($Port -ne "") {
    $ArgsList += @("--port", $Port)
}
$ArgsList += @(
    "--baud", "$Baud",
    "--before", "default_reset",
    "--after", "hard_reset",
    "write_flash",
    "-z",
    "--flash_mode", "dio",
    "--flash_freq", "40m",
    "--flash_size", "4MB",
    "0x1000", $Bootloader,
    "0x8000", $PartTable,
    "0x10000", $AppBin
)

Write-Host "Flashing TouchVault prebuilt binaries to ESP32..."
& $EsptoolCmd @ArgsList
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}
Write-Host "TouchVault flash complete."
