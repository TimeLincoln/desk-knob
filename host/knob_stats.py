#!/usr/bin/env python3
r"""Send PC stats and the current volume to the desk knob over USB serial.

Lines sent:
  S <cpu%> <cpuTempC> <ram%> <ramUsed, tenths of GiB> <gpu%> <gpuTempC>
  V <volume%> <muted 0|1>
  M <title>\t<artist>       (playing or paused; both empty if nothing)
  J <position s, -1 unknown> <length s> <playing> <can seek>
  C <time>\t<AM|PM>\t<weekday, month>\t<day>\t<city>
  W <temp>\t<sky>\t<high and low>\t<icon>   (empty until known)
  F <day>\t<high>\t<low>\t<chance of rain>\t<icon>, three times   (forecast)
  N <app>\t<title>\t<text>           (a new desktop notification)
  U <5h %>\t<reset>\t<7d %>\t<reset>\t<note>   (Claude usage)
  A <label>                         (an alarm is going off)
  T <seconds>                       (start the timer)
  R <1 = USB port on top, 0 = at the bottom>
  P <pages in order, one character each ("0" + its number), "-" after those only in the app list>
  D <label>\t<label>...              (controller buttons)
  K <hex>                           (press this media key)
The knob sends BTN <n> when a controller button is pressed, MEDIA play|next|previous
and SEEK <s> from the now playing page, and RING and STOP when an
alarm or timer starts and stops.

Settings: see knob_config.py. Weather: open-meteo.com.
"""
import argparse
import glob
import html
import json
import signal
import socket
import os
import re
import select
import subprocess
import termios
import threading
import time
import tty

import knob_config
from knob_config import fetch_json

try:
    from gi.repository import Gio, GLib
except ImportError:  # no python-gobject: everything but the song still works
    Gio = None

PORT_GLOB = "/dev/serial/by-id/*Desk_Knob*"
INTERVAL = 1.0
CLAUDE_USAGE = os.path.expanduser("~/.claude/.claude-manager/statusline.json")  # written by claude-manager
ALARM_SOUND = "/usr/share/sounds/freedesktop/stereo/alarm-clock-elapsed.oga"
RING_MAX = 60
WEATHER_EVERY, WEATHER_RETRY, WEATHER_EXPIRES = 15 * 60, 2 * 60, 2 * 3600
SKY = {0: "Clear", 1: "Mostly clear", 2: "Partly cloudy", 3: "Cloudy", 45: "Fog", 48: "Freezing fog",
       51: "Light drizzle", 53: "Drizzle", 55: "Heavy drizzle", 56: "Freezing drizzle", 57: "Freezing drizzle",
       61: "Light rain", 63: "Rain", 65: "Heavy rain", 66: "Freezing rain", 67: "Freezing rain",
       71: "Light snow", 73: "Snow", 75: "Heavy snow", 77: "Snow grains",
       80: "Light showers", 81: "Showers", 82: "Heavy showers", 85: "Snow showers", 86: "Snow showers",
       95: "Thunderstorm", 96: "Thunderstorm, hail", 99: "Thunderstorm, hail"}

# Weather code -> Icon number in src/ui.h
ICONS = {0: 1, 1: 1, 2: 3, 3: 5, 45: 6, 48: 6, 56: 8, 57: 8, 66: 8, 67: 8, 95: 10, 96: 10, 99: 10,
         **dict.fromkeys((51, 53, 55, 61, 63, 65, 80, 81, 82), 7), **dict.fromkeys((71, 73, 75, 77, 85, 86), 9)}
NIGHT_ICONS = {1: 2, 3: 4}


def read(path, default="0"):
    try:
        with open(path) as f:
            return f.read().strip()
    except OSError:
        return default


def hwmon_temp(driver, label):
    """Path of a temperature input, found by driver name and sensor label."""
    for d in glob.glob("/sys/class/hwmon/hwmon*"):
        if read(f"{d}/name") != driver:
            continue
        for p in glob.glob(f"{d}/temp*_label"):
            if read(p) == label:
                return p.replace("_label", "_input")
    return ""


