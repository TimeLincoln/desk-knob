"""Roll the dice on the knob. Stop the knob-stats service first."""
import glob, os, select, time, tty
fd = os.open(glob.glob("/dev/serial/by-id/*Desk_Knob*")[0], os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
tty.setraw(fd)
def ask(s, wait=0.4):
    os.write(fd, (s + "\n").encode()); out, end = b"", time.time() + wait
    while time.time() < end:
        if select.select([fd], [], [], 0.05)[0]: out += os.read(fd, 500)
    return out.decode().strip()
os.write(fd, b"S 1 2 3 4 5 6\nP :0\n"); time.sleep(0.3)
print(ask("X 1")); time.sleep(0.3); ask("X -")
for x, y in ((234, 86), (288, 180), (234, 274), (126, 274), (72, 180), (126, 86)):
    os.write(fd, f"H {x} {y}\n".encode())
time.sleep(0.1); print("rolling:", ask("?")); time.sleep(1.8)
os.write(fd, b"H 180 180\n"); time.sleep(0.2); print("one rolling:", ask("?")); time.sleep(1.8); print(ask("H", 4))
os.write(fd, b"P 0123456789:\n")
