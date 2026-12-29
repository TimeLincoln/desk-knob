"""Setting up a new knob: finds its two chips on USB, saves what they came with, and puts Desk Knob's firmware on them.
Shared by the setup windows on Linux (knob_setup_window.py) and Windows (knob_win_setup.py); nothing here draws.

The board has two chips and one USB-C socket. Which way up the plug is decides which of them the computer sees:
  main     ESP32-S3, on its own USB (303a:1001). Runs the screen and everything else
  speaker  ESP32-U4WDH, behind a USB serial chip (1a86:....). Only needed to play on a Bluetooth speaker
The firmware comes from the latest release on GitHub and is checked against the release's checksums before it is used. Flashing is
esptool's work: a copy of its own on Linux (as flash-release.sh has), part of the program on Windows.
"""
import collections
import contextlib
import datetime
import glob
import hashlib
import os
import re
import subprocess
import sys
import tempfile
import threading
import time

import knob_config
import knob_update

MAIN, SPEAKER = "main", "speaker"
# running: a program with its own USB runs on it (ours, or another); it has to be asked for its flashing mode first
Board = collections.namedtuple("Board", "chip port running ours denied")
CHIPS = {  # esptool's name, flash size, what esptool must say about it, options, the release's file
    MAIN: ("esp32s3", 0x1000000, r"ESP32-S3", (), r"desk-knob-[\d.]+\.bin"),
    SPEAKER: ("esp32", 0x400000, r"ESP32-U4WDH", ("--baud", "460800"), r"second-chip-speaker-[\d.]+\.bin"),
}


class SetupError(Exception):
    """Something went wrong; its text is for the user."""


# ---- what is plugged in

def _ports():
    """[(port, vendor, product id, product name, serial number)] of the USB serial ports."""
    if os.name == "nt":
        from serial.tools import list_ports
        return [(p.device, p.vid, p.pid, p.product or "", p.serial_number or "") for p in list_ports.comports() if p.vid]
    found = []
    for tty in glob.glob("/sys/class/tty/ttyACM*") + glob.glob("/sys/class/tty/ttyUSB*"):
        folder = os.path.realpath(os.path.join(tty, "device"))
        while folder != "/" and not os.path.exists(os.path.join(folder, "idVendor")):
            folder = os.path.dirname(folder)

        def read(name):
            try:
                with open(os.path.join(folder, name)) as f:
                    return f.read().strip()
            except OSError:
                return ""
        if folder != "/" and read("idVendor"):
            found.append(("/dev/" + os.path.basename(tty), int(read("idVendor"), 16), int(read("idProduct") or "0", 16), read("product"), read("serial")))
    return found


def boards():
    """The chips of a knob that are on USB now."""
    found, answering = [], knob_config.device()
    answering = answering.get("connected") and answering.get("settings") and not answering.get("wireless")
    for port, vendor, _, product, serial in sorted(_ports()):
        denied = os.name != "nt" and not os.access(port, os.R_OK | os.W_OK)
        if vendor == 0x303A:
            # The chip's built-in USB writes its serial number with colons, a program's own USB without. Windows does not give the name.
            running = ":" not in serial and "JTAG" not in product
            found.append(Board(MAIN, port, running, running and (product == "Desk Knob" or bool(answering)), denied))
        elif vendor == 0x1A86:
            found.append(Board(SPEAKER, port, False, False, denied))
    return found


def program_command(text):
    """Tell the running program something; False if it does not run."""
    import socket
    try:
        if knob_config.SOCKET:
            with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as s:
                s.sendto(text.encode(), knob_config.SOCKET)
        else:
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
                s.sendto(text.encode(), ("127.0.0.1", knob_config.CONTROL_PORT))
        return True
    except OSError:
        return False


@contextlib.contextmanager
def port_free():
    """Meanwhile the program keeps off the knob's port. It is told again and again, so that it carries on by itself if this one stops."""
    done = threading.Event()

    def keep():
        while True:
            program_command("pause 6")
            if done.wait(2):
                return program_command("pause 0")
    thread = threading.Thread(target=keep, daemon=True)
    thread.start()
    time.sleep(1.5)
    try:
        yield
    finally:
        done.set()
        thread.join(3)


