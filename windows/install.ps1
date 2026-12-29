# Installs Desk Knob for Windows for this user and starts it at login.
#   powershell -ExecutionPolicy Bypass -File windows\install.ps1
# Needs Python 3.10 or newer (python.org or the Microsoft Store).
$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$dest = Join-Path $env:LOCALAPPDATA "desk-knob"
$startup = Join-Path ([Environment]::GetFolderPath("Startup")) "Desk Knob.lnk"

# stop one that is already running
Get-Process pythonw -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$dest*" } | Stop-Process -Force

New-Item -ItemType Directory -Force $dest | Out-Null
foreach ($f in "..\host\knob_config.py", "..\host\knob_stats.py", "..\host\knob_lan.py", "..\host\knob_update.py", "..\host\knob_version.py", "..\host\knob_setup.py", "..\host\setup-knob.png", "..\host\setup-turn.png", "knob_win.py", "knob_win_settings.py", "knob_win_setup.py", "desk-knob.ico") {
    Copy-Item (Join-Path $here $f) $dest -Force
}
if (-not (Test-Path "$dest\venv\Scripts\python.exe")) { python -m venv "$dest\venv" }
& "$dest\venv\Scripts\python.exe" -m pip install --quiet --upgrade --disable-pip-version-check pip
& "$dest\venv\Scripts\python.exe" -m pip install --quiet --disable-pip-version-check -r (Join-Path $here "requirements.txt")

$shell = New-Object -ComObject WScript.Shell
$link = $shell.CreateShortcut($startup)
$link.TargetPath = "$dest\venv\Scripts\pythonw.exe"
$link.Arguments = "`"$dest\knob_win.py`""
$link.WorkingDirectory = $dest
$link.Save()

Start-Process "$dest\venv\Scripts\pythonw.exe" -ArgumentList "`"$dest\knob_win.py`"" -WorkingDirectory $dest
Write-Host "Installed. It starts by itself when you log in. Use the tray icon (bottom right) for the settings."
Write-Host "To see its output while trying it:  $dest\venv\Scripts\python.exe $dest\knob_win.py --print"
