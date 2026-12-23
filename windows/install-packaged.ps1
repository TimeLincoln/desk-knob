# Installs the packaged Desk Knob (this folder) for this user and starts it at login. Run from the unzipped folder:
#   powershell -ExecutionPolicy Bypass -File install.ps1
$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$dest = Join-Path $env:LOCALAPPDATA "desk-knob\app"
$startup = Join-Path ([Environment]::GetFolderPath("Startup")) "Desk Knob.lnk"

Get-Process desk-knob -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 500
if (Test-Path $dest) { Remove-Item $dest -Recurse -Force }
New-Item -ItemType Directory -Force $dest | Out-Null
Copy-Item (Join-Path $here "desk-knob\*") $dest -Recurse -Force

$link = (New-Object -ComObject WScript.Shell).CreateShortcut($startup)
$link.TargetPath = Join-Path $dest "desk-knob.exe"
$link.WorkingDirectory = $dest
$link.Save()

Start-Process (Join-Path $dest "desk-knob.exe") -WorkingDirectory $dest
Write-Host "Installed. It starts by itself when you log in. Use the tray icon (bottom right) for the settings."
