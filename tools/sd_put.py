#!/usr/bin/env python3
"""Copy files to the knob's SD card over USB.

    .venv/bin/python tools/sd_put.py art/sd/weather /weather      every file in the folder, to /weather on the card

Pauses the PC program (it holds the serial port) and starts it again afterwards. The knob answers "PUT: go", then wants the bytes
4096 at a time, with a "." from it after each.
"""
import glob
import subprocess
import sys
import time
from pathlib import Path

import serial

source, target = Path(sys.argv[1]), sys.argv[2].rstrip("/")
files = sorted(p for p in source.iterdir() if p.is_file())
port = next(iter(glob.glob("/dev/serial/by-id/*Desk_Knob*")), None) or sys.exit("the knob is not plugged in")


def wait_for(s, text, seconds=10):
    end, seen = time.time() + seconds, b""
    while time.time() < end:
        seen += s.read(s.in_waiting or 1)
        if text in seen:
            return True
    return False


running = subprocess.run(["systemctl", "--user", "-q", "is-active", "knob-stats"]).returncode == 0
if running:
    subprocess.run(["systemctl", "--user", "stop", "knob-stats"])
try:
    with serial.Serial(port, 115200, timeout=0.2) as s:
        s.reset_input_buffer()
        for path in files:
            data = path.read_bytes()
            s.write(f"PUT {target}/{path.name} {len(data)}\n".encode())
            if not wait_for(s, b"PUT: go"):
                sys.exit(f"{path.name}: the knob would not take it (is there a card?)")
            for i in range(0, len(data), 4096):
                s.write(data[i:i + 4096])
                if i + 4096 < len(data) and not wait_for(s, b".", 10):
                    sys.exit(f"{path.name}: the knob stopped answering")
            if not wait_for(s, b"PUT: ok", 10):
                sys.exit(f"{path.name}: not confirmed")
            print(f"{path.name}  {len(data) // 1024} KB", flush=True)
finally:
    if running:
        subprocess.run(["systemctl", "--user", "start", "knob-stats"])
