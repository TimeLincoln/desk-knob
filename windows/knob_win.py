#!/usr/bin/env python3
r"""Desk Knob for Windows: sends PC stats, the volume, what is playing, the clock and the weather to the knob over USB serial.

It speaks the same lines as the Linux program (host/knob_stats.py, which lists them) and shares its weather, clock, alarm, cover and
Claude usage code. What is different is where the numbers come from:
  CPU, RAM, network        psutil
  CPU and GPU temperature  LibreHardwareMonitor, if it is running (its WMI data); GPU load and temperature also from nvidia-smi
  Volume                   pycaw (the Windows mixer)
  Now playing, scrubbing   the Windows media session (what the media keys and the volume flyout use): Spotify, Chrome, VLC ...
  Alarm sound              the Windows alert sound
Desktop notifications are not supported on Windows.

    python knob_win.py            run, with a tray icon
    python knob_win.py --print    print the lines instead of using the knob (to check things work)
"""
import argparse
import asyncio
import os
import re
import socket
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
for path in (HERE, os.path.join(HERE, "..", "host")):  # installed next to the shared files, or run from the repository
    if os.path.exists(os.path.join(path, "knob_stats.py")):
        sys.path.insert(0, path)
        break

import knob_config  # noqa: E402
import knob_stats  # noqa: E402
from knob_stats import Alarms, Cover, Device, Memos, Weather, clean, clock_line, usage_known_line, usage_line, zone_line  # noqa: E402

try:
    import psutil
except ImportError:
    psutil = None
try:
    import serial
    from serial.tools import list_ports
except ImportError:
    serial = None
try:
    import winsound
except ImportError:  # not Windows (only when trying this out elsewhere)
    winsound = None

INTERVAL = 1.0
VIRTUAL = re.compile(r"loopback|vethernet|virtual|vmware|vbox|bluetooth|tailscale|wsl|docker|npcap|isatap|teredo|hyper-v|zerotier", re.I)


def hidden_run(cmd, timeout=3):
    """Run a command without a console window flashing up."""
    flags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
    try:
        return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, creationflags=flags).stdout
    except (OSError, subprocess.TimeoutExpired):
        return ""


class Stats:
    def __init__(self):
        self.sensors, self.sensor_at = {}, 0
        self.wmi = None
        if psutil:
            psutil.cpu_percent(None)

    def hardware_monitor(self):
        """CPU and GPU readings from LibreHardwareMonitor (or OpenHardwareMonitor), if it is running. Refreshed every few seconds."""
        if time.monotonic() - self.sensor_at < 3:
            return self.sensors
        self.sensor_at = time.monotonic()
        found = {}
        try:
            import wmi
            for ns in ("root\\LibreHardwareMonitor", "root\\OpenHardwareMonitor"):
                try:
                    conn = wmi.WMI(namespace=ns)
                    for s in conn.Sensor():
                        name, kind, hw = s.Name or "", s.SensorType, (s.Identifier or "").lower()
                        if kind == "Temperature" and "/cpu" in hw and re.search(r"package|tctl|tdie|cpu", name, re.I):
                            found.setdefault("cpu_temp", s.Value)
                        elif kind == "Temperature" and "gpu" in hw and re.search(r"core|edge|gpu", name, re.I):
                            found.setdefault("gpu_temp", s.Value)
                        elif kind == "Load" and "gpu" in hw and name == "GPU Core":
                            found.setdefault("gpu", s.Value)
                    if found:
                        break
                except Exception:
                    continue
        except ImportError:
            pass
        self.sensors = found
        return found

    @staticmethod
    def nvidia():
        out = hidden_run(["nvidia-smi", "--query-gpu=utilization.gpu,temperature.gpu", "--format=csv,noheader,nounits"])
        m = re.match(r"\s*(\d+)\s*,\s*(\d+)", out)
        return (int(m[1]), int(m[2])) if m else None

    def line(self):
        cpu = round(psutil.cpu_percent(None)) if psutil else 0
        mem = psutil.virtual_memory() if psutil else None
        used = (mem.total - mem.available) if mem else 0
        sensors = self.hardware_monitor()
        gpu, gpu_temp = round(sensors.get("gpu", 0)), round(sensors.get("gpu_temp", 0))
        if not gpu and not gpu_temp and (n := self.nvidia()):
            gpu, gpu_temp = n
        return "S {} {} {} {} {} {}\n".format(
            max(0, min(100, cpu)), round(sensors.get("cpu_temp", 0)),
            round(100 * used / mem.total) if mem else 0, round(used / 1024 ** 3 * 10),
            max(0, min(100, gpu)), gpu_temp)


