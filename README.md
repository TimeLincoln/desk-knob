# Desk Knob

Turns a [Waveshare ESP32-S3-Knob-Touch-LCD-1.8](https://www.waveshare.com/esp32-s3-knob-touch-lcd-1.8.htm) into a USB
volume knob, desk display, voice recorder and small media and info display for a PC. It also works without the cable, over Wi-Fi or
Bluetooth, plays on a Bluetooth speaker, and lets you talk to Claude.

![Desk Knob: the clock, calendar, forecast, PC stats, music, touchpad, keyboard, timer, alarms, notifications, Claude, voice memo, camera, dice, page menu, Bluetooth speaker and settings screens](docs/pages.png)

## Using it

The ring is the volume. Swipe up for the page menu, and down for your notifications: turn or drag to go through them, tap one to read it,
swipe it to the left to delete it. The buttons under them are brightness, vibration, quiet mode and sleep. Sleep turns the knob off until you
touch the screen, or an alarm or the timer rings; with a cable in, only the screen goes off. Taps and the ring on each page:

| Page | Ring | Tap |
| --- | --- | --- |
| **Home**: clock, weather, and your Claude usage as bars round the edge | volume (minutes in the timer, months in the calendar) | the date opens the calendar (turn the ring or drag up and down for other months, swipe sideways to go back), the time opens the timer (swipe left there for the alarms, which the knob rings by itself), the weather the forecast: now, and under it the hours ahead or, one swipe further, the next 3 days, and after those the moon today and the dates of its next phases; swipe the upper half sideways to go back |
| **PC stats**: processor, memory, graphics, network | volume | |
| **Now playing**: title, artist, cover, position | scrub (in the scrub view) | previous, play/pause, next; the title opens the scrub view |
| **Scroll**: a touchpad and scroll wheel | scroll | tap to click; tap the keyboard button to type on the PC with the knob's wedge keyboard (swipe sideways to leave) |
| **Dice**: d4, d6, d8, d10, d12, d20 | volume | roll that one; the middle rolls it again |
| **Voice memo**: hold the button to record, let go to save | volume | the "memos" text at the bottom opens the list; tap a memo to play it, drag it left to show a red delete button and tap that to delete it |
| **Camera**, while a phone is connected over Bluetooth: its shutter, with a timer | volume | the big button takes the photo; with the Android app the picture then shows on the knob |
| **Claude**, once it is set up: hold the button and ask | scroll the answer | the bottom of the page opens your sessions and usage limits |
| **Settings** in four sections, named along the left edge. Connections: Wi-Fi, Bluetooth, speaker, computer, preferred link. Clock & weather: clock, units, location, Claude usage. Display: orientation, auto-dim, screen timeout. System: volume control, battery, USB storage | scroll the list (or drag it) | change the one in the middle |

Turning the ring brings up a volume screen with a PC icon; tap it to mute. While a memo plays (or in the memo list) the ring is
the headphone volume instead, with a headphones icon. Brightness, vibration and the rest are in the swipe-down screen.
A flick sends a list gliding on; a touch stops it. A swipe sideways goes back a step everywhere; the keyboard has a button for it too, and the lists under Settings start with Back.

Tiny symbols above the clock's date show a cable (bolt), a USB link and a Bluetooth link, or a
crossed out Wi-Fi sign when there is neither of those nor Wi-Fi. The battery's level can only be read with the cable
out: while plugged in, Settings shows the last level seen, and the board does not say when charging is done.

The screen dims once the knob has not been touched or turned for a minute, or as long as Auto-dim in Settings says, whatever the PC sends in
the meantime. A notification, a question from Claude or an alarm lights it while it shows. A notification that comes up over the screen goes
away when you swipe it to either side or tap it; it stays in the list.

On battery the knob goes to sleep after the screen timeout in Settings (5 minutes unless you change it) without a touch or a turn: the screen and all its links are off,
except that every 15 minutes it turns its radios on for some seconds, with the screen off, to set its clock and fetch the weather, the Claude
usage and the new notifications that still show on a Linux PC on the same network (it vibrates once if there are any). A touch on the screen wakes it, the ring does not; so do an alarm, the timer and plugging it in.

Battery in Settings opens its status, charge level, voltage, time on battery, use an hour and time left (the last two after ten minutes on
battery).

The Claude bars fade to grey when their numbers are over ten minutes old (the PC is off, say, or Claude hasn't been used). The knob keeps
the last ones it was given, also through a restart; the countdown stops too until there are new ones.
The last weather stays until there is newer. The clock runs on by itself without any connection, though not through a loss of
power: then it shows dashes until Wi-Fi or a PC tells the time.

The knob shows the time and weather by itself once it has Wi-Fi (Settings, then Wi-Fi: the keyboard picks a network and types its
password; or the settings app). While it is connected its own time and weather go before the PC's.
Location in Settings is found from the Wi-Fi address, or searched for by city or ZIP code; it needs Wi-Fi. The PC program adds the stats, media, volume and Claude usage.

### Voice memos and the SD card

Memos are recorded with the knob's own microphone to a 16 kHz mono WAV in `/memos` on the SD card, named by the date and time. The card
also holds the weather pictures. Use a FAT32 card and copy them once:

```sh
python3 tools/make_weather.py        # only if you want to rebuild art/sd/weather
.venv/bin/python tools/sd_put.py art/sd/weather /weather
```

Or, without the program: turn on **Settings > USB storage** and copy the files from `art/sd/weather` to a folder `weather` on the card.

**USB storage** lends the card to the computer the knob is plugged into, where it shows up as a drive. Meanwhile the knob can't record or play
memos. Eject the drive on the computer to give the card back, or unplug the knob; it is off again after a restart. USB is slow here,
about half a megabyte a second, so use a card reader for large files.

Without the pictures the weather shows none. The knob has a headphone output (a PCM5100A DAC), which is how memos are played back; it
has no way to tell when headphones are plugged in, so the ring changes headphone volume only while a memo is playing. Listing,
playing, saving and deleting memos is in the PC settings app too (**Voice memos**): it fetches one from the card when you play it.

### Bluetooth speaker

The knob can play on a Bluetooth speaker: alarms and the timer, memos, and the assistant's answers read aloud. In **Settings > Speaker**
choose **Find a speaker** with yours in pairing mode, and tap it once it is listed. A tap on it later plays a test chime, **Volume** is set
with the ring, and a swipe to the left forgets it. The knob connects only while there is something to play and for a minute after; if the
speaker is off, memos go to the headphone output and alarms still vibrate.

The board's second chip, an ESP32-U4WDH, does this, as the main one has no classic Bluetooth. It needs its own firmware (`speaker/`), which
replaces the factory's (that one makes the knob a Bluetooth speaker for a phone). **Set up a knob** in the PC program puts it there. By
hand, turn the USB-C plug over the first time:

```sh
.venv/bin/esptool --port /dev/ttyUSB0 --baud 460800 read-flash 0 0x400000 backup/factory-esp32-u4wdh-4MB.bin   # the only way back
tools/flash_speaker.sh usb
```

(Without the source: `write-flash 0x0 second-chip-speaker-<version>.bin` with the file from the releases page, instead of the second line.)

From then on the main chip flashes the second one, so the plug stays the usual way round: with an SD card in the knob, run

```sh
tools/flash_speaker.sh
```

It builds the firmware, puts it on the card over USB, and the main chip writes it to the other one over the serial line between them, checks it
and restarts it. If an update goes wrong, the first way always works.

### Claude

Hold the button on the Claude page and ask something: a Claude on your PC answers, and looks after your other Claude Code sessions. Requests
for permission from any session come up over whatever the knob shows. With a Bluetooth speaker its answers are read aloud too, by a voice
that runs on your PC. It works over USB, and over Tailscale when the knob is on Wi-Fi
somewhere else. It needs some setting up: see [docs/claude.md](docs/claude.md).

Tap the bottom of the page for your sessions, the ones that wait for you first. Tap one to read what was said in it; hold the button there to
speak to it. A tap on its name shows how full its context is, its cost and its model (these come from claude-manager), and stops it if it runs
in the background. Swipe sideways to go back. The first row, **Usage**, shows both limits, and where they are heading at the present rate.

### The menu's order

In the menu, hold a shortcut until it lifts, then drag it onto another: the two swap places. The knob remembers it.

### Without the cable

A knob that is on the same network as a Linux PC with Desk Knob gets its stats, music, notifications and Claude over Wi-Fi when it is
unplugged, and controls the volume and the music there. Plug it into each PC once: that gives it the PC's key, and only a knob with the
key can connect. With more than one PC, **Settings > Computer** on the knob lists them. **Automatic**
uses the first in the list that is there, and goes back to a higher one when it returns: hold a PC and drag it to its place.
Tap a PC to use only that one, or swipe it to the left to delete it. The scroll page and typing need USB or Bluetooth. A guest network that keeps devices apart, or a
firewall on the PC, stops it: allow port 47812, TCP and UDP. It can be turned off in the PC app (**Wireless**). [docs/wireless.md](docs/wireless.md) has the details.

## Set up a PC

### Linux

You need Linux with systemd and PipeWire. It was made on Manjaro with GNOME; other systems are not tested.

```sh
git clone https://github.com/TimeLincoln/desk-knob
cd desk-knob
./install.sh
```

Then open **Desk Knob** from your apps to set your city, alarms, voice memos and which way up the screen is.
To update, open the **Updates** page in the settings app and press **Check for updates**, then **Download and install** if a newer release is there. (Or run `./install.sh` again after a `git pull`.) `./install.sh --uninstall` removes it. The update replaces the PC program only: a new knob firmware comes from the releases page (see below), and flashing it resets what is saved in the knob.

### Windows

`windows/` has the same program for Windows 10 and 11, with a tray icon and a settings window. It has not been run on Windows yet, so
expect to fix things on first use. Desktop notifications are not supported on Windows. See [windows/README.md](windows/README.md).

Volume, mute, media keys and the scroll wheel are plain USB, so they work on a computer without the program too.
The settings are kept in the knob, so they are the same on every computer: the app shows them, with its Wi-Fi and Bluetooth, and asks the
knob to change them ([docs/settings.md](docs/settings.md)). So are the alarms, which it rings by itself.

- **PC stats** read Intel and AMD processors, and AMD graphics. Other graphics cards show 0.
- **Claude usage** needs claude-manager, whose saved usage file it reads. Turn it off in Settings if you don't use it: the clock then
  grows to fill the room.
- **Weather** comes from [open-meteo.com](https://open-meteo.com), which is sent the city you pick (or the location the knob finds
  from its Wi-Fi address). The knob's clock is set from the internet.

## Flash a new knob

A knob that already runs this firmware only needs the PC step above.

**The easy way:** install the PC program, plug the knob in and open **Desk Knob**. The first time it offers to set up a knob; later that is
under Display (on Windows: the tray icon, or Settings, Knob). It saves the original program, installs the firmware of the latest release,
connects the knob to Wi-Fi and sets the clock and the weather. If you want a Bluetooth speaker, it also does the second chip and says when
to turn the plug over. The saved programs are in `Documents/Desk Knob`.

By hand:

1. **Save the original firmware first.** It is the only way back. The flash script below offers to do it for you.
2. Flash the firmware, either way:
   - **From a release** (no source needed, Linux, macOS and Windows): from the [releases page](https://github.com/TimeLincoln/desk-knob/releases)
     download `desk-knob-<version>.bin`, `flash_release.py` and `flash-release.sh` (or `flash-release.ps1` on Windows) into one
     folder, then run `./flash-release.sh` (Windows: `powershell -ExecutionPolicy Bypass -File flash-release.ps1`). It needs
     Python 3.8 or newer, installs what it needs itself, and asks before it changes anything. This resets what is saved in the knob.
   - **From the source:** run `./install.sh`, then `tools/flash.sh` to build and flash it. The first build downloads the compiler.
3. Put a FAT32 SD card in the knob and copy the weather pictures to it (see Voice memos and the SD card above).

If the knob isn't found, turn the USB-C plug over. The board has two chips and the plug's direction picks one.

Once this firmware is on it, a program that flashes from the browser (esptool-js) can restart the knob into flashing mode too, without the
BOOT button inside. The browser then loses the port: connect again and pick "USB JTAG/serial debug unit".

## Files

- `speaker/`: the firmware of the second chip, for the Bluetooth speaker; `src/speaker.h` is the main chip's side of it.
- `src/`: the firmware. `ui.h` has all the drawing, `canvas.h` finds what changed, `display.h` sends it to the screen, `motion.h` has the
  springs, `net.h` the Wi-Fi, weather and time.
- `host/`: the Linux PC program, its settings app, and the USB permission rule. The messages between PC and knob are listed at
  the top of `knob_stats.py`.
- `windows/`: the Windows version of the PC program.
- `art/`: the apps' icon (`desk-knob-45-right-30-leanback.svg`), the Meteocons weather art (`meteocons/`) and the pictures made from it for the SD card (`sd/`).
- `tools/`: flashing, copying files to the card, making the fonts and weather pictures, tests, and `preview.cpp`, which draws every
  screen on the PC (`python3 tools/make_docs.py` makes the poster above from it). Stop the PC program before using the
  tests that talk to the knob: `systemctl --user stop knob-stats`.

## Credits and licences

The code is under the [MIT licence](LICENSE).

- Drawing only what changed, the springs and the finger smoothing follow ideas from
  [HaloWatch](https://github.com/PopaSpinka/HaloWatch), and the rolling digits from it and [figOS](https://github.com/lcoutodemos/figOS).
  No code of either is used.

- The look follows [figOS](https://github.com/lcoutodemos/figOS). No figOS code is used.
- The font is Google Sans Flex, under the [SIL Open Font License](fonts/OFL.txt). See also
  [fonts/TRADEMARKS.md](fonts/TRADEMARKS.md). A few letters it lacks come from DejaVu Sans.
- The icons (Wi-Fi, location, microphone, headphones and others) are from [Font Awesome Free](https://fontawesome.com): the icons
  under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/), the font under the OFL. See
  [fonts/FontAwesome-LICENSE.txt](fonts/FontAwesome-LICENSE.txt).
- The animated weather pictures are [Meteocons](https://github.com/basmilius/weather-icons) by Bas Milius, under the MIT licence
  ([art/meteocons/LICENSE](art/meteocons/LICENSE)).
- How buttons respond to a finger follows the default theme of [LVGL](https://github.com/lvgl/lvgl), MIT licence; no code of it is used.
- The Tailscale connection is [microlink](https://github.com/CamM2325/microlink) by Cameron Malone, MIT licence
  ([lib/microlink/LICENSE](lib/microlink/LICENSE)), with parts of
  [wireguard-lwip](https://github.com/smartalock/wireguard-lwip) by Daniel Hope, BSD 3-Clause.
- Wi-Fi Easy Connect comes from wpa_supplicant (BSD) in ESP-IDF (Apache 2.0): see [lib/wpa_dpp](lib/wpa_dpp/README.md).
- The Android app reads QR codes with [ZXing](https://github.com/zxing/zxing), Apache License 2.0.
- The firmware is built with [Arduino core for ESP32](https://github.com/espressif/arduino-esp32) (LGPL 2.1) and
  [Arduino_GFX](https://github.com/moononournation/Arduino_GFX) (BSD).

Not affiliated with Waveshare, Google, Anthropic or figOS.
