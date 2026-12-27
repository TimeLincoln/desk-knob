"""Settings shared by the PC program and the settings app.

The knob holds the settings; the PC only reads them from it and asks it to change them (docs/settings.md). The program keeps the last
report in CACHE/device.json for the settings app: {connected, settings, wifi, bluetooth, networks, scans}.

~/.config/desk-knob.json (on Windows %APPDATA%\\desk-knob.json) holds what only the PC uses:
  alarms                       [{time: "07:30", label, days: [0-6, Monday = 0], enabled}];
                               no days = rings once
  assistant                    the coding agent on the knob: an id from ASSISTANTS below, or "none"
  wireless                     false: do not answer a knob on the network, only one on USB
Older versions kept clock, units, place, latitude, longitude, notifications and usb_on_top there too. They are given to a knob that
never had its own, once, and used with a knob whose firmware does not report its settings.
"""
import functools
import subprocess
import json
import os
import shutil
import tempfile
import urllib.parse
import urllib.request

APP_NAME = "Desk Knob"
if os.name == "nt":  # Windows: the settings are in %APPDATA%, and the settings window reaches the program on a local port
    CONFIG = os.path.join(os.environ.get("APPDATA", os.path.expanduser("~")), "desk-knob.json")
    SOCKET = None
    CACHE = os.path.join(os.environ.get("LOCALAPPDATA", os.path.expanduser("~")), "desk-knob", "cache")
else:
    CONFIG = os.path.expanduser("~/.config/desk-knob.json")
    SOCKET = os.path.join(os.environ.get("XDG_RUNTIME_DIR", "/tmp"), "desk-knob.sock")
    CACHE = os.path.expanduser("~/.cache/desk-knob")
DEVICE = os.path.join(CACHE, "device.json")
CONTROL_PORT = 47731  # Windows only, on 127.0.0.1
ASSISTANTS = (("claude", "Claude", "claude"),)  # id, name, program


def assistant_program(key):
    """Where the program of an assistant is, if it is installed (a service's PATH may lack ~/.local/bin)."""
    program = next((p for k, _, p in ASSISTANTS if k == key), None)
    return program and shutil.which(program, path=os.path.expanduser("~/.local/bin") + os.pathsep + os.environ.get("PATH", os.defpath))


def load():
    try:
        with open(CONFIG) as f:
            return json.load(f)
    except FileNotFoundError:
        return {}
    except (OSError, ValueError) as e:
        print(f"cannot read {CONFIG}: {e}", flush=True)
        return {}


def stamp():
    try:
        return os.stat(CONFIG).st_mtime_ns
    except OSError:
        return 0


def change(edit):
    """Apply edit(config) to the file as it is now, so the app and the program keep each other's changes."""
    config = load()
    edit(config)
    os.makedirs(os.path.dirname(CONFIG), exist_ok=True)
    fd, tmp = tempfile.mkstemp(dir=os.path.dirname(CONFIG))
    with os.fdopen(fd, "w") as f:
        json.dump(config, f, indent=2)
    os.replace(tmp, CONFIG)
    return config


def device():
    """The knob's last report, or what stands for none."""
    try:
        with open(DEVICE) as f:
            return json.load(f)
    except (OSError, ValueError):
        return {"connected": False, "settings": {}}


def with_device(config, settings):
    """The PC's settings with the knob's own over them, under the names the program uses."""
    if not settings:
        return config
    c = {k: v for k, v in config.items() if k not in ("place", "latitude", "longitude")}
    c["clock"] = 24 if settings.get("time24") == "1" else 12
    c["units"] = "celsius" if settings.get("fahrenheit") == "0" else "fahrenheit"
    c["notifications"] = settings.get("notify") != "0"
    c["usb_on_top"] = settings.get("usbtop") != "0"
    place = settings.get("place", "").split(" ", 2)
    if len(place) == 3:
        try:
            c.update(latitude=float(place[0]), longitude=float(place[1]), place=place[2])
        except ValueError:
            pass
    return c


def place_value(name, latitude, longitude):
    """A place as the knob keeps it (it has room for 63 bytes, the name for 31)."""
    return f"{latitude:.2f} {longitude:.2f} " + " ".join(name.split(",")[0].split()).encode()[:31].decode(errors="ignore")


WAITS = [(30, "30 seconds"), (60, "1 minute"), (120, "2 minutes"), (300, "5 minutes"), (600, "10 minutes"), (1800, "30 minutes"), (0, "Never")]  # of no use before the knob dims its screen, or sleeps, on battery


def wait_choice(settings, name):
    """Which of WAITS the knob has, for "dim" or "sleep"."""
    return next((i for i, (seconds, _) in enumerate(WAITS) if str(seconds) == settings.get(name)), 1 if name == "dim" else 3)


MOST_ALARMS = 12  # that a knob has room for


def alarm_value(alarm):
    """An alarm as the knob takes it: "<id> <time> <on> <days> <label>", with id 0 to add it."""
    label = " ".join((alarm.get("label") or "").split()).encode()[:42].decode(errors="ignore")
    return f"{alarm.get('id', 0)} {alarm['time']} {int(bool(alarm.get('enabled')))} {sum(1 << d for d in alarm.get('days') or [])} {label}".rstrip()


def alarms(config, device):
    """The alarms: the knob's own, or with older firmware (which leaves them to the PC) those saved here."""
    return device.get("alarms") or [] if "alarms" in (device.get("settings") or {}) else config.get("alarms", [])


def legacy_settings(config):
    """What an older version saved on the PC, under the knob's names."""
    old = {}
    if "clock" in config:
        old["time24"] = str(int(config["clock"] == 24))
    if "units" in config:
        old["fahrenheit"] = str(int(config["units"] != "celsius"))
    if "notifications" in config:
        old["notify"] = str(int(bool(config["notifications"])))
    if config.get("place") and "latitude" in config and "longitude" in config:
        old["place"] = place_value(config["place"], config["latitude"], config["longitude"])
    return old


def fetch_json(host, path, **query):
    with urllib.request.urlopen(f"https://{host}{path}?{urllib.parse.urlencode(query)}", timeout=10) as r:
        return json.load(r)


def find_places(name):
    """[(description, latitude, longitude)] for a place name."""
    found = fetch_json("geocoding-api.open-meteo.com", "/v1/search", name=name, count=5).get("results") or []
    # Two decimals (about 1 km) is all a forecast needs.
    return [(", ".join(filter(None, (p["name"], p.get("admin1"), p.get("country")))),
             round(p["latitude"], 2), round(p["longitude"], 2)) for p in found]


@functools.cache
def volume_step():
    """How much a volume key changes the volume here, in percent: the desktop's own setting, if it has one."""
    try:
        out = subprocess.run(["gsettings", "get", "org.gnome.settings-daemon.plugins.media-keys", "volume-step"], capture_output=True, text=True, timeout=2).stdout
        return min(20, max(1, int(out)))
    except (OSError, ValueError, subprocess.SubprocessError):
        return 5
