#!/usr/bin/env python3
"""Flash a Desk Knob firmware file (from the releases page) onto a knob. Works on Linux, macOS and Windows.

    flash.sh [desk-knob-X.Y.Z.bin]        Linux and macOS
    flash.ps1 [desk-knob-X.Y.Z.bin]       Windows (PowerShell)

With no file it uses a desk-knob-*.bin next to this script, or downloads the latest release. It offers to save the original
firmware first (a 16 MB file, about two minutes): that is the only way back to what the knob came with. Flashing resets what is
saved in the knob (Wi-Fi, settings, scores), not the SD card. Quit the PC program first, or let this stop it (Linux).
"""
import glob
import hashlib
import json
import os
import shutil
import subprocess
import sys
import time
import urllib.request
from datetime import date

import serial
from serial.tools import list_ports

REPO = "TimeLincoln/desk-knob"
HERE = os.path.dirname(os.path.abspath(__file__))


def fetch(url):
    with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "desk-knob-flash"}), timeout=60) as r:
        return r.read()


def firmware_file(argument):
    if argument:
        return argument
    found = sorted(glob.glob(os.path.join(HERE, "desk-knob-*.bin")))
    if found:
        return found[-1]
    print("No firmware file given: getting the latest release from GitHub ...")
    release = json.loads(fetch(f"https://api.github.com/repos/{REPO}/releases/latest"))
    assets = {a["name"]: a["browser_download_url"] for a in release["assets"]}
    name = next((n for n in assets if n.startswith("desk-knob-") and n.endswith(".bin")), None)
    if not name:
        sys.exit("The latest release has no firmware file.")
    data = fetch(assets[name])
    if "SHA256SUMS" in assets:  # check it came through whole
        expected = {line.split()[1].lstrip("*"): line.split()[0] for line in fetch(assets["SHA256SUMS"]).decode().splitlines() if line.strip()}
        if expected.get(name) != hashlib.sha256(data).hexdigest():
            sys.exit(f"{name} does not match its checksum. Try again.")
    path = os.path.join(HERE, name)
    with open(path, "wb") as f:
        f.write(data)
    return path


def knob_ports():
    """(flashing port, running-firmware port) for a connected knob; either may be None."""
    boot = running = None
    for p in list_ports.comports():
        if p.vid != 0x303A:  # Espressif
            continue
        # Windows does not give the name, but the chip's built-in USB has colons in its serial number and a program's own does not.
        if (p.product or "") == "Desk Knob" or (p.serial_number and ":" not in p.serial_number and "JTAG" not in (p.description or "")):
            running = p.device
        else:
            boot = p.device
    return boot, running


def find_flashing_port():
    boot, running = knob_ports()
    if boot:
        return boot
    if running:  # our firmware: opening its port at 1200 baud restarts it into flashing mode
        try:
            serial.Serial(running, 1200).close()
        except (serial.SerialException, OSError) as e:
            sys.exit(f"Cannot open {running}: {e}\nQuit the Desk Knob program first (tray icon, Quit), then run this again.")
        for _ in range(30):
            time.sleep(0.5)
            boot, _ = knob_ports()
            if boot:
                return boot
    sys.exit("Knob not found. Plug it in. If it still isn't found, turn the USB-C plug over: the board has two chips, one on each side.")


def esptool(*args):
    return subprocess.run([sys.executable, "-m", "esptool", "--chip", "esp32s3", *args]).returncode


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    dry = "--dry-run" in sys.argv
    skip_backup = "--no-backup" in sys.argv
    path = firmware_file(args[0] if args else None)
    if not os.path.exists(path):
        sys.exit(f"No such file: {path}")
    print(f"Firmware: {path}")
    stopped = False
    if shutil.which("systemctl") and subprocess.run(["systemctl", "--user", "-q", "is-active", "knob-stats"]).returncode == 0:
        subprocess.run(["systemctl", "--user", "stop", "knob-stats"])
        stopped = True
    try:
        port = find_flashing_port()
        print(f"Knob found on {port}")
        if dry:
            return esptool("--port", port, "chip-id")
        if not skip_backup:
            answer = input("Save the original firmware first? It is the only way back. [Y/n] ").strip().lower()
            if answer in ("", "y", "yes"):
                backup = os.path.join(os.getcwd(), f"original-firmware-{date.today()}.bin")
                print(f"Saving it to {backup} (about two minutes) ...")
                if esptool("--port", port, "read-flash", "0", "0x1000000", backup):
                    sys.exit("Could not save the original firmware, so nothing was changed.")
        if input("Flash now? This resets what is saved in the knob. [y/N] ").strip().lower() not in ("y", "yes"):
            sys.exit("Nothing was changed.")
        if esptool("--port", port, "write-flash", "0x0", path):
            sys.exit("Flashing failed. The knob may need its USB plug turned over, or a different cable.")
        for _ in range(40):
            time.sleep(0.5)
            if knob_ports()[1]:
                print("Done: the knob is running the new firmware.")
                return
        print("Flashed. If the knob does not start by itself, unplug it and plug it in again.")
    finally:
        if stopped:
            subprocess.run(["systemctl", "--user", "start", "knob-stats"])


if __name__ == "__main__":
    main()
