#!/bin/bash
# Build the firmware of the second chip (the Bluetooth speaker's, in speaker/) and put it there through the knob: USB in the usual way
# up, a card in the knob. The very first time, or if it no longer answers, it goes over USB itself:
#   tools/flash_speaker.sh usb     with the USB-C plug turned over (replaces the chip's factory program: keep a copy, see README)
set -eo pipefail
cd "$(dirname "$0")/.."
[ -x .venv/bin/pio ] || .venv/bin/pip install -q 'platformio>=6,<7' pyserial
.venv/bin/pio run -d speaker 2>&1 | grep -E 'error|SUCCESS|FAILED'
B=speaker/.pio/build/speaker
if [ "$1" = usb ]; then
  P=$(ls /dev/serial/by-id/*1a86* 2>/dev/null | head -1 || true)
  [ -n "$P" ] || { echo "The second chip is not there. Turn the USB-C plug over."; exit 1; }
  [ -w "$P" ] || { echo "No access to it. Run: sudo setfacl -m u:\$USER:rw $(realpath "$P")"; exit 1; }
  exec .venv/bin/esptool --port "$P" --baud 460800 --chip esp32 write-flash 0x1000 $B/bootloader.bin 0x8000 $B/partitions.bin \
    0xe000 ~/.platformio/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin 0x10000 $B/firmware.bin
fi
if systemctl --user -q is-active knob-stats; then
  systemctl --user stop knob-stats
  trap 'systemctl --user start knob-stats' EXIT
fi
T=$(mktemp -d); cp $B/firmware.bin "$T/speaker.bin"
.venv/bin/python tools/sd_put.py "$T" ""; rm -r "$T"
.venv/bin/python - <<'PY'
import glob, sys, time, serial
s = serial.Serial(glob.glob("/dev/serial/by-id/*Desk_Knob*")[0], 115200, timeout=0.2)
s.write(b"LAN S/speaker.bin\n")
end = time.time() + 90
while time.time() < end:
    line = s.readline().decode("utf8", "replace").strip()
    if line.startswith("SPEAKER update"):
        print(line[8:], flush=True)
        if "%" not in line:
            sys.exit(0 if line.endswith("ok") else 1)
sys.exit("no answer")
PY
