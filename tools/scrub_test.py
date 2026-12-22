"""Scrub on the knob's now playing page. Stop the knob-stats service first."""
import glob, os, select, time, tty
fd = os.open(glob.glob("/dev/serial/by-id/*Desk_Knob*")[0], os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
tty.setraw(fd)
def send(s): os.write(fd, (s + "\n").encode())
def heard(t):
    out, end = b"", time.time() + t
    while time.time() < end:
        if select.select([fd], [], [], 0.05)[0]: out += os.read(fd, 300)
    return out.decode().split("\n")[:-1]
send("P 9012345678"); send("S 1 2 3 4 5 6"); send("M Song\tArtist"); send("J 100 200 0 1"); time.sleep(0.4)
send("X 1"); time.sleep(0.6); send("X -"); time.sleep(0.6); send("?"); print(heard(0.3)[-1].split(", ")[-1])
send("Y 1"); print("one click from 100:", heard(0.6))
time.sleep(2); send("J 100 200 0 1"); send("Y -3"); print("fast back from 100:", heard(0.6))
time.sleep(2); send("J 190 200 0 1"); send("Y 4"); print("past the end:", heard(0.6))
send("P 0123456789")