class Stats:
    def __init__(self):
        self.cpu_temp = hwmon_temp("coretemp", "Package id 0") or hwmon_temp("k10temp", "Tctl")  # Intel, AMD
        self.gpu_temp = hwmon_temp("amdgpu", "edge")
        self.gpu_busy = next(iter(glob.glob("/sys/class/drm/card*/device/gpu_busy_percent")), "")
        self.last = self.cpu_times()

    @staticmethod
    def cpu_times():
        t = [int(v) for v in read("/proc/stat").splitlines()[0].split()[1:9]]
        return sum(t), t[3] + t[4]  # total, idle + iowait

    def line(self):
        now = self.cpu_times()
        total, idle = now[0] - self.last[0], now[1] - self.last[1]
        self.last = now
        cpu = round(100 * (total - idle) / total) if total > 0 else 0
        mem = dict(re.findall(r"^(\w+):\s+(\d+)", read("/proc/meminfo"), re.M))
        mem_total = int(mem["MemTotal"])
        used = mem_total - int(mem["MemAvailable"])
        return "S {} {} {} {} {} {}\n".format(
            max(0, min(100, cpu)),
            int(read(self.cpu_temp)) // 1000,
            round(100 * used / mem_total),
            round(used / 1024 / 1024 * 10),
            int(read(self.gpu_busy)),
            int(read(self.gpu_temp)) // 1000,
        )


def volume_line():
    try:
        out = subprocess.run(["wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@"],
                             capture_output=True, text=True, timeout=2).stdout
    except (OSError, subprocess.TimeoutExpired):
        return None
    m = re.search(r"Volume: ([\d.]+)", out)
    return f"V {round(float(m[1]) * 100)} {int('MUTED' in out)}\n" if m else None


def clock_line(config):
    now = time.localtime()
    date = time.strftime("%a, %b", now).upper() + f"\t{now.tm_mday}\t{clean(config.get('place', '').split(',')[0], 30)}"
    if config.get("clock", 12) == 24:
        return f"C {time.strftime('%H:%M', now)}\t\t{date}\n"
    return f"C {now.tm_hour % 12 or 12}:{now.tm_min:02}\t{'AM' if now.tm_hour < 12 else 'PM'}\t{date}\n"


class Weather:
    """Fetches in its own thread so a slow network never delays the volume."""

    def __init__(self, config):
        self.config, self.lines, self.fetched = config, "", 0
        self.stopped = threading.Event()
        if "latitude" in config and "longitude" in config:
            threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        failing = False
        while not self.stopped.is_set():
            try:
                self.lines, self.fetched = self.fetch(), time.monotonic()
                failing = False
            except (OSError, ValueError, KeyError, IndexError, TypeError) as e:
                if not failing:
                    print(f"weather: {e}", flush=True)
                failing = True
            self.stopped.wait(WEATHER_RETRY if failing else WEATHER_EVERY)

    def fetch(self):
        units = self.config.get("units", "fahrenheit")
        d = fetch_json("api.open-meteo.com", "/v1/forecast",
                       latitude=self.config["latitude"], longitude=self.config["longitude"],
                       current="temperature_2m,weather_code,is_day", daily="weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max",
                       temperature_unit=units, timezone="auto", forecast_days=4)
        now, day = d["current"], d["daily"]
        high, low = ([round(t) for t in day[f"temperature_2m_{m}"]] for m in ("max", "min"))
        fields = []
        for i in (1, 2, 3):  # today is on the clock page
            chance = day["precipitation_probability_max"][i]
            fields += [time.strftime("%a", time.strptime(day["time"][i], "%Y-%m-%d")), f"{high[i]}°", f"{low[i]}°",
                       f"{chance}%" if chance else "", str(ICONS.get(day["weather_code"][i], 0))]
        icon = ICONS.get(now["weather_code"], 0)
        if not now["is_day"]:
            icon = NIGHT_ICONS.get(icon, icon)
        return "W {}°\t{}\tH {}°  L {}°\t{}\nF {}\n".format(
            round(now["temperature_2m"]), SKY.get(now["weather_code"], ""),
            high[0], low[0], icon, "\t".join(fields))

    def line(self):
        fresh = self.lines and time.monotonic() - self.fetched < WEATHER_EXPIRES
        return self.lines if fresh else "W \t\t\t\nF " + "\t" * 14 + "\n"


