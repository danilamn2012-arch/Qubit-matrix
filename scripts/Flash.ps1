param(
    [Parameter(Mandatory = $true)][string]$Port,
    [ValidateSet(115200, 230400, 460800, 921600)][int]$Baud = 460800
)
$ErrorActionPreference = 'Stop'
$tool = Get-Command esptool -ErrorAction SilentlyContinue
if ($tool) { $executable = $tool.Source; $prefix = @() }
else {
    $packageDir = Join-Path $env:LOCALAPPDATA 'Arduino15\packages\esp32\tools\esptool_py'
    $arduinoTool = Get-ChildItem -LiteralPath $packageDir -Directory -ErrorAction SilentlyContinue |
        Sort-Object Name -Descending |
        ForEach-Object { Join-Path $_.FullName 'esptool.exe' } |
        Where-Object { Test-Path -LiteralPath $_ } |
        Select-Object -First 1
    if ($arduinoTool) { $executable = $arduinoTool; $prefix = @() }
    else { $executable = 'python'; $prefix = @('-m', 'esptool') }
}
$images = @('bootloader.bin', 'partition-table.bin', 'ota_data_initial.bin', 'QubitMatrix.bin')
foreach ($image in $images) {
    if (-not (Test-Path -LiteralPath (Join-Path $PSScriptRoot $image))) {
        throw "Missing firmware segment $image"
    }
}
$detected = & $executable @prefix --chip esp32s3 --port $Port flash_id 2>&1
$detectedCode = $LASTEXITCODE
$detected | Write-Output
if ($detectedCode -ne 0 -or ($detected -join ' ') -notmatch 'Detected flash size:\s*16\s*MB') {
    throw 'Qubit Matrix needs an ESP32-S3 with 16 MB flash'
}
Push-Location -LiteralPath $PSScriptRoot
try {
    $segments = @('0x0', 'bootloader.bin', '0x8000', 'partition-table.bin', '0xe000', 'ota_data_initial.bin', '0x10000', 'QubitMatrix.bin')
    & $executable @prefix --chip esp32s3 --port $Port --baud $Baud write_flash @segments
    if ($LASTEXITCODE -ne 0) { throw 'esptool could not write the firmware' }
} finally { Pop-Location }
