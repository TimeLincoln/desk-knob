# Desk Knob

Turns a [Waveshare ESP32-S3-Knob-Touch-LCD-1.8](https://www.waveshare.com/esp32-s3-knob-touch-lcd-1.8.htm) into a USB
volume knob, desk display and small controller for a Linux PC.

![Pages: clock, now playing, forecast, timer, app list, quick settings, dice and Orbit](docs/pages.png)

## Pages

| Page | Turn | Tap |
| --- | --- | --- |
| Clock, weather and volume | volume | show the volume, then mute |
| PC stats: processor, memory, graphics | volume | mute |
| Weather forecast, 3 days | volume | mute |
| Now playing | scrub | previous, play/pause, next |
| Timer | set the minutes | start, pause, cancel |
| Notifications | volume | clear |
| Scroll wheel | scroll | change the speed |
| Controller: your own buttons for media keys, apps and commands | choose | press |
| Dice: d4, d6, d8, d10, d12, d20 | volume | roll that one; the middle rolls it again |
| Games: Orbit and 2048 | depends on the game | open; hold the screen to leave |
| Claude usage | volume | mute |

Drag sideways to change page, up for the app list, down for brightness, vibration and quiet mode. On the Controller page,
start the drag from the very top or bottom edge.

## Set up a PC

You need Linux with systemd and PipeWire. It was made on Manjaro with GNOME; other systems are not tested.

```sh
git clone https://github.com/TimeLincoln/desk-knob
cd desk-knob
./install.sh
```

Then open **Desk Knob** from your apps to set your city, alarms, page order, buttons and which way up the screen is.
Run `./install.sh` again after a `git pull` to update, or `./install.sh --uninstall` to remove it.

Volume, mute, media keys and the scroll wheel are plain USB, so they work on a computer without the program too.
Settings from the app are saved on each PC. Brightness, scroll speed and best scores are saved in the knob.

- **PC stats** read Intel and AMD processors, and AMD graphics. Other graphics cards show 0.
- **Claude usage** needs claude-manager, whose saved usage file it reads. Hide the page if you don't use it.
- **Weather** comes from [open-meteo.com](https://open-meteo.com), which is sent the city you pick. Nothing is sent until
  you pick one.

## Flash a new knob

A knob that already runs this firmware only needs the step above.

1. **Save the original firmware first.** It is the only way back. After step 2 has made `.venv`, or with your own
   [esptool](https://github.com/espressif/esptool): `esptool --chip esp32s3 read-flash 0 0x1000000 factory.bin`
2. Run `./install.sh`, then flash one of these:
   - `tools/flash.sh desk-knob-<version>.bin`, with the file from the releases page. This resets what is saved in the knob.
   - `tools/flash.sh` to build it from source. The first build downloads the compiler.

If the knob isn't found, turn the USB-C plug over. The board has two chips and the plug's direction picks one.

## Files

- `src/`: the firmware. `ui.h` has all the drawing and `games.h` the games.
- `host/`: the PC program, its settings app, and the USB permission rule. The messages between PC and knob are listed at
  the top of `knob_stats.py`.
- `tools/`: flashing, tests, and `preview.cpp`, which draws every screen on the PC. Stop the PC program before using the
  tests that talk to the knob: `systemctl --user stop knob-stats`.

## Credits and licences

The code is under the [MIT licence](LICENSE).

- The look, and the ideas for Orbit and 2048, follow [figOS](https://github.com/lcoutodemos/figOS). No figOS code is used.
- 2048 is by Gabriele Cirulli.
- The font is Google Sans Flex, under the [SIL Open Font License](fonts/OFL.txt). See also
  [fonts/TRADEMARKS.md](fonts/TRADEMARKS.md). A few letters it lacks come from DejaVu Sans.
- The firmware is built with [Arduino core for ESP32](https://github.com/espressif/arduino-esp32) (LGPL 2.1) and
  [Arduino_GFX](https://github.com/moononournation/Arduino_GFX) (BSD).

Not affiliated with Waveshare, Google, Anthropic or figOS.