# ---- the firmware

def firmware(chip, progress=None):
    """The latest release's firmware for a chip, downloaded and checked: (path, version)."""
    try:
        info = knob_update.latest()
        name = next((n for n in info["files"] if re.fullmatch(CHIPS[chip][4], n)), None)
        if not name or "SHA256SUMS" not in info["files"]:
            raise SetupError("The latest release has no firmware for this chip.")
        folder = os.path.join(knob_config.CACHE, "firmware")
        os.makedirs(folder, exist_ok=True)
        sums = os.path.join(folder, "SHA256SUMS")
        knob_update._download(info["files"]["SHA256SUMS"], sums, None)
        with open(sums) as f:
            wanted = {line.split()[1].lstrip("*"): line.split()[0].lower() for line in f if len(line.split()) == 2}.get(name)
        path = os.path.join(folder, name)
        if not wanted:
            raise SetupError("The release does not say what its firmware should look like, so it was not used.")
        if not os.path.exists(path) or _sha(path) != wanted:
            knob_update._download(info["files"][name], path + ".part", progress)
            if _sha(path + ".part") != wanted:
                os.unlink(path + ".part")
                raise SetupError("The firmware did not arrive whole. Try again.")
            os.replace(path + ".part", path)
        return path, info["version"]
    except (OSError, ValueError) as e:
        raise SetupError(f"The firmware could not be downloaded. Check the internet connection and try again. ({e})") from e