def usage_line(config):
    """Claude limits, as last reported to Claude Code's status line."""
    try:
        with open(CLAUDE_USAGE) as f:
            d = json.load(f)
        limits, captured = d.get("rateLimits") or {}, d["capturedAt"] / 1000
    except (OSError, ValueError, KeyError, TypeError):
        return "U \t\t\t\t\n"
    now, fields = time.time(), []
    for key in ("fiveHour", "sevenDay"):
        limit = limits.get(key)
        if not limit:
            fields += ["", ""]
        elif limit["resetsAt"] <= now:
            fields += ["0", "has reset"]
        else:
            minutes = int(limit["resetsAt"] - now) // 60
            days, hours = minutes // 1440, minutes // 60 % 24
            left = f"{days}d {hours}h" if days else f"{hours}h {minutes % 60}m" if hours else f"{minutes}m"
            fields += [str(round(limit["usedPercent"])), f"resets in {left}"]
    stale = now - captured > 600
    clock = "%H:%M" if config.get("clock", 12) == 24 else "%I:%M %p"
    fields.append(time.strftime(f"as of {'%a ' if now - captured > 86400 else ''}{clock}", time.localtime(captured)) if stale else "")
    return "U " + "\t".join(fields) + "\n"


class Alarms:
    def __init__(self):
        self.checked = int(time.time()) // 60

    def due(self, config):
        """Labels of alarms whose minute has come, also if the PC just woke from a short sleep."""
        now = int(time.time()) // 60
        minutes = range(max(self.checked + 1, now - 10), now + 1)
        self.checked = now
        labels, finished = [], []
        for minute in minutes:
            t = time.localtime(minute * 60)
            for alarm in config.get("alarms", []):
                if not alarm.get("enabled") or alarm.get("time") != time.strftime("%H:%M", t):
                    continue
                days = alarm.get("days", [])
                if days and t.tm_wday not in days:
                    continue
                labels.append(alarm.get("label") or "Alarm")
                if not days:
                    finished.append(alarm)
        if finished:  # one-time alarms switch themselves off
            def switch_off(c):
                for alarm in c.get("alarms", []):
                    if alarm in finished:
                        alarm["enabled"] = False
            knob_config.change(switch_off)
        return labels


class Ringer:
    """Repeats the alarm sound until stopped."""

    def __init__(self):
        self.until, self.proc = 0, None

    def start(self):
        self.until = time.monotonic() + RING_MAX
        self.tick()

    def stop(self):
        self.until = 0
        if self.proc and self.proc.poll() is None:
            self.proc.terminate()
            self.proc.wait()
        self.proc = None

    def tick(self):
        if time.monotonic() < self.until and (self.proc is None or self.proc.poll() is not None):
            self.proc = subprocess.Popen(["pw-play", ALARM_SOUND], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def clean(s, max_bytes):
    """One line, short enough for the knob's buffers."""
    s = re.sub(r"[\x00-\x20\x7f]+", " ", s).strip()
    return s.encode()[:max_bytes].decode(errors="ignore")


class Notifications:
    """Watches the session bus for apps posting desktop notifications."""

    def __init__(self):
        self.buffer = b""
        self.recent = {}  # line -> when it was last seen
        self.proc = subprocess.Popen(
            ["busctl", "--user", "--json=short", "monitor",
             "--match=type='method_call',interface='org.freedesktop.Notifications',member='Notify'"],
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)

    def read(self):
        """Lines for the notifications that arrived, or None if the watcher ended."""
        data = os.read(self.proc.stdout.fileno(), 1 << 20)
        if not data:
            self.proc.wait()
            return None
        *messages, self.buffer = (self.buffer + data).split(b"\n")
        return [line for line in map(self.line, messages) if line and self.is_new(line)]

    def is_new(self, line):
        """GNOME relays each notification, so the same one arrives twice."""
        now = time.monotonic()
        self.recent = {k: t for k, t in self.recent.items() if now - t < 1}
        if line in self.recent:
            return False
        self.recent[line] = now
        return True

    @staticmethod
    def line(message):
        try:
            m = json.loads(message)
            if m.get("member") != "Notify":
                return None
            app, replaces, _icon, title, body, _actions, hints, _timeout = m["payload"]["data"]
        except (ValueError, KeyError, TypeError):
            return None
        # Skip updates of an existing one (progress bars) and on-screen volume popups.
        if app == knob_config.APP_NAME or replaces or "x-canonical-private-synchronous" in hints or hints.get("transient", {}).get("data"):
            return None
        body = html.unescape(re.sub(r"<[^>]+>", " ", body))
        return f"N {clean(app or 'Notification', 40)}\t{clean(title, 100)}\t{clean(body, 100)}\n"


class Media:
    """What is playing or paused, from any player that supports MPRIS."""

    IFACE, PATH = "org.mpris.MediaPlayer2.Player", "/org/mpris/MediaPlayer2"

    def __init__(self):
        self.bus = Gio.bus_get_sync(Gio.BusType.SESSION) if Gio else None
        self.player, self.track, self.position = None, None, 0

    def call(self, dest, path, iface, method, args=None):
        return self.bus.call_sync(dest, path, iface, method, args, None,
                                  Gio.DBusCallFlags.NO_AUTO_START, 200, None).unpack()

    def players(self):
        """(bus name, properties) of each player that has something loaded."""
        if not self.bus:
            return
        try:
            names, = self.call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "ListNames")
        except GLib.Error:
            return
        for name in names:
            if not name.startswith("org.mpris.MediaPlayer2."):
                continue
            try:
                p, = self.call(name, self.PATH, "org.freedesktop.DBus.Properties", "GetAll", GLib.Variant("(s)", (self.IFACE,)))
            except GLib.Error:
                continue
            if p.get("PlaybackStatus") in ("Playing", "Paused") and p.get("Metadata", {}).get("xesam:title"):
                yield name, p

    def lines(self):
        # A playing one first; among paused ones, stay with the last used.
        found = max(self.players(), key=lambda f: (f[1]["PlaybackStatus"] == "Playing", f[0] == self.player), default=None)
        if not found:
            self.player = None
            return "M \t\nJ -1 0 0 0\n"
        self.player, p = found
        meta = p["Metadata"]
        self.track = meta.get("mpris:trackid")
        self.position = p.get("Position", -1)
        length = max(int(meta.get("mpris:length", 0)), 0)
        title, artist = meta["xesam:title"], ", ".join(meta.get("xesam:artist") or [])
        at = self.position // 1_000_000 if self.position >= 0 else -1
        return (f"M {clean(title, 120)}\t{clean(artist, 120)}\n"
                f"J {at} {length // 1_000_000} {int(p['PlaybackStatus'] == 'Playing')} {int(bool(p.get('CanSeek')))}\n")

    def control(self, action):
        self.command({"play": "PlayPause", "next": "Next", "previous": "Previous"}[action])

    def seek(self, seconds):
        target = seconds * 1_000_000
        track = self.track if isinstance(self.track, str) and GLib.Variant.is_object_path(self.track) else None
        if track and not track.endswith("/NoTrack") and self.command("SetPosition", GLib.Variant("(ox)", (track, target))):
            return
        self.command("Seek", GLib.Variant("(x)", (target - max(self.position, 0),)))

    def command(self, method, args=None):
        if not self.player:
            return False
        try:
            self.call(self.player, self.PATH, self.IFACE, method, args)
            return True
        except GLib.Error as e:
            print(f"media: {method}: {e.message}", flush=True)
            return False