class Network:
    """Bytes per second in and out over real network adapters (not loopback, VPNs, virtual switches)."""

    def __init__(self):
        self.last, self.at = self.totals(), time.monotonic()

    @staticmethod
    def totals():
        if not psutil:
            return 0, 0
        down = up = 0
        stats = psutil.net_if_stats()
        for name, c in psutil.net_io_counters(pernic=True).items():
            if name in stats and stats[name].isup and not VIRTUAL.search(name):
                down, up = down + c.bytes_recv, up + c.bytes_sent
        return down, up

    def line(self):
        now, at = self.totals(), time.monotonic()
        seconds = max(at - self.at, 0.1)
        down, up = (max(0, round((n - o) / seconds)) for n, o in zip(now, self.last))
        self.last, self.at = now, at
        return f"Q {down} {up}\n"


class Volume:
    """The Windows master volume, through pycaw."""

    def __init__(self):
        self.endpoint = None
        self.failed = False

    def open(self):
        from pycaw.pycaw import AudioUtilities, IAudioEndpointVolume
        from comtypes import CLSCTX_ALL
        speakers = AudioUtilities.GetSpeakers()
        if hasattr(speakers, "EndpointVolume"):  # newer pycaw
            return speakers.EndpointVolume
        from ctypes import POINTER, cast
        return cast(speakers.Activate(IAudioEndpointVolume._iid_, CLSCTX_ALL, None), POINTER(IAudioEndpointVolume))

    def line(self):
        if self.failed:
            return None
        try:
            if self.endpoint is None:  # opened again each time the output device changes
                self.endpoint = self.open()
            return f"V {round(self.endpoint.GetMasterVolumeLevelScalar() * 100)} {int(bool(self.endpoint.GetMute()))}\n"
        except Exception as e:
            if isinstance(e, ImportError):
                self.failed = True
                print("volume: pycaw is not installed", flush=True)
            self.endpoint = None
            return None