def _sha(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest() if hasattr(hashlib, "file_digest") else hashlib.sha256(f.read()).hexdigest()


# ---- esptool

def _esptool():
    """The command that runs esptool."""
    if getattr(sys, "frozen", False):
        return [sys.executable, "--esptool"]  # see run_esptool()
    if os.name == "nt":
        return [sys.executable, "-m", "esptool"]
    folder = os.path.join(os.environ.get("XDG_CACHE_HOME") or os.path.expanduser("~/.cache"), "desk-knob-flash")
    python = os.path.join(folder, "bin", "python")
    try:
        if not os.path.exists(python):
            subprocess.run(["/usr/bin/python3", "-m", "venv", folder], check=True, capture_output=True, text=True, timeout=120)
        if subprocess.run([python, "-c", "import esptool, serial"], capture_output=True, timeout=60).returncode:
            subprocess.run([python, "-m", "pip", "install", "-q", "esptool>=5,<6", "pyserial"], check=True, capture_output=True, text=True, timeout=600)
    except (OSError, subprocess.SubprocessError) as e:
        why = (getattr(e, "stderr", None) or str(e)).strip().splitlines()
        raise SetupError(f"The flashing tool could not be installed: {why[-1] if why else e}") from e
    return [python, "-m", "esptool"]


def run_esptool(args):
    """In the packaged Windows program, which has no console: "--esptool <file> <arguments>" writes what esptool says to the file."""
    sys.stdout = sys.stderr = open(args[0], "w", encoding="utf-8", buffering=1)
    import esptool
    try:
        esptool.main(args[1:])
    except SystemExit:
        raise
    except BaseException as e:
        print(f"A fatal error occurred: {e}")
        sys.exit(2)


def esptool(board, *args, progress=None, stay=False):
    """Run it on a chip and give back what it said. stay: the chip then waits for more, instead of starting its program (which would take
    the port away from the next step)."""
    name, _, _, options, _ = CHIPS[board.chip]
    fd, log = tempfile.mkstemp(prefix="desk-knob-", suffix=".log")
    try:
        command, frozen = _esptool(), getattr(sys, "frozen", False)
        with os.fdopen(fd, "wb") as out:
            child = subprocess.Popen(command + ([log] if frozen else []) + ["--chip", name, "--port", board.port, *options, *(("--after", "no-reset") if stay else ()), *map(str, args)],
                                     stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL if frozen else out, stderr=subprocess.DEVNULL if frozen else out,
                                     env={**os.environ, "PYTHONUNBUFFERED": "1", "PYTHONIOENCODING": "utf-8", "NO_COLOR": "1"},
                                     creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        while True:
            code = child.poll()
            with open(log, encoding="utf-8", errors="replace") as f:
                text = f.read()
            if code is not None:
                break
            if progress and (percents := re.findall(r"(\d+(?:\.\d+)?)%", text[-2000:])):
                progress(min(float(percents[-1]) / 100, 1))
            time.sleep(0.2)
        if code:
            lines = [line.strip() for line in text.splitlines() if "rror" in line or "ailed" in line] or ["the knob did not answer"]
            raise SetupError(f"The flashing tool stopped: {lines[-1][:200]}")
        return text
    finally:
        with contextlib.suppress(OSError):
            os.unlink(log)


def into_flashing(board, seconds=12):
    """The board, ready for esptool. A program with its own USB restarts into the flashing mode when its port is opened at 1200 baud."""
    end, asked = time.monotonic() + seconds, False
    while time.monotonic() < end:
        now = [b for b in boards() if b.chip == board.chip]
        if len(now) > 1:
            raise SetupError("More than one board is plugged in. Leave only the knob, and try again.")
        if now and now[0].denied and time.monotonic() > end - seconds + 3:
            raise SetupError(DENIED)
        if now and not now[0].denied:
            if not now[0].running:
                return now[0]
            if not asked:
                asked = True
                with contextlib.suppress(OSError):
                    _open_1200(now[0].port)
        time.sleep(0.4)
    raise SetupError("The knob did not go into its flashing mode. Unplug it, plug it in again, and try once more." if asked else "The knob is gone. Plug it in again, and try once more.")


def _open_1200(port):
    if os.name == "nt":
        import serial
        try:
            serial.Serial(port, 1200).close()
        except serial.SerialException as e:
            raise OSError(str(e)) from e
        return
    import termios
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        attrs = termios.tcgetattr(fd)
        attrs[4] = attrs[5] = termios.B1200
        termios.tcsetattr(fd, termios.TCSANOW, attrs)
    except termios.error:
        pass  # it restarted already
    finally:
        os.close(fd)


DENIED = "This account may not use the knob's USB port yet. Run ./install.sh in a terminal, then plug the knob in again."


def backup_path(chip):
    home = os.path.expanduser("~")
    documents = os.path.join(home, "Documents")
    folder = os.path.join(documents if os.path.isdir(documents) else home, "Desk Knob")
    stem = os.path.join(folder, f"original-{'main' if chip == MAIN else 'speaker'}-chip-{datetime.date.today()}")
    n = 1
    while os.path.exists(f"{stem}{f'-{n}' if n > 1 else ''}.bin"):  # never over an earlier one
        n += 1
    return f"{stem}{f'-{n}' if n > 1 else ''}.bin"


@contextlib.contextmanager
def _started_again(board):
    """If it goes wrong, the chip does not stay in its flashing mode, with a dark screen, but starts what is on it."""
    try:
        yield
    except BaseException:
        with contextlib.suppress(Exception):
            now = [b for b in boards() if b.chip == board.chip and not b.running]
            if len(now) == 1:
                esptool(now[0], "flash-id")
        raise


def install(board, backup, progress):
    """Put the firmware on a chip. backup: where to save what is on it now, or None. progress(text, 0 to 1 or None). Returns the version.
    Nothing is written before the firmware is here and checked, the chip is the right one, and the backup is whole."""
    chip = board.chip
    _, size, says, _, _ = CHIPS[chip]
    progress("Getting the firmware", None)
    path, version = firmware(chip, lambda f: progress("Getting the firmware", f))
    progress("Getting the flashing tool ready", None)
    _esptool()
    with port_free(), _started_again(board):
        progress("Talking to the knob", None)
        about = esptool(into_flashing(board), "flash-id", stay=True)
        flash = re.search(r"flash size:\s*(\d+)MB", about, re.I)
        if not re.search(says, about) or not flash or int(flash[1]) << 20 != size:
            raise SetupError("This is another board, not the knob. Nothing was changed. Leave only the knob plugged in, and try again.")
        if backup:
            progress("Saving the original program", 0)
            os.makedirs(os.path.dirname(backup), exist_ok=True)
            part = backup + ".part"
            try:
                esptool(into_flashing(board), "read-flash", "0", hex(size), part, progress=lambda f: progress("Saving the original program", f), stay=True)
                if os.path.getsize(part) != size:
                    raise SetupError("The original program could not be saved whole, so nothing was changed. Try again.")
                os.replace(part, backup)
            except SetupError as e:
                raise SetupError(f"The original program could not be saved, so nothing was changed. {e}") from e
            finally:
                with contextlib.suppress(OSError):
                    os.unlink(part)
        progress("Installing Desk Knob. Leave it plugged in", 0)
        try:
            esptool(into_flashing(board), "write-flash", "0x0", path, progress=lambda f: progress("Installing Desk Knob. Leave it plugged in", f))
        except SetupError as e:
            raise SetupError(f"It was not finished, and the knob needs it to start. Leave it plugged in and try again. {e}") from e
        if chip == MAIN:
            progress("Starting it", None)
            for _ in range(40):
                if any(b.chip == MAIN and b.running for b in boards()):
                    break
                time.sleep(0.5)  # else the window asks to plug it in again
    return version


# ---- what the windows say, the same on both

TITLES = {
    "connect": ("Connect your knob", "Plug it into this computer with its USB cable. The cable has to carry data; some only charge."),
    "install": ("Install Desk Knob", "Your knob is connected. This puts Desk Knob on it, in place of the program it came with."),
    "again": ("Install it again", "This puts the latest Desk Knob on your knob. It forgets its settings: Wi-Fi, alarms and paired devices."),
    "wifi": ("Connect it to Wi-Fi", "Then it has the weather and the right time without this computer. The password is kept on the knob and sent to nobody else."),
    "place": ("Clock and weather", "The knob finds where it is from its internet address, unless you choose a place."),
    "speaker": ("Use a Bluetooth speaker?", "Alarms, voice memos and spoken answers can play on one. This needs a second program on the knob, for its other chip. You can also do this later."),
    "turn": ("Turn the plug over", "Pull the USB-C plug out of the knob, turn it upside down and put it back. The knob has two chips, and the plug's direction picks one."),
    "back": ("Turn the plug back", "That was all. Pull the plug out of the knob, turn it back the way it was and put it in again."),
    "done": ("Your knob is ready", ""),
}
TIPS = [("Swipe up", "for all pages and Settings"), ("Swipe down", "for notifications, brightness and sleep"), ("Swipe sideways", "to go back"),
        ("Turn the ring", "for the volume, or to scroll a list")]
SPEAKER_TIP = ("Settings, Speaker", "on the knob, to find your speaker")


def situation():
    """What the first page has to say: (what, board). what: none, ours, other, speaker (the plug is the other way), denied, many."""
    found = boards()
    main, second = [b for b in found if b.chip == MAIN], [b for b in found if b.chip == SPEAKER]
    if len(main) > 1:
        return "many", None
    if main:
        return ("ours" if main[0].ours else "denied" if main[0].denied else "other"), main[0]
    if second:
        return "speaker", second[0]
    return "none", None


def second_situation(before):
    """While the plug should be turned over: (what, board). what: none, main (not turned yet), ready, denied, many. before: ports that
    were there already, which are other devices with the same USB chip."""
    found = boards()
    second = [b for b in found if b.chip == SPEAKER and b.port not in before] or [b for b in found if b.chip == SPEAKER and not any(x.chip == MAIN for x in found)]
    if any(b.chip == MAIN for b in found):
        return "main", None
    if len(second) > 1:
        return "many", None
    if second:
        return ("denied" if second[0].denied else "ready"), second[0]
    return "none", None


def first_time():
    """Whether to offer the setup by itself: once, and not to someone whose knob already works."""
    if knob_config.load().get("setup_offered"):
        return False
    known = bool(knob_config.device().get("settings"))
    knob_config.change(lambda c: c.update(setup_offered=True))
    return not known
