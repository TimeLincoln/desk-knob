# Desk Knob for Windows

The same program as `host/knob_stats.py`, for Windows 10 and 11. It sends the knob the PC stats, the volume, what is playing, the clock and weather,
Claude usage and alarms. It was written on Linux and has **not been run on Windows yet**: expect to fix things on first use.

    powershell -ExecutionPolicy Bypass -File windows\install.ps1

It installs to `%LOCALAPPDATA%\desk-knob`, starts at login and puts an icon in the tray (Settings, Set up a knob, Quit). Settings are in `%APPDATA%\desk-knob.json`.
To see what it sends: `%LOCALAPPDATA%\desk-knob\venv\Scripts\python.exe %LOCALAPPDATA%\desk-knob\knob_win.py --print`.

| | Linux | Windows |
|---|---|---|
| CPU, RAM, network | /proc | psutil |
| CPU and GPU temperature | hwmon | LibreHardwareMonitor, if it is running; GPU also nvidia-smi |
| Volume | wpctl | pycaw |
| Now playing, covers, scrubbing | MPRIS | the Windows media session (winrt) |
| Desktop notifications on the knob | yes | **not supported** |
| Settings | GTK app | Tk window from the tray icon |
| Setting up a new knob | GTK window | Tk window, by itself the first time |
