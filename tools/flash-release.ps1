# Flash a Desk Knob firmware file from the releases page onto a knob (Windows).
#   powershell -ExecutionPolicy Bypass -File flash-release.ps1 [desk-knob-X.Y.Z.bin]
# Needs Python 3.8 or newer (python.org or the Microsoft Store). With no file it uses a desk-knob-*.bin next to this script,
# or downloads the latest release. Quit the Desk Knob program first (tray icon, Quit).
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$venv = Join-Path $env:LOCALAPPDATA "desk-knob-flash"
$py = "$venv\Scripts\python.exe"
if (-not (Test-Path $py)) { python -m venv $venv; if ($LASTEXITCODE -ne 0) { Write-Host "Python 3.8 or newer is needed (python.org)."; exit 1 } }
$ErrorActionPreference = "Continue"
& $py -c "import esptool, serial" *> $null
if ($LASTEXITCODE -ne 0) {
    & $py -m pip install --quiet --disable-pip-version-check "esptool>=5,<6" pyserial
    if ($LASTEXITCODE -ne 0) { Write-Host "Could not install esptool (is there an internet connection?)."; exit 1 }
}
& $py (Join-Path $here "flash_release.py") @args  # not Set-Location: a relative file name is meant from where you are
exit $LASTEXITCODE
