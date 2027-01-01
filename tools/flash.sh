#!/bin/bash
# Flash the knob.
#   tools/flash.sh             build from source, then flash
#   tools/flash.sh <file.bin>  flash a firmware file from the releases page
# Pauses the PC program, which holds the port open.
set -eo pipefail
[ -z "$1" ] || FILE=$(realpath -e "$1")
cd "$(dirname "$0")/.."
# Another ESP32-S3 board may be connected too: the knob running our firmware goes first, and from then on only that one counts, by its
# serial number, which has colons in it while the knob is being flashed.
SERIAL=$(ls /dev/serial/by-id/*Desk_Knob_* 2>/dev/null | head -1 | sed -E 's/.*Desk_Knob_([0-9A-F]{12}).*/\1/' || true)
port() {  # nothing while the knob is between two modes
  local p all=()
  for p in /dev/serial/by-id/*Espressif*; do
    [ -e "$p" ] || continue
    if [ -z "$SERIAL" ] || [[ ${p//:/} == *$SERIAL* ]]; then all+=("$p"); fi
  done
  if [ ${#all[@]} -gt 1 ]; then echo "More than one board is connected and none says it is the knob: unplug the others." >&2; return; fi
  echo "${all[0]}"
}
[ -x .venv/bin/python ] || python3 -m venv .venv
[ -x .venv/bin/esptool ] || .venv/bin/pip install -q 'esptool>=5,<6' pyserial
if [ -n "$FILE" ]; then
  # Written from the very start, over the knob's settings: only a whole image, which has its partition table in this place.
  [ "$(od -An -tx1 -j32768 -N2 "$FILE" | tr -d ' ')" = aa50 ] || { echo "$FILE is not a whole image (a build's firmware.bin is only a part of one). To flash a build, run tools/flash.sh without a file."; exit 1; }
  PARTS=(0x0 "$FILE")
else
  [ -x .venv/bin/pio ] || .venv/bin/pip install -q 'platformio>=6,<7'
  .venv/bin/pio run 2>&1 | grep -E 'error|warning: unused|SUCCESS|FAILED'
  B=.pio/build/knob
  PARTS=(0x0 $B/bootloader.bin 0x8000 $B/partitions.bin
         0xe000 ~/.platformio/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin 0x10000 $B/firmware.bin)
fi
if systemctl --user -q is-active knob-stats; then
  systemctl --user stop knob-stats
  trap 'systemctl --user start knob-stats' EXIT
fi
P=$(port)
[ -n "$P" ] || { echo "Knob not found. Try turning the USB-C plug over: the board has two chips, one on each side."; exit 1; }
[ -w "$P" ] || { echo "No access to $P. Run ./install.sh first."; exit 1; }
if [[ $P == *Desk_Knob* ]]; then
  # Opening our firmware's port at 1200 baud restarts it into flashing mode.
  .venv/bin/python -c "import serial,sys; serial.Serial(sys.argv[1], 1200).close()" "$P" 2>/dev/null || true
  for _ in {1..200}; do sleep 0.5; P=$(port); [[ $P == *JTAG* && -w $P ]] && break; done
  [[ $P == *JTAG* ]] || { echo "The knob did not go into flashing mode. Unplug it, plug it back in, and run this again."; exit 1; }
fi
.venv/bin/esptool --port "$P" --chip esp32s3 write-flash "${PARTS[@]}" 2>&1 | grep -E 'verified|rror|Hard reset'
for _ in {1..20}; do sleep 0.5; [[ $(port) == *Desk_Knob* ]] && { echo "knob is back"; exit 0; }; done
echo "knob did not come back"; exit 1