def watch_audio():
    return subprocess.Popen(["pactl", "subscribe"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                            env={**os.environ, "LC_ALL": "C"})


def open_port():
    for path in glob.glob(PORT_GLOB):
        fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        tty.setraw(fd)
        attrs = termios.tcgetattr(fd)
        attrs[2] &= ~termios.HUPCL  # closing the port must not toggle the reset lines
        termios.tcsetattr(fd, termios.TCSANOW, attrs)
        return fd
    return None


def run_detached(*command):
    """Run in the desktop's own environment, and outlive this program."""
    result = subprocess.run(["systemd-run", "--user", "--collect", "--quiet", "--property=KillMode=process", "--",
                             *filter(None, command)], capture_output=True, text=True)
    if result.returncode:
        print(f"button failed: {result.stderr.strip()}", flush=True)


def open_control():
    """Socket on which the settings app sends commands such as "timer 300"."""
    path = knob_config.SOCKET
    if os.path.exists(path):
        os.unlink(path)
    sock = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    sock.bind(path)
    return sock


class Program:
    def __init__(self, printing):
        self.printing = printing
        self.fd, self.last_error, self.inbox = None, None, b""
        self.config, self.config_stamp = knob_config.load(), knob_config.stamp()
        self.weather = Weather(self.config)
        self.stats, self.media, self.alarms, self.ringer = Stats(), Media(), Alarms(), Ringer()
        self.audio, self.notes = watch_audio(), Notifications()
        self.control = None if printing else open_control()

    def send(self, line):
        if line is None:
            return
        if self.printing:
            print(line, end="", flush=True)
        elif self.fd is not None:
            try:
                os.write(self.fd, line.encode())
            except BlockingIOError:
                pass  # the knob is not reading; the next line replaces this one
            except OSError:
                self.disconnected()

    def disconnected(self):
        os.close(self.fd)
        self.fd = None
        self.ringer.stop()
        print("knob disconnected", flush=True)

    def connect(self):
        try:
            self.fd = open_port()
            if self.fd is not None:
                self.last_error, self.inbox = None, b""
                print("knob connected", flush=True)
        except OSError as e:
            if str(e) != self.last_error:
                self.last_error = str(e)
                print(f"cannot open knob: {e}", flush=True)

    def read_knob(self):
        try:
            data = os.read(self.fd, 4096)
        except BlockingIOError:
            return
        except OSError:
            data = b""
        if not data:
            return self.disconnected()
        *lines, self.inbox = (self.inbox + data).split(b"\n")
        self.inbox = self.inbox[-100:]
        for line in map(bytes.strip, lines):
            if line == b"RING":
                self.ringer.start()
            elif line == b"STOP":
                self.ringer.stop()
            elif m := re.fullmatch(rb"BTN (\d{1,2})", line):
                self.press(int(m[1]))
            elif m := re.fullmatch(rb"MEDIA (play|next|previous)", line):
                self.media.control(m[1].decode())
                self.send(self.media.lines())
            elif m := re.fullmatch(rb"SEEK (\d{1,6})", line):
                self.media.seek(int(m[1]))

    def press(self, index):
        buttons = knob_config.buttons(self.config)
        if index >= len(buttons):
            return
        button = buttons[index]
        action = button.get("do")
        if action in knob_config.MEDIA_KEYS:
            self.send(f"K {knob_config.MEDIA_KEYS[action]}\n")
        elif action == "lock":
            run_detached("loginctl", "lock-session", os.environ.get("XDG_SESSION_ID", ""))
        elif action == "app":
            run_detached("gtk-launch", button.get("app", ""))
        elif action == "command":
            run_detached("sh", "-c", button.get("command", ""))

    def read_control(self):
        command = self.control.recv(200).decode(errors="ignore")
        m = re.fullmatch(r"timer (\d{1,5})", command)
        if m:
            self.send(f"T {int(m[1])}\n")

    def reload_config(self):
        stamp = knob_config.stamp()
        if stamp == self.config_stamp:
            return
        self.config_stamp, old = stamp, self.config
        self.config = knob_config.load()
        if any(old.get(k) != self.config.get(k) for k in ("latitude", "longitude", "units")):
            self.weather.stopped.set()
            self.weather = Weather(self.config)

    def tick(self):
        if self.fd is None and not self.printing:
            self.connect()
        self.reload_config()
        for label in self.alarms.due(self.config):
            self.send(f"A {clean(label, 60)}\n")
            self.ringer.start()
            if not self.printing:
                subprocess.Popen(["notify-send", "-a", knob_config.APP_NAME, label, "Alarm"])
        self.ringer.tick()
        self.send(f"P {knob_config.page_digits(self.config)}\n")
        self.send(f"R {int(self.config.get('usb_on_top', True))}\n")
        self.send("D " + "\t".join(clean(b.get("label", "?"), 20) for b in knob_config.buttons(self.config)) + "\n")
        self.send(self.stats.line())
        self.send(self.media.lines())
        self.send(clock_line(self.config))
        self.send(self.weather.line())
        self.send(usage_line(self.config))
        self.send(volume_line())

    def run(self):
        next_tick = time.monotonic()
        while True:
            sources = [self.audio.stdout, self.notes.proc.stdout]
            if self.control:
                sources.append(self.control)
            if self.fd is not None:
                sources.append(self.fd)
            ready, _, _ = select.select(sources, [], [], max(0, next_tick - time.monotonic()))
            if self.fd in ready:
                self.read_knob()
            if self.control in ready:
                self.read_control()
            if self.notes.proc.stdout in ready:
                lines = self.notes.read()
                if lines is None:
                    time.sleep(1)
                    self.notes = Notifications()
                elif self.config.get("notifications", True):
                    for line in lines:
                        self.send(line)
            if self.audio.stdout in ready:
                events = os.read(self.audio.stdout.fileno(), 65536)
                if not events:  # sound server went away
                    self.audio.wait()
                    time.sleep(1)
                    self.audio = watch_audio()
                elif b"on sink #" in events or b"on server" in events:
                    self.send(volume_line())
            if time.monotonic() >= next_tick:
                next_tick = time.monotonic() + INTERVAL
                self.tick()

    def close(self):
        self.ringer.stop()
        self.audio.terminate()
        self.notes.proc.terminate()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--print", action="store_true", help="print the lines instead of using the knob")
    program = Program(ap.parse_args().print)
    signal.signal(signal.SIGTERM, lambda *_: exit(0))
    try:
        program.run()
    except KeyboardInterrupt:
        pass
    finally:
        program.close()


if __name__ == "__main__":
    main()
