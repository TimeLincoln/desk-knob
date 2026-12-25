# The knob over Wi-Fi

How a knob without a cable reaches a PC on its network. The PC's side is `host/knob_lan.py` (Linux, Python 3.13 or newer), the knob's is
`src/lan.h`.

1. **Pairing, over USB only.** Each PC makes an id and a random 256-bit key (`~/.config/desk-knob-link.json`, readable by its user only).
   When a knob is plugged in, the PC sends `LK <id> <port> <key><tab><name>`. The knob keeps up to six PCs, and ignores this line when it
   comes any other way.
2. **Finding.** The knob broadcasts `DESKKNOB?` to UDP port 47812. PCs answer `DESKKNOB <id> <port><tab><name>`. This part is not secret:
   anyone on the network can see which PCs run the app, and their names.
3. **Connecting.** The knob opens a TLS 1.2 connection to TCP port 47812 with the key as a pre-shared key (ECDHE-PSK). Neither side gets
   through without it, and traffic recorded earlier stays unreadable even if the key leaks later.
4. **Then** the same lines go both ways as over USB. A key that the knob would press as a USB keyboard is sent as `KEY <usage in hex>`
   and the PC does it: volume, mute, play, next, previous. The keys themselves (`KK`, `LK`) never go this way.

The cable goes first: the wireless connection closes when the knob is plugged in. A PC that was picked on the knob is the only one used,
also when it is away; "Automatic" takes the highest in the list that answers, and looks every 15 seconds whether
a higher one is back.

To make a PC's key useless, for example after losing a knob: delete `~/.config/desk-knob-link.json`, run
`systemctl --user restart knob-stats`, and plug in the knobs you still have.

Tests: `python3 tools/test_lan.py` (PC side only), `tools/test_lan_knob.py` (a real knob choosing between pretend PCs).
