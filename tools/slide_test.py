"""Slide through all pages and report timing. Stop the knob-stats service first."""
import glob, os, select, time, tty
fd = os.open(glob.glob("/dev/serial/by-id/*Desk_Knob*")[0], os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
tty.setraw(fd)
def ask():
    os.write(fd, b"?\n"); select.select([fd], [], [], 1); time.sleep(0.05)
    return os.read(fd, 300).decode().strip()
os.write(fd, b"S 1 2 3 4 5 6\nC 9:00\tPM\tMON, DEC\t21\tX\nD One\tTwo\tThree\n"); time.sleep(0.5)
print(ask())
for way in ["1"] * 9 + ["-"] * 2:
    os.write(fd, f"X {way}\n".encode()); time.sleep(0.15); mid = ask(); time.sleep(0.6)
    print(way, "during:", mid.split("sliding ")[1], "| after:", ask().split(", ")[-1])
for way in "uddu" "uu":  # launcher and back, quick settings and back, launcher (a second pull up does nothing)
    os.write(fd, f"X {way}\n".encode()); time.sleep(0.8); print(way, ask().split(", ")[-1])
os.write(fd, b"X d\n")
time.sleep(0.8)
os.write(fd, b"P 01-23-4\n"); time.sleep(0.3)  # 1 and 3 only in the launcher
print("swipe order 0 2 4:", end=" ")
for _ in range(4):
    print(ask().split("page ")[-1].split()[0], end=" "); os.write(fd, b"X 1\n"); time.sleep(0.7)
os.write(fd, b"P 0-1-2-\n"); time.sleep(0.3); print("| all launcher-only is refused, still on", ask().split("page ")[-1].split()[0])
os.write(fd, b"P 012345678\n")
