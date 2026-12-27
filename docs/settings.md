# The knob's settings, over USB or Bluetooth

The knob holds the settings. A computer or phone reads them, shows them and asks for changes; it keeps no copy that counts. The lines are
the same on the USB serial port and the Bluetooth line (`ble-protocol.md`), and the knob answers on both.

| To the knob | Meaning |
|---|---|
| `CFG?` | send the report |
| `SET <name>\t<value>` | change one thing; the knob saves it and answers with the report |
| `WIFI <network>\t<password>` | join a network (empty password: an open one); `WIFI` alone forgets it |

The report, which the knob also sends when something is changed on it:

| Line | Meaning |
|---|---|
| `CFG <name>\t<value>\t<0/1>` | a setting; the last field is 1 once it has been chosen, 0 while it is the knob's default |
| `CFG found\t<name>\t1` | the place the weather is for now, also when the knob found it itself |
| `CFG wifi\t<on> <state>\t<network>` | state: 0 off, 1 no network chosen, 2 connecting, 3 connected, 4 can't connect. The password is never sent. |
| `CFG bt\t<on> <phone mode> <seconds left of pairing mode>\t<connected device>` | |
| `CFG bond\t<address> <connected>\t<name>` | one for each paired device |
| `CFG alarm\t<id> <HH:MM> <on> <days>\t<label>` | one for each alarm, by time; days is a sum: Monday 1, Tuesday 2, Wednesday 4 ... Sunday 64, or 0 to ring once |
| `CFG end` | the report is complete |

Settings: `time24`, `fahrenheit`, `usbtop` (USB port on top), `usage` (Claude usage on the clock), `volume` (the ring changes the volume), `notify` (show the computer's
notifications), `btfirst` (Bluetooth before USB; older), each `0` or `1`; `sleep`, the seconds of no use after which the knob sleeps on battery (30, 60, 120, 300, 600, 1800, or 0 for never); `dim`, the same for dimming the screen, counted from the last touch or turn; `links`, which link goes first (`usb bluetooth wifi`, in any order); and `place`, `<latitude> <longitude> <name>`, or empty to find it from
the Wi-Fi address.

`SET` also takes `wifi 0/1`, `bt 0/1`, `pairing 0/1`, `unbond <address>`, `btphone 0/1` (the knob restarts and its pairings go) and
`scan 1`, which is answered a few seconds later with `NET <bars 1-3> <locked 0/1>\t<network>` lines and `NET end`.

`SET easy\t1` is for a phone with Wi-Fi Easy Connect: the knob leaves its network and answers `NET easy\t<DPP code>`. The phone sends the
network it chooses straight to the knob, encrypted, and the knob joins it. It ends with `NET easy\tgot` or `NET easy\tfailed` (also after
two minutes, or `SET easy\t0`), and then the knob goes back to the network it had.

## Sleep

Before it sleeps the knob sends `SLEEP` to a computer connected over Wi-Fi, which closes the connection. Once the knob is back it sends the notifications (`N` lines, at most 20) that show on it then and that the knob does not have,
for when it is back: every 15 minutes, for some seconds, or when it is used.

## Alarms

The knob keeps up to 12 alarms and rings them by its own clock, with or without a computer. `SET alarm\t<id> <HH:MM> <on> <days> <label>`
changes one, or adds one if the id is 0 (the label is at most 42 bytes); `SET alarmdel\t<id>` deletes one. When one rings a connected
computer gets `ALARM <label>` and `RING`, and `STOP` at the end. An alarm that rings once is then switched off.

## Time and weather

The knob's own time, from the internet, goes first while its Wi-Fi is connected. Otherwise it shows the computer's (`C` lines), and with
neither it keeps counting from the last time it knew (`Z <seconds since 1970> <seconds east of UTC>`, which the computer sends with `C`).

The weather goes the same way: the knob asks open-meteo.com itself every 15 minutes, and shows the computer's (`W` and `F` lines) while its
Wi-Fi is off or its last answer is over 45 minutes old.
