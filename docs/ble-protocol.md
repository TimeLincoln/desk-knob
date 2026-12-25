# Desk Knob Bluetooth protocol (companion app)

The knob is a Bluetooth Low Energy peripheral called `Desk Knob`. It is a HID keyboard, mouse and volume control (service 0x1812), and it also
has a serial-like service for the companion app:

- Service `6E400001-B5A3-F393-E0A9-E50E24DCCA9E` (Nordic UART layout)
- One characteristic `6E400002-B5A3-F393-E0A9-E50E24DCCA9E`: the app writes to it (write, write without response) and the knob sends
  notifications on it. Both directions carry the same text lines as the knob's USB serial port.

Lines end with `\n`. A line is at most 200 bytes. Write in chunks of (MTU - 3) bytes; ask for an MTU of 247 and a high priority connection.

## Pairing

The knob only accepts new devices while its pairing mode is on (visible for two minutes). The app finds it by scanning for the name `Desk Knob`
(or service 0x1812), then `createBond()`. The pairing is numeric comparison: both sides show the same six digits. After bonding, the app connects
with GATT and opens the service above. The knob only talks to bonded devices.

## App to knob

| Line | Meaning |
|---|---|
| `HELLO <phone name>` | the app is connected; send this first, the knob shows the name. Must be sent again after every connection. |
| `PHOTO <n>` | then exactly `n` raw bytes: a JPEG of the photo just taken (by any camera app), 360x360 pixels, centre-cropped, quality about 70. No newline after the bytes. At most 60000 bytes. |
| `NI <color> <data>` | icon of the notification whose `N` line follows immediately: `color` is 4 lowercase hex digits, the app colour as RGB565; `data` is base64 (no wrapping) of exactly 1024 bytes, a 32x32 alpha mask (row-major, icon about 28x28 centred). Sent only when the app has a usable shaped icon; otherwise no `NI` line and the knob shows a placeholder. The knob reads lines up to 1500 bytes. |
| `N <app>\t<title>\t<body>` | a new phone notification (app at most 40 characters, title at most 100, body at most 500; tabs and newlines replaced by spaces; the whole line stays within 600 bytes; the knob ignores `<app>` for display and shows the `NI` icon) |
| `M <title>\t<artist>` | now playing (`M \t` when nothing is playing) |
| `J <positionSec> <lengthSec> <playing 0/1> <canSeek 0/1> 0` | playback position, sent after `M`, on every state change and about every 5 s while playing; position `-1` and length `0` when unknown or when nothing is playing |

## Knob to app

| Line | Meaning |
|---|---|
| `CAMOPEN` | the shutter was pressed: make sure the phone's camera app is open. The app answers `CAMREADY` (already in the foreground, nothing launched) or `CAMLAUNCHED` (it launched the camera). The knob waits about 600 ms for the reply |
| `MEDIA play\|next\|previous` | transport control of the active media session (`play` toggles play/pause) |
| `SEEK <seconds>` | seek the active media session |

The shutter is not a protocol line: the knob sends a Bluetooth HID volume-up key to the phone's own camera app and runs its own timer.
Nothing else is sent for the camera.

The settings, Wi-Fi and Bluetooth lines (`CFG`, `SET`, `WIFI`, `NET`) are in [settings.md](settings.md); an app that does not use them ignores
the `CFG` and `NET` lines it gets.

The `N`, `M` and `J` lines are the same as on the knob's USB serial port (see `host/knob_stats.py`).

## Notes from the app

- A `PHOTO` header and its bytes are queued as one message, so no other line is interleaved inside the image data. Other lines wait until the image is written.
- The app runs in a foreground service and keeps the link with the app closed.
- Photos: any new item in the phone's image library (not still being written, not older than 20 s, screenshots skipped) is sent once. If several appear at once, only the newest is sent.
- `CAMOPEN`: if "Usage access" is granted and the default camera app is in the foreground (last 10 s of usage events), reply `CAMREADY`; otherwise reply `CAMLAUNCHED` and start the default still-image camera from the foreground service (needs "Display over other apps"; without it an "Open camera" notification is posted instead).
- `NI` is sent immediately before each `N` (see above); the 200-byte limit applies to `N` lines only.
- `N` is sent for new, non-ongoing notifications that are not group summaries, except the app's own, skipping identical ones within 3 s.