class Media:
    """What is playing, from the Windows media session. Everything runs in its own thread with its own event loop."""

    def __init__(self):
        self.cover = Cover()
        self.text = "M \t\nJ -1 0 0 0 0\n"
        self.session = None
        self.loop = asyncio.new_event_loop()
        self.live_key, self.live_edge, self.live_seen = None, 0, 0.0
        self.ok = True
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        asyncio.set_event_loop(self.loop)
        try:
            self.loop.run_until_complete(self.watch())
        except ImportError:
            print("media: the winrt packages are not installed, so there is no now playing", flush=True)
        except Exception as e:
            print(f"media: {e}", flush=True)

    async def watch(self):
        from winrt.windows.media.control import GlobalSystemMediaTransportControlsSessionManager as Manager
        manager = await Manager.request_async()
        while True:
            try:
                self.text = await self.read(manager)
            except Exception as e:
                print(f"media: {e}", flush=True)
                self.text = "M \t\nJ -1 0 0 0 0\n"
            await asyncio.sleep(0.5)

    async def read(self, manager):
        # a playing session first; else the one Windows calls current
        sessions = list(manager.get_sessions())
        playing = [s for s in sessions if s.get_playback_info().playback_status == 4]
        session = (playing or [manager.get_current_session()])[0] if (playing or manager.get_current_session()) else None
        self.session = session
        if session is None:
            self.cover.want(None, None)
            return "M \t\nJ -1 0 0 0 0\n"
        props = await session.try_get_media_properties_async()
        info, line = session.get_playback_info(), session.get_timeline_properties()
        status = int(info.playback_status)  # 4 playing, 5 paused
        if status not in (4, 5) or not props.title:
            self.cover.want(None, None)
            return "M \t\nJ -1 0 0 0 0\n"
        key = (props.title, props.artist)
        self.cover_source(key, props)
        start = line.start_time.total_seconds()
        position = line.position.total_seconds()
        if status == 4:  # it is only told when something changes: carry on from then
            position += max(0.0, (time.time() - line.last_updated_time.timestamp()))
        length = max(line.end_time.total_seconds() - start, 0)
        can_seek = bool(info.controls.is_playback_position_enabled)
        position = max(position - start, 0)
        live = 0
        if length <= 0 or length > 2 * 86400:  # a stream
            length = 0
            if can_seek:
                if key != self.live_key:
                    self.live_key, self.live_edge, self.live_seen = key, position, time.monotonic()
                length, live = max(self.live_edge + (time.monotonic() - self.live_seen), position), 1
        return (f"M {clean(props.title, 120)}\t{clean(props.artist or '', 120)}\n"
                f"J {int(position)} {int(length)} {int(status == 4)} {int(can_seek and length > 0)} {live}\n")

    def cover_source(self, key, props):
        """Start fetching the picture of a new track (the Windows thumbnail) in the background."""
        with self.cover.lock:
            if key == self.cover.key:
                return
            self.cover.key, self.cover.data = key, (None if props.thumbnail else b"")
        if props.thumbnail:
            threading.Thread(target=lambda: asyncio.run(self.load_cover(key, props.thumbnail)), daemon=True).start()

    async def load_cover(self, key, reference):
        result = b""
        try:
            from winrt.windows.storage.streams import Buffer, DataReader, InputStreamOptions
            stream = await reference.open_read_async()
            size = min(int(stream.size), Cover.BYTES)
            buffer = Buffer(size)
            await stream.read_async(buffer, size, InputStreamOptions.READ_AHEAD)
            data = bytearray(buffer.length)
            DataReader.from_buffer(buffer).read_bytes(data)
            result = self.cover.convert(bytes(data))
        except Exception as e:  # no picture is fine
            print(f"cover: {e}", flush=True)
        with self.cover.lock:
            if self.cover.key == key:
                self.cover.data = result

    def lines(self):
        return self.text

    def call(self, coroutine_factory):
        """Run something on the media session on the thread that owns it."""
        if self.session is None or not self.loop.is_running():
            return
        session = self.session

        async def go():
            try:
                await coroutine_factory(session)
            except Exception as e:
                print(f"media: {e}", flush=True)
        asyncio.run_coroutine_threadsafe(go(), self.loop)

    def control(self, action):
        self.call({"play": lambda s: s.try_toggle_play_pause_async(), "next": lambda s: s.try_skip_next_async(),
                   "previous": lambda s: s.try_skip_previous_async()}[action])

    def seek(self, seconds):
        self.call(lambda s: s.try_change_playback_position_async(int(seconds * 10_000_000)))  # in 100 ns


class Ringer:
    """Repeats the alert sound until stopped."""

    def __init__(self):
        self.until = 0
        self.thread = None

    def start(self):
        self.until = time.monotonic() + knob_stats.RING_MAX
        if self.thread is None or not self.thread.is_alive():
            self.thread = threading.Thread(target=self.run, daemon=True)
            self.thread.start()

    def stop(self):
        self.until = 0

    def run(self):
        while time.monotonic() < self.until:
            if winsound:
                winsound.PlaySound("SystemExclamation", winsound.SND_ALIAS)
            time.sleep(0.6)

    def tick(self):
        pass


