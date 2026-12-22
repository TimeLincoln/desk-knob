"""Turn the screen each way. Stop the knob-stats service first."""
import glob, os, select, time, tty
fd = os.open(glob.glob("/dev/serial/by-id/*Desk_Knob*")[0], os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
tty.setraw(fd)
for side in "010":
    os.write(fd, f"R {side}\n?\n".encode()); select.select([fd], [], [], 1); time.sleep(0.2)
    print(side, os.read(fd, 300).decode().strip().split(", ")[1])
