"""Ask the knob how long each game's pictures take. Stop the knob-stats service first."""
import glob, os, select, time, tty
fd = os.open(glob.glob("/dev/serial/by-id/*Desk_Knob*")[0], os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
tty.setraw(fd)
for game in "12":
    os.write(fd, f"G {game}\n".encode())
    time.sleep(1.5)
    for _ in range(4):
        os.write(fd, b"?\n")
        select.select([fd], [], [], 1)
        time.sleep(0.05)
        print("Orbit" if game == "1" else "2048 ", os.read(fd, 200).decode().strip())
        time.sleep(0.3)
os.write(fd, b"G 0\n")