class Link:
    """The USB serial connection to the knob: found by name, read without blocking, written without waiting for long."""

    def __init__(self):
        self.port, self.inbox = None, b""

    @staticmethod
    def find():
        for p in list_ports.comports():
            if (p.product or "") == "Desk Knob" or (p.description or "").startswith("Desk Knob"):
                return p.device
        for p in list_ports.comports():  # Windows does not give the name; the chip's built-in USB (flashing mode, or other firmware) has colons in its serial number
            if p.vid == 0x303A and "JTAG" not in (p.description or "") and ":" not in (p.serial_number or ""):
                return p.device
        return None

    def open(self):
        device = self.find()
        if not device:
            return False
        port = serial.Serial()
        port.port, port.baudrate, port.timeout, port.write_timeout = device, 115200, 0, 0.5
        port.dtr, port.rts = True, False  # not a reset
        port.open()
        self.port, self.inbox = port, b""
        return True

    def close(self):
        if self.port:
            try:
                self.port.close()
            except OSError:
                pass
        self.port = None

    def write(self, text):
        if not self.port:
            return
        try:
            self.port.write(text.encode())
        except serial.SerialTimeoutException:
            pass  # the knob is not reading; the next line replaces this one
        except (serial.SerialException, OSError):
            self.close()
            raise

    def read_lines(self):
        try:
            data = self.port.read(self.port.in_waiting or 1) if self.port else b""
        except (serial.SerialException, OSError):
            self.close()
            raise
        *lines, self.inbox = (self.inbox + data).split(b"\n")
        self.inbox = self.inbox[-1000:]
        return [line.strip() for line in lines]


class Program:
    def __init__(self, printing):
        self.printing = printing
        self.link = None if printing else Link()
        self.connected, self.last_error = False, None
        self.config, self.config_stamp = knob_config.load(), knob_config.stamp()
        self.weather = Weather(self.config)
        self.stats, self.network, self.volume, self.media = Stats(), Network(), Volume(), Media()
        self.alarms, self.ringer = Alarms(), Ringer()
        self.cover_sent = None
        self.memos, self.device = Memos(self.send), Device(self.send)
        self.paused_until = 0  # the setup window has the knob's port until then
        self.control = None
        if not printing:
            self.control = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            self.control.bind(("127.0.0.1", knob_config.CONTROL_PORT))
            self.control.setblocking(False)

    def send(self, text):
        if text is None:
            return
        if self.printing:
            print(text, end="", flush=True)
        elif self.connected:
            try:
                self.link.write(text)
            except (serial.SerialException, OSError):
                self.disconnected()

    def send_cover(self):
        """Once per track (and again after reconnecting), a few lines at a time so the knob's buffer keeps up."""
        key, lines = self.media.cover.key, self.media.cover.lines()
        if lines is None or key == self.cover_sent or (not self.connected and not self.printing):
            return
        self.cover_sent = key
        if self.printing:
            return print(f"(cover: {len(lines) - 1} lines)", flush=True)
        for i, line in enumerate(lines):
            self.send(line)
            if not self.connected:
                return
            if i % 8 == 7:
                time.sleep(0.02)

    def disconnected(self):
        self.memos.abandon()
        self.link.close()
        self.connected = False
        self.cover_sent = None
        self.ringer.stop()
        self.device.connected(False)
        print("knob disconnected", flush=True)

    def connect(self):
        try:
            if self.link.open():
                self.connected, self.last_error, self.cover_sent = True, None, None
                print("knob connected", flush=True)
                self.device.connected(True)
        except (serial.SerialException, OSError) as e:
            if str(e) != self.last_error:
                self.last_error = str(e)
                print(f"cannot open knob: {e}", flush=True)

    def read_knob(self):
        try:
            lines = self.link.read_lines()
        except (serial.SerialException, OSError):
            return self.disconnected()
        for line in lines:
            if self.memos.line(line) or self.device.line(line):
                pass
            elif line == b"RING":
                self.ringer.start()
            elif line == b"STOP":
                self.ringer.stop()
            elif m := re.fullmatch(rb"MEDIA (play|next|previous)", line):
                self.media.control(m[1].decode())
            elif m := re.fullmatch(rb"SEEK (\d{1,6})", line):
                self.media.seek(int(m[1]))

    def read_control(self):
        try:
            command = self.control.recv(300).decode(errors="ignore")
        except (BlockingIOError, OSError):
            return
        if self.memos.command(command) or self.device.command(command):
            return
        if m := re.fullmatch(r"pause (\d{1,2})", command):  # seconds; 0: carry on
            self.paused_until = time.monotonic() + int(m[1])
            if int(m[1]) and self.connected:
                self.disconnected()
            return
        if m := re.fullmatch(r"timer (\d{1,5})", command):
            self.send(f"T {int(m[1])}\n")
        if m := re.fullmatch(r"wifi ([^\t\r\n]{1,32})\t([^\t\r\n]{0,63})", command):
            self.send(f"WIFI {m[1]}\t{m[2]}\n")
        elif command == "wifi-forget":
            self.send("WIFI\n")

    def reload_config(self):
        stamp = knob_config.stamp(), self.device.state["settings"]
        if stamp == self.config_stamp:
            return
        self.config_stamp, old = stamp, self.config
        self.config = knob_config.with_device(knob_config.load(), stamp[1])
        if any(old.get(k) != self.config.get(k) for k in ("latitude", "longitude", "units")):
            self.weather.stopped.set()
            self.weather = Weather(self.config)

    def tick(self):
        if not self.connected and not self.printing and time.monotonic() >= self.paused_until:
            self.connect()
        self.reload_config()
        for label in self.alarms.due(self.config):
            self.send(f"A {clean(label, 60)}\n")
            self.ringer.start()
        self.send(self.stats.line())
        self.send(self.network.line())
        self.send(self.media.lines())
        self.send_cover()
        self.send(clock_line(self.config))
        self.send(zone_line())
        self.send(self.weather.line())
        self.send(usage_line(self.config))
        self.send(usage_known_line())
        self.send(self.volume.line())

    def run(self):
        next_tick = time.monotonic()
        last_volume = None
        while True:
            if self.connected:
                self.read_knob()
            if self.control:
                self.read_control()
            if time.monotonic() >= next_tick:
                next_tick = time.monotonic() + INTERVAL
                self.tick()
            else:  # the volume is sent as soon as it moves, not once a second
                line = self.volume.line()
                if line != last_volume:
                    last_volume = line
                    self.send(line)
                time.sleep(0.05)

    def close(self):
        self.ringer.stop()
        if self.link:
            self.link.close()


