# Removes Desk Knob for Windows (the settings file in %APPDATA%\desk-knob.json is kept).
$dest = Join-Path $env:LOCALAPPDATA "desk-knob"
Get-Process pythonw -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$dest*" } | Stop-Process -Force
Remove-Item (Join-Path ([Environment]::GetFolderPath("Startup")) "Desk Knob.lnk") -ErrorAction SilentlyContinue
Remove-Item $dest -Recurse -Force -ErrorAction SilentlyContinue
Write-Host "Removed."
