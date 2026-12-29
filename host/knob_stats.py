#!/usr/bin/env python3
r"""Send PC stats and the current volume to the desk knob over USB serial.

Lines sent:
  S <cpu%> <cpuTempC> <ram%> <ramUsed, tenths of GiB> <gpu%> <gpuTempC>
  Q <download bytes/s> <upload bytes/s>   (network, wired and wireless)
  V <volume%> <muted 0|1>
  M <title>\t<artist>       (playing or paused; both empty if nothing)
  J <position s, -1 unknown> <length s> <playing> <can seek> <live: 1 if the length is only how far a stream has got>
  C <time>\t<AM|PM>\t<weekday, month>\t<day>\t<city>
  HOST <this PC's name>    (once, when the knob connects)
  Z <seconds since 1970> <seconds east of UTC>   (to go on from when the PC leaves)
  W <temp>\t<sky>\t<high and low>\t<icon>\t<wind>   (empty until known)
  F <day>\t<high>\t<low>\t<chance of rain>\t<icon>, three times   (forecast)
  FH <first hour, local time as seconds since 1970>\t<feels like>\t<humidity>\t<temperature> <icon> <chance of rain>, for each hour
  N <app>\t<title>\t<text>           (a new desktop notification)
  U <5h %>\t<reset>\t<7d %>\t<reset>\t<note>   (Claude usage, for firmware before UL)
  UL <5h %> <reset> <7d %> <reset> <when reported> <now>   (Claude usage; % -1 if unknown, times in seconds since 1970)
  A <label>                         (an alarm is going off; only to older firmware, newer knobs ring their own)
  T <seconds>                       (start the timer)
  R <1 = USB port on top, 0 = at the bottom>
  P <pages in order, one character each ("0" + its number), "-" after those only in the app list>
The knob sends MEDIA play|next|previous
and SEEK <s> from the now playing page, lines that start with K for knob_claude.py (described there),, and RING and STOP when an
alarm or timer starts and stops.

Settings: see knob_config.py. Weather: open-meteo.com.
"""
import argparse
import base64
import calendar
import glob
import io
import html
import json
import signal
import socket
import os
import re
import select
import subprocess
import threading
import time
import urllib.parse
import urllib.request

import knob_config
import knob_lan
from knob_config import fetch_json

try:
    import termios  # Linux only: the Windows program (windows/knob_win.py) uses the parts of this file that do not need them
    import tty
except ImportError:
    termios = tty = None
try:
    from gi.repository import Gio, GLib
except ImportError:  # no python-gobject: everything but the song still works
    Gio = None

PORT_GLOB = os.environ.get("KNOB_USB", "/dev/serial/by-id/*Desk_Knob*")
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


class Network:
    """Bytes per second in and out, over the interfaces that are real hardware (not loopback, VPNs or containers)."""

    def __init__(self):
        self.last, self.at = self.totals(), time.monotonic()

    @staticmethod
    def totals():
        down = up = 0
        for entry in read("/proc/net/dev").splitlines()[2:]:
            name, _, rest = entry.partition(":")
            name, fields = name.strip(), rest.split()
            if len(fields) >= 9 and os.path.exists(f"/sys/class/net/{name}/device"):
                down, up = down + int(fields[0]), up + int(fields[8])
        return down, up

    def line(self):
        now, at = self.totals(), time.monotonic()
        seconds = max(at - self.at, 0.1)
        down, up = (max(0, round((n - o) / seconds)) for n, o in zip(now, self.last))
        self.last, self.at = now, at
        return f"Q {down} {up}\n"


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