def open_window(option, script):
    """Another window of this program, in its own process: the packaged program has them inside, the other as scripts."""
    if getattr(sys, "frozen", False):
        return subprocess.Popen([sys.executable, option])
    exe = sys.executable.replace("python.exe", "pythonw.exe") if os.name == "nt" else sys.executable
    return subprocess.Popen([exe, os.path.join(HERE, script)])


def offer_setup():
    """The first time, unless a knob that already works answers within a few seconds."""
    import knob_setup
    time.sleep(6)
    if knob_setup.first_time():
        open_window("--setup", "knob_win_setup.py")


def tray(program):
    """A tray icon with Settings and Quit, if pystray is there. Runs beside the main loop."""
    try:
        import pystray
        from PIL import Image
    except ImportError:
        return None
    image = Image.open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "desk-knob.ico"))

    def settings(*_):
        open_window("--settings", "knob_win_settings.py")

    def set_up(*_):
        open_window("--setup", "knob_win_setup.py")

    def quit_(icon, *_):
        icon.stop()
        os._exit(0)

    icon = pystray.Icon("desk-knob", image, "Desk Knob", pystray.Menu(
        pystray.MenuItem("Settings", settings, default=True), pystray.MenuItem("Set up a knob", set_up), pystray.MenuItem("Quit", quit_)))
    icon.run_detached()
    return icon


def main():
    if sys.argv[1:2] == ["--esptool"]:  # the setup window flashes with this
        import knob_setup
        return knob_setup.run_esptool(sys.argv[2:])
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--print", action="store_true", help="print the lines instead of using the knob")
    ap.add_argument("--settings", action="store_true", help="open the settings window instead")
    ap.add_argument("--setup", action="store_true", help="open the window that sets up a new knob instead")
    args = ap.parse_args()
    if args.setup:
        import knob_win_setup
        return knob_win_setup.Setup().mainloop()
    if args.settings:
        import knob_win_settings
        return knob_win_settings.Settings().mainloop()
    if not args.print and serial is None:
        sys.exit("pyserial is not installed: pip install -r requirements.txt")
    program = Program(args.print)
    if not args.print:
        tray(program)
        threading.Thread(target=offer_setup, daemon=True).start()
    print("Desk Knob: notifications are not supported on Windows", flush=True)
    try:
        program.run()
    except KeyboardInterrupt:
        pass
    finally:
        program.close()


if __name__ == "__main__":
    main()
