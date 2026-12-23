# Flash a Desk Knob firmware file from the releases page onto a knob (Windows).
#   powershell -ExecutionPolicy Bypass -File flash-release.ps1 [desk-knob-X.Y.Z.bin]
# Needs Python 3.8 or newer (python.org or the Microsoft Store). With no file it uses a desk-knob-*.bin next to this script,
# or downloads the latest release. Quit the Desk Knob program first (tray icon, Quit).
$ErrorActionPreference = "Stop"
Set-Location (Split-Path -Parent $MyInvocation.MyCommand.Path)
$venv = Join-Path $env:LOCALAPPDATA "desk-knob-flash"
if (-not (Test-Path "$venv\Scripts\python.exe")) { python -m venv $venv }
& "$venv\Scripts\python.exe" -c "import esptool, serial" 2>$null
if ($LASTEXITCODE -ne 0) { & "$venv\Scripts\python.exe" -m pip install -q "esptool>=5,<6" pyserial }
& "$venv\Scripts\python.exe" flash_release.py @args