def zone_line():
    now = time.time()
    return f"Z {int(now)} {time.localtime(now).tm_gmtoff}\n"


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
                       current="temperature_2m,weather_code,is_day,wind_speed_10m,wind_direction_10m,apparent_temperature,relative_humidity_2m",
                       hourly="temperature_2m,weather_code,precipitation_probability,is_day", forecast_hours=30, daily="weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max",
                       temperature_unit=units, wind_speed_unit="mph" if units == "fahrenheit" else "kmh", timezone="auto", forecast_days=4)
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
        wind = "{} {} {}".format(round(now["wind_speed_10m"]), "mph" if units == "fahrenheit" else "kph",
                                 ("N", "NE", "E", "SE", "S", "SW", "W", "NW")[round(now["wind_direction_10m"] / 45) % 8])
        hour, hours = d["hourly"], []
        for temp, code, chance, light in zip(hour["temperature_2m"], hour["weather_code"], hour["precipitation_probability"], hour["is_day"]):
            kind = ICONS.get(code, 0)
            hours.append(f"{round(temp or 0)} {kind if light else NIGHT_ICONS.get(kind, kind)} {chance or 0}")
        start = calendar.timegm(time.strptime(hour["time"][0], "%Y-%m-%dT%H:%M"))
        more = "FH {}\t{}°\t{}%\t{}\n".format(start, round(now["apparent_temperature"]), round(now["relative_humidity_2m"]), " ".join(hours))
        return more + "W {}°\t{}\tH {}°  L {}°\t{}\t{}\nF {}\n".format(
            round(now["temperature_2m"]), SKY.get(now["weather_code"], ""),
            high[0], low[0], icon, wind, "\t".join(fields))

    def line(self):
        fresh = self.lines and time.monotonic() - self.fetched < WEATHER_EXPIRES
        return self.lines if fresh else "W \t\t\t\t\nF " + "\t" * 14 + "\n"


def usage_known_line():
    """Claude limits as numbers: the knob counts down by itself and greys them when they are old. Nothing if there are none to read."""
    try:
        with open(CLAUDE_USAGE) as f:
            d = json.load(f)
        limits, fields = d.get("rateLimits") or {}, []
        for key in ("fiveHour", "sevenDay"):
            limit = limits.get(key)
            fields += [min(100, max(0, round(limit["usedPercent"]))), int(limit["resetsAt"])] if limit else [-1, 0]
        if fields[0] < 0 and fields[2] < 0:
            return None
        return "UL {} {} {} {} {} {}\n".format(*fields, int(d["capturedAt"] / 1000), int(time.time()))
    except (OSError, ValueError, KeyError, TypeError):
        return None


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
        self.calls = {}  # (who asked, which message) -> line, until it is given a number
        self.showing = {}  # number -> line, until it is dismissed or opened
        self.proc = subprocess.Popen(
            ["busctl", "--user", "--json=short", "monitor",
             "--match=type='method_call',interface='org.freedesktop.Notifications',member='Notify'",
             "--match=type='method_return',sender='org.freedesktop.Notifications'",
             "--match=type='signal',interface='org.freedesktop.Notifications',member='NotificationClosed'"],
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)

    def read(self):
        """Lines for the notifications that arrived, or None if the watcher ended."""
        data = os.read(self.proc.stdout.fileno(), 1 << 20)
        if not data:
            self.proc.wait()
            return None
        *messages, self.buffer = (self.buffer + data).split(b"\n")
        return [line for line in map(self.message, messages) if line and self.is_new(line)]

    def message(self, text):
        """The line for a new one. Also follows which are still showing."""
        try:
            m = json.loads(text)
            data = (m.get("payload") or {}).get("data") or []
            if m["type"] == "method_call":
                line = self.line(text)
                if line:
                    self.keep(self.calls, (m["sender"], m["cookie"]), line)
                return line
            if m["type"] == "method_return":
                line = self.calls.pop((m["destination"], m["reply_cookie"]), None)
                if line:
                    self.keep(self.showing, data[0], line)
            elif m.get("member") == "NotificationClosed" and data[1] != 1:  # 1: it only timed out
                self.showing.pop(data[0], None)
        except (ValueError, KeyError, TypeError, IndexError, AttributeError):
            pass
        return None

    @staticmethod
    def keep(among, key, line):
        among[key] = line
        while len(among) > 200:
            del among[next(iter(among))]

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
        return f"N {clean(app or 'Notification', 40)}\t{clean(title, 100)}\t{clean(body, 500)}\n"


