"""Checks the setup of a new knob without one: python3 tools/test_setup.py"""
import hashlib, os, sys, tempfile
sys.dont_write_bytecode = True
home = tempfile.mkdtemp()
os.environ["HOME"] = os.environ["XDG_RUNTIME_DIR"] = home
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "host"))
import knob_config, knob_setup as k, knob_update  # noqa: E402,E401

real_esptool = k.esptool
JTAG, RUNNING = "D0:CF:00:00:00:01", "D0CF00000001"
ports, denied, calls, commands = [], set(), [], []
k._ports = lambda: list(ports)
k.os.access = lambda p, _: p not in denied
k._esptool = lambda: ["esptool"]
k.program_command = lambda text: commands.append(text) or True
k.time.sleep = lambda s, real=k.time.sleep: real(min(s, 0.01))
main = lambda serial=JTAG, name="", port="ttyACM0": (port, 0x303A, 0x1001, name, serial)  # noqa: E731
second = lambda port="ttyUSB0": (port, 0x1A86, 0x7523, "USB Serial", "")  # noqa: E731

# what is plugged in
def see(*p):
    ports[:] = p
    return k.situation()[0]
assert see() == "none" and see(second()) == "speaker" and see(main(), main(port="ttyACM1")) == "many"
assert see(main()) == "other" and see(main(RUNNING, "Desk Knob")) == "ours" and see(main(RUNNING, "Other thing")) == "other"
assert see(main(RUNNING)) == "other"  # Windows gives no name ...
knob_config.device = lambda: {"connected": True, "settings": {"time24": "1"}}
assert see(main(RUNNING)) == "ours" and see(main()) == "other"  # ... but the program knows once the knob has answered
knob_config.device = lambda: {"connected": True, "settings": {"time24": "1"}, "wireless": True}
assert see(main(RUNNING)) == "other"  # that one is somewhere on the network
knob_config.device = lambda: {"connected": False, "settings": {}}
denied.add("ttyACM0")
assert see(main()) == "denied"
denied.clear()
turn = lambda before, *p: (ports.__setitem__(slice(None), p), k.second_situation(before)[0])[1]  # noqa: E731
assert turn(set(), main()) == "main" and turn(set()) == "none" and turn(set(), second()) == "ready" and turn(set(), second(), second("ttyUSB1")) == "many"
assert turn({"ttyUSB0"}, second(), second("ttyUSB1")) == "ready" and k.second_situation({"ttyUSB0"})[1].port == "ttyUSB1"  # the other was there before
assert turn({"ttyUSB0"}, second()) == "ready"  # turned over before the page came

# the firmware: only what the checksums say
files = {"desk-knob-9.9.9.bin": b"main", "second-chip-speaker-9.9.9.bin": b"second"}
sums = "".join(f"{hashlib.sha256(d).hexdigest()}  {n}\n" for n, d in files.items()).encode()
served = {**files, "SHA256SUMS": sums}
got = []
def download(url, path, progress):
    got.append(url)
    open(path, "wb").write(served[url])
knob_update.latest = lambda: {"version": "9.9.9", "files": {n: n for n in served}}
knob_update._download = download
path, version = k.firmware("main")
assert open(path, "rb").read() == b"main" and version == "9.9.9" and k.firmware("speaker")[0].endswith("second-chip-speaker-9.9.9.bin")
got.clear(), k.firmware("main")
assert got == ["SHA256SUMS"]  # it is here already
def refused(call, *words):
    try:
        call()
    except k.SetupError as e:
        assert all(w in str(e) for w in words), e
        return
    raise AssertionError("went on")
os.unlink(path)
served["desk-knob-9.9.9.bin"] = b"mai"
refused(lambda: k.firmware("main"), "whole")
assert not os.path.exists(path) and not os.path.exists(path + ".part")
served["desk-knob-9.9.9.bin"] = b"main"

# installing: the order, and that nothing is written when something is not right
about, backup_size, fails = "Chip type: ESP32-S3 (QFN56)\nDetected flash size: 16MB\n", None, None
def esptool(board, *args, progress=None, stay=False):
    calls.append(args[0] + ("" if stay else " start"))
    if progress:
        progress(0.5)
    if args[0] == fails:
        raise k.SetupError("it said no")
    if args[0] == "flash-id":
        return about
    if args[0] == "read-flash":
        with open(args[3], "wb") as f:
            f.truncate(int(args[2], 16) if backup_size is None else backup_size)
    if args[0] == "write-flash":
        assert args[1] == "0x0"
        if board.chip == "main":
            ports[:] = [main(RUNNING, "Desk Knob")]
k.esptool = esptool
k._open_1200 = lambda port: ports.__setitem__(slice(None), [main()])
backup = os.path.join(home, "b", "x.bin")
def run(chip="main", save=backup):
    calls.clear(), commands.clear()
    return k.install(k.Board(chip, "p", False, False, False), save, lambda text, part: None)
ports[:] = [main(RUNNING, "Other thing")]  # it has to be asked for the flashing mode
assert run() == "9.9.9" and calls == ["flash-id", "read-flash", "write-flash start"] and os.path.getsize(backup) == 1 << 24
assert commands[0] == "pause 6" and commands[-1] == "pause 0"
def nothing_written(*words, **how):
    os.path.exists(backup) and os.unlink(backup)
    refused(lambda: run(**how), *words)
    assert "write-flash start" not in calls and "write-flash" not in calls and (calls[-1:] == ["flash-id start"] or not calls) and not os.path.exists(backup) and not os.path.exists(backup + ".part") and commands[-1] == "pause 0", calls
ports[:], backup_size = [main()], 1000
nothing_written("nothing was changed")
backup_size, fails = None, "read-flash"
nothing_written("nothing was changed", "it said no")
fails, about = None, "Chip type: ESP32-S3\nDetected flash size: 8MB\n"
nothing_written("another board")
about = "Chip type: ESP32-D0WD-V3\nDetected flash size: 4MB\n"
ports[:] = [second()]
nothing_written("another board", chip="speaker")
about = "Chip type: ESP32-U4WDH (revision v3.1)\nDetected flash size: 4MB\n"
assert run("speaker") == "9.9.9" and os.path.getsize(backup) == 1 << 22
fails = "write-flash"
refused(lambda: run("speaker", None), "try again")
assert calls == ["flash-id", "write-flash start", "flash-id start"]
fails, ports[:] = None, [second(), second("ttyUSB1")]
os.unlink(backup)
nothing_written("More than one", chip="speaker")

# esptool's own output: how far it is, and what went wrong
k.esptool = real_esptool
fake = os.path.join(home, "fake.py")
open(fake, "w").write("import sys, time\nprint('Reading ' + chr(0x2501) * 9 + ' 41.5% 1kB', flush=True)\ntime.sleep(0.6)\nif 'bad' in sys.argv: print('A fatal error occurred: No serial data received.'); sys.exit(2)\nprint(' '.join(sys.argv[1:]))\n")
k._esptool = lambda: [sys.executable, fake]
seen = []
said = k.esptool(k.Board("speaker", "P1", False, False, False), "read-flash", progress=seen.append)
assert "--chip esp32 --port P1 --baud 460800 read-flash" in said and seen and seen[-1] == 0.415, (said, seen)
refused(lambda: k.esptool(k.Board("main", "P1", False, False, False), "bad"), "No serial data received")
a = k.backup_path("main")
os.makedirs(os.path.dirname(a)), open(a, "w").close()
assert k.backup_path("main") == a[:-4] + "-2.bin"  # an earlier one stays
assert k.first_time() and not k.first_time()
print("setup ok")