class Cover:
    """The picture of what is playing, fetched in the background and made small enough for the knob."""

    MAX, BYTES = 128, 4_000_000

    def __init__(self):
        self.key, self.data = None, None  # data: (width, height, pixels) once ready, or b"" for no picture
        self.lock = threading.Lock()

    def want(self, key, url):
        """Start fetching if this is a new picture; the result is in .data when it is ready."""
        with self.lock:
            if key == self.key:
                return
            self.key, self.data = key, (None if url else b"")
        if url:
            threading.Thread(target=self.load, args=(key, url), daemon=True).start()

    def load(self, key, url):
        result = b""
        try:
            result = self.convert(self.read(url))
        except Exception as e:  # a bad picture is only no picture
            print(f"cover: {e}", flush=True)
        with self.lock:
            if self.key == key:
                self.data = result

    def read(self, url):
        parts = urllib.parse.urlparse(url)
        if parts.scheme == "file":
            with open(urllib.parse.unquote(parts.path), "rb") as f:
                return f.read(self.BYTES)
        if parts.scheme in ("http", "https"):
            with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "desk-knob"}), timeout=4) as r:
                return r.read(self.BYTES)
        raise ValueError(f"cannot read {parts.scheme or 'that'} pictures")

    def convert(self, raw):
        from PIL import Image
        im = Image.open(io.BytesIO(raw)).convert("RGB")
        im.thumbnail((self.MAX, self.MAX), Image.LANCZOS)  # keeps the shape
        w, h = im.size
        out = bytearray()
        for r, g, b in im.getdata():
            p = (r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3
            out += bytes((p & 0xFF, p >> 8))  # low byte first
        return w, h, bytes(out)

    def lines(self):
        """The lines that send it, or None while it is still being fetched."""
        with self.lock:
            data = self.data
        if data is None:
            return None
        if not data:
            return ["G 0 0\n"]
        w, h, pixels = data
        text = base64.b64encode(pixels).decode()
        return [f"G {w} {h}\n"] + [f"D {text[i:i + 240]}\n" for i in range(0, len(text), 240)]


class Media:
    """What is playing or paused, from any player that supports MPRIS."""

    IFACE, PATH = "org.mpris.MediaPlayer2.Player", "/org/mpris/MediaPlayer2"

    def __init__(self):
        self.bus = Gio.bus_get_sync(Gio.BusType.SESSION) if Gio else None
        self.player, self.track, self.position = None, None, 0
        self.live_key, self.live_edge, self.live_seen = None, 0, 0.0
        self.cover = Cover()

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
            self.cover.want(None, None)
            return "M \t\nJ -1 0 0 0 0\n"
        self.player, p = found
        meta = p["Metadata"]
        self.track = meta.get("mpris:trackid")
        self.position = p.get("Position", -1)
        length = max(int(meta.get("mpris:length", 0)), 0)
        at = self.position // 1_000_000 if self.position >= 0 else -1
        live = 0
        if length > 2 * 86_400_000_000:  # browsers say 2^63 - 1 for a stream with no length
            length = 0
            if p.get("CanSeek") and at >= 0:
                # A stream you can still go back in has no length, only how far it has got. That is not told, so it is worked out:
                # where it was when first seen, and then it moves on in real time, or the position if that is further.
                key = (self.player, self.track)
                if key != self.live_key:
                    self.live_key, self.live_edge, self.live_seen = key, at, time.monotonic()
                edge = max(self.live_edge + int(time.monotonic() - self.live_seen), at)
                length, live = edge * 1_000_000, 1
        title, artist = meta["xesam:title"], ", ".join(meta.get("xesam:artist") or [])
        url = meta.get("mpris:artUrl")
        self.cover.want((title, artist, url), url)
        return (f"M {clean(title, 120)}\t{clean(artist, 120)}\n"
                f"J {at} {length // 1_000_000} {int(p['PlaybackStatus'] == 'Playing')} {int(bool(p.get('CanSeek')))} {live}\n")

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


def open_control():
    """Socket on which the settings app sends commands such as "timer 300"."""
    path = knob_config.SOCKET
    if os.path.exists(path):
        os.unlink(path)
    sock = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    sock.bind(path)
    return sock


class Memos:
    """The voice memos on the knob's card, for the settings app: it asks (memo-list, memo-get NAME, memo-del NAME) and the answers
    appear in knob_config.CACHE: memos.json (the list), memos/NAME.wav (a fetched one; NAME.wav.failed if it could not be)."""
    NAME = r"[A-Za-z0-9._-]{1,40}"

    def __init__(self, send):
        self.send, self.found, self.part, self.want = send, [], None, None
        self.folder = os.path.join(knob_config.CACHE, "memos")
        os.makedirs(self.folder, exist_ok=True)

    def command(self, text):
        """Handle a command from the settings app; False if it is not about memos."""
        if text == "memo-list":
            self.send("ML\n")
        elif m := re.fullmatch(rf"memo-get ({self.NAME})", text):
            self.send(f"MG {m[1]}\n")
            self.want = m[1]
            for ending in ("", ".failed"):
                try:
                    os.unlink(os.path.join(self.folder, m[1] + ending))
                except OSError:
                    pass
        elif m := re.fullmatch(rf"memo-del ({self.NAME})", text):
            self.send(f"MX {m[1]}\n")
        else:
            return False
        return True

    def abandon(self):
        if self.part:
            self.part.close()
            self.part = None

    def line(self, line):
        """Handle a line from the knob; False if it is not about memos."""
        text = line.decode(errors="ignore")
        if text.startswith("MD ") and self.part:
            try:
                self.part.write(base64.b64decode(text[3:]))
            except (ValueError, OSError):
                self.abandon()
        elif m := re.fullmatch(rf"ML: ({self.NAME}) (\d+)", text):
            self.found.append({"name": m[1], "size": int(m[2])})
        elif text == "ML: end":
            tmp = os.path.join(knob_config.CACHE, "memos.json.part")
            with open(tmp, "w") as f:
                json.dump({"memos": sorted(self.found, key=lambda x: x["name"], reverse=True)}, f)
            os.replace(tmp, os.path.join(knob_config.CACHE, "memos.json"))
            self.found = []
        elif m := re.fullmatch(rf"MG: ({self.NAME}) (\d+)", text):
            self.abandon()
            self.part = open(os.path.join(self.folder, m[1] + ".part"), "wb")
        elif text == "MG: end" and self.part:
            path = self.part.name
            self.abandon()
            os.replace(path, path[:-5])
        elif text.startswith("MG: no"):
            if self.want:
                open(os.path.join(self.folder, self.want + ".failed"), "w").close()
        elif text.startswith("MX: ok"):
            self.send("ML\n")  # the list changed
        elif not text.startswith("MX:"):
            return False
        return True


class Claude:
    """Passes the lines about Claude between the knob and knob_claude.py, if that runs."""
    PATH = os.environ.get("KNOB_CLAUDE_SOCKET", os.path.join(os.environ.get("XDG_RUNTIME_DIR", "/tmp"), "desk-knob-claude.sock"))

    def __init__(self, send):
        self.send, self.sock, self.inbox, self.tried = send, None, b"", 0

    def connect(self):
        if self.sock or time.monotonic() - self.tried < 3 or not hasattr(socket, "AF_UNIX") or not os.path.exists(self.PATH):
            return
        self.tried = time.monotonic()
        try:
            self.sock = socket.socket(socket.AF_UNIX)
            self.sock.settimeout(2)
            self.sock.connect(self.PATH)
            self.sock.sendall(b"LINK\nKH\n")
            with socket.socket(socket.AF_UNIX) as s:  # what the knob needs to reach it over Tailscale
                s.settimeout(6)
                s.connect(self.PATH)
                s.sendall(b"KEY\n")
                line = s.makefile().readline()
            if line.startswith("KK 1"):
                self.send(line)
        except OSError:
            self.close()

    def close(self):
        if self.sock:
            self.sock.close()
        self.sock, self.inbox = None, b""

    def line(self, line):
        """Handle a line from the knob; False if it is not about Claude."""
        if not re.match(rb"K[A-Z]( |$)", line):
            return False
        if self.sock:
            try:
                self.sock.sendall(line + b"\n")
            except OSError:
                self.close()
        return True

    def read(self):
        try:
            data = self.sock.recv(65536)
        except OSError:
            data = b""
        if not data:
            self.close()
            return self.send("KZ\n")  # it is gone
        *lines, self.inbox = (self.inbox + data).split(b"\n")
        for line in lines:
            self.send(line.decode(errors="ignore") + "\n")


class Device:
    """The knob's own settings, Wi-Fi and Bluetooth, as it reports them. The settings app asks ("device", "set NAME<tab>VALUE") and reads
    the answer from knob_config.DEVICE."""
    NAMES = "time24|fahrenheit|usbtop|usage|volume|notify|btfirst|links|place|wifi|scan|bt|pairing|btphone|unbond|sleep|dim|alarmdel|alarm"

    def __init__(self, send):
        self.send = send
        self.state = {"connected": False, "settings": {}, "wifi": {}, "bluetooth": {}, "networks": [], "scans": 0, "alarms": []}
        self.coming, self.chosen, self.found, self.migrated = None, {}, [], False
        self.write()

    def write(self):
        os.makedirs(knob_config.CACHE, exist_ok=True)
        tmp = knob_config.DEVICE + ".part"
        with open(os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w") as f:
            json.dump(self.state, f)
        os.replace(tmp, knob_config.DEVICE)

    def connected(self, up, wireless=False):
        self.migrated = False
        self.state["connected"], self.state["wireless"] = up, wireless
        if up:
            self.send(f"HOST {knob_lan.name()}\n")
            self.send("CFG?\n")
        else:
            self.write()

    def command(self, text):
        """Handle a command from the settings app; False if it is not one of these."""
        if text == "device":
            self.send("CFG?\n")
        elif m := re.fullmatch(rf"set ({self.NAMES})\t([^\t\r\n]{{0,63}})", text):
            self.send(f"SET {m[1]}\t{m[2]}\n")
        else:
            return False
        return True

    def line(self, line):
        """Handle a line from the knob; False if it is not about these."""
        text = line.decode(errors="replace")
        if text.startswith("NET "):
            if m := re.fullmatch(r"NET (\d) (\d)\t(.+)", text):
                self.found.append({"name": m[3], "bars": int(m[1]), "locked": m[2] == "1"})
            elif text == "NET end":
                self.state.update(networks=self.found, scans=self.state["scans"] + 1)
                self.found = []
                self.write()
            return True
        if not text.startswith("CFG "):
            return False
        if text == "CFG end":
            if self.coming and self.coming != {k: self.state[k] for k in self.coming} or not self.migrated:
                self.state.update(self.coming or {})
                self.write()
            self.coming = None
            self.move_alarms()
            self.migrate()
            return True
        if self.coming is None:
            self.coming, self.chosen = {"settings": {}, "wifi": {}, "bluetooth": {"devices": []}, "alarms": []}, {}
        name, *fields = text[4:].split("\t")
        fields += ["", ""]
        flags = fields[0].split(" ")
        if name == "wifi" and len(flags) == 2:
            self.coming["wifi"] = {"on": flags[0] == "1", "state": int(flags[1]), "name": fields[1]}
        elif name == "bt" and len(flags) == 3:
            self.coming["bluetooth"].update(on=flags[0] == "1", phone=flags[1] == "1", pairing=int(flags[2]), peer=fields[1])
        elif name == "bond" and len(flags) == 2:
            self.coming["bluetooth"]["devices"].append({"address": flags[0], "connected": flags[1] == "1", "name": fields[1]})
        elif name == "alarm" and len(flags) == 4:
            self.coming["alarms"].append({"id": int(flags[0]), "time": flags[1], "enabled": flags[2] == "1", "days": [d for d in range(7) if int(flags[3]) >> d & 1], "label": fields[1]})
        else:
            self.coming["settings"][name], self.chosen[name] = fields[0], fields[1] == "1"
        return True

    def move_alarms(self):
        """The alarms an older version saved on this PC go to a knob that keeps them itself. One leaves the file once the knob has it."""
        if "alarms" not in self.state["settings"]:
            return
        mine = knob_config.load().get("alarms") or []
        if not mine:
            return
        same = lambda a: knob_config.alarm_value({**a, "id": 0, "enabled": True})  # noqa: E731
        there = {same(a) for a in self.state["alarms"]}
        moved = [a for a in mine if same(a) in there]
        if moved:
            knob_config.change(lambda c: c.update(alarms=[a for a in c.get("alarms", []) if a not in moved]))
        if not self.migrated:
            for a in [a for a in mine if a not in moved][:knob_config.MOST_ALARMS - len(there)]:
                self.send(f"SET alarm\t{knob_config.alarm_value({**a, 'id': 0})}\n")

    def migrate(self):
        """Give a knob that never had a setting chosen the one an older version saved on this PC."""
        if self.migrated:
            return
        self.migrated = True
        for name, value in knob_config.legacy_settings(knob_config.load()).items():
            if not self.chosen.get(name, True):
                self.send(f"SET {name}\t{value}\n")


class Program:
    def __init__(self, printing):
        self.printing = printing
        self.fd, self.last_error, self.inbox = None, None, b""
        self.wireless = False  # the knob is reached over the network, not USB
        self.config, self.config_stamp = knob_config.load(), knob_config.stamp()
        self.weather = Weather(self.config)
        self.stats, self.network, self.media, self.alarms, self.ringer = Stats(), Network(), Media(), Alarms(), Ringer()
        self.audio, self.notes = watch_audio(), Notifications()
        self.cover_sent = None  # which picture the knob has
        self.control = None if printing else open_control()
        self.lan = knob_lan.Lan(lambda: self.config.get("wireless", True)) if not printing and knob_lan.available() else None
        self.given = set()  # the numbers of the notifications that the knob has
        self.paused_until = 0  # the setup window has the knob's port until then
        self.memos, self.device, self.claude = Memos(self.send), Device(self.send), Claude(self.send_whole)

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

    def send_whole(self, line):
        """Send a line that must arrive: waits for the knob to read, up to two seconds."""
        data, until = line.encode(), time.monotonic() + 2
        while data and self.fd is not None and time.monotonic() < until:
            try:
                data = data[os.write(self.fd, data):]
            except BlockingIOError:
                select.select([], [self.fd], [], 0.1)
            except OSError:
                return self.disconnected()

    def send_cover(self):
        """Send the cover once per track (and again after the knob reconnects), a few lines at a time so its buffer keeps up."""
        key, lines = self.media.cover.key, self.media.cover.lines()
        if lines is None or key == self.cover_sent or (self.fd is None and not self.printing):
            return
        self.cover_sent = key
        if self.printing:
            return print(f"(cover: {len(lines) - 1} lines)", flush=True)
        for i, line in enumerate(lines):
            data = line.encode()
            while data and self.fd is not None:
                try:
                    data = data[os.write(self.fd, data):]
                except BlockingIOError:
                    select.select([], [self.fd], [], 0.1)
                except OSError:
                    return self.disconnected()
            if i % 8 == 7:
                time.sleep(0.02)

    def disconnected(self):
        self.memos.abandon()
        self.claude.close()
        os.close(self.fd)
        self.fd = None
        self.cover_sent = None
        self.ringer.stop()
        self.device.connected(False)
        print("knob disconnected", flush=True)

    def connect(self):
        try:
            self.fd = open_port()
            if self.fd is not None:
                self.last_error, self.inbox, self.cover_sent = None, b"", None
                print("knob connected", flush=True)
                self.wireless = False
                self.device.connected(True)
                self.hand_over()
                if self.lan:
                    self.send(self.lan.pairing_line())  # only ever over USB
        except OSError as e:
            if str(e) != self.last_error:
                self.last_error = str(e)
                print(f"cannot open knob: {e}", flush=True)

    def connect_wireless(self):
        fd = self.lan.take() if self.lan else None
        if fd is None:
            return
        if self.fd is not None and not self.wireless and not self.wifi_first():
            return os.close(fd)  # the one on USB goes first
        if self.fd is not None:
            self.disconnected()
        os.set_blocking(fd, False)
        self.fd, self.wireless, self.inbox, self.cover_sent = fd, True, b"", None
        print("knob connected over the network", flush=True)
        self.device.connected(True, wireless=True)
        self.hand_over()

    def hand_over(self):
        """The notifications that show here now and that the knob does not have: it was away, or asleep."""
        for number, line in list(self.notes.showing.items())[-20:]:
            if number not in self.given and self.config.get("notifications", True):
                self.send_whole(line)
        if self.fd is not None:
            self.given = set(self.notes.showing)

    def wifi_first(self):
        """Whether the knob wants Wi-Fi even with the cable in."""
        order = str(self.device.state["settings"].get("links") or "").split()
        return "wifi" in order and "usb" in order and order.index("wifi") < order.index("usb")

    KEYS = {"cd": "play", "b5": "next", "b6": "previous"}

    def key(self, usage):
        """A key that the knob presses itself when it is on USB."""
        if usage in self.KEYS:
            self.media.control(self.KEYS[usage])
        elif usage in ("e9", "ea"):
            subprocess.run(["wpctl", "set-volume", "-l", "1.0", "@DEFAULT_AUDIO_SINK@", f"{knob_config.volume_step()}%" + ("+" if usage == "e9" else "-")], timeout=2)
            self.send(volume_line())
        elif usage == "e2":
            subprocess.run(["wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", "toggle"], timeout=2)
            self.send(volume_line())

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
        self.inbox = self.inbox[-1000:]
        for line in map(bytes.strip, lines):
            if self.claude.line(line) or self.memos.line(line) or self.device.line(line):
                pass
            elif m := re.fullmatch(rb"KEY ([0-9a-f]{1,3})", line):
                self.key(m[1].decode())
            elif m := re.fullmatch(rb"ALARM (.+)", line):
                subprocess.Popen(["notify-send", "-a", knob_config.APP_NAME, m[1].decode(errors="replace"), "On the desk knob"])
            elif line == b"SLEEP":  # it turns its radio off: gone until it comes back
                return self.disconnected()
            elif line == b"RING":
                self.ringer.start()
            elif line == b"STOP":
                self.ringer.stop()
            elif m := re.fullmatch(rb"MEDIA (play|next|previous)", line):
                self.media.control(m[1].decode())
                self.send(self.media.lines())
            elif m := re.fullmatch(rb"SEEK (\d{1,6})", line):
                self.media.seek(int(m[1]))

    def read_control(self):
        command = self.control.recv(200).decode(errors="ignore")
        if self.memos.command(command) or self.device.command(command):
            return
        if m := re.fullmatch(r"pause (\d{1,2})", command):  # seconds; 0: carry on
            self.paused_until = time.monotonic() + int(m[1])
            if int(m[1]) and self.fd is not None and not self.wireless:
                self.disconnected()
            return
        m = re.fullmatch(r"timer (\d{1,5})", command)
        if m:
            self.send(f"T {int(m[1])}\n")
        m = re.fullmatch(r"wifi ([^\t\r\n]{1,32})\t([^\t\r\n]{0,63})", command)  # the network and password go straight to the knob, which keeps them
        if m:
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
        if self.wireless and self.fd is not None and ((glob.glob(PORT_GLOB) and time.monotonic() >= self.paused_until and not self.wifi_first()) or not self.config.get("wireless", True)):
            self.disconnected()  # the cable goes first, or it was turned off
        if self.fd is None and not self.printing and time.monotonic() >= self.paused_until:
            self.connect()
        self.connect_wireless()
        if self.fd is not None:
            self.claude.connect()
        self.reload_config()
        for label in self.alarms.due(self.config):
            self.send(f"A {clean(label, 60)}\n")
            self.ringer.start()
            if not self.printing:
                subprocess.Popen(["notify-send", "-a", knob_config.APP_NAME, label, "Alarm"])
        self.ringer.tick()
        self.send(self.stats.line())
        self.send(self.network.line())
        self.send(self.media.lines())
        self.send_cover()
        self.send(clock_line(self.config))
        self.send(zone_line())
        self.send(self.weather.line())
        self.send(usage_line(self.config))
        self.send(usage_known_line())
        self.send(volume_line())

    def run(self):
        next_tick = time.monotonic()
        while True:
            sources = [self.audio.stdout, self.notes.proc.stdout]
            if self.control:
                sources.append(self.control)
            if self.fd is not None:
                sources.append(self.fd)
            if self.claude.sock:
                sources.append(self.claude.sock)
            ready, _, _ = select.select(sources, [], [], max(0, next_tick - time.monotonic()))
            if self.fd in ready:
                self.read_knob()
            if self.claude.sock and self.claude.sock in ready:
                self.claude.read()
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
                if self.fd is not None:
                    self.given = set(self.notes.showing)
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
