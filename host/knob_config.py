"""Settings shared by the PC program and the settings app.

~/.config/desk-knob.json:
  latitude, longitude, place   where the weather is for
  units                        "fahrenheit" or "celsius"
  clock                        12 or 24
  notifications                show desktop notifications
  hidden_pages                 names from PAGES
  launcher_only_pages          names from PAGES: in the app list, not in the swipe order
  usb_on_top                   which way up the knob sits (default true)
  page_order                   names from PAGES, in swipe order
  alarms                       [{time: "07:30", label, days: [0-6, Monday = 0], enabled}];
                               no days = rings once
  buttons                      the controller page: [{label, do, app | command}], see ACTIONS
"""
import json
import os
import tempfile
import urllib.parse
import urllib.request

APP_NAME = "Desk Knob"
CONFIG = os.path.expanduser("~/.config/desk-knob.json")
SOCKET = os.path.join(os.environ.get("XDG_RUNTIME_DIR", "/tmp"), "desk-knob.sock")
PAGES = ["volume", "stats", "clock", "claude", "timer", "notifications", "scroll", "controller", "games", "media", "dice"]  # numbered as Page in src/ui.h
# ("volume" is the home page, "clock" the forecast: names kept so saved settings stay valid)


# What a controller button can do. The media ones are sent back to the knob, which
# presses the media key (its USB code).
ACTIONS = {"play": "Play / pause", "next": "Next track", "previous": "Previous track", "lock": "Lock screen",
           "app": "Open an app", "command": "Run a command"}
MEDIA_KEYS = {"play": "CD", "next": "B5", "previous": "B6"}
DEFAULT_BUTTONS = [{"label": ACTIONS[a], "do": a} for a in ("play", "next", "previous", "lock")]
MAX_BUTTONS = 12


def buttons(config):
    return config.get("buttons", DEFAULT_BUTTONS)[:MAX_BUTTONS]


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


def page_order(config):
    """All pages in swipe order; ones the saved order does not know go last."""
    saved = [p for p in dict.fromkeys(config.get("page_order", [])) if p in PAGES]
    return saved + [p for p in PAGES if p not in saved]


def page_digits(config):
    """The pages as the knob takes them: one character each ("0" + its number), in order, "-" after the app-list-only ones."""
    shown = [(p, page_place(config, p)) for p in page_order(config)]
    return "".join(chr(48 + PAGES.index(p)) + ("-" if place == "list" else "") for p, place in shown if place != "hidden")


def page_place(config, page):
    """Where a page can be reached: "swipe" (and the app list), "list" only, or "hidden"."""
    if page in config.get("hidden_pages", []):
        return "hidden"
    return "list" if page in config.get("launcher_only_pages", []) else "swipe"


def set_page_place(config, page, place):
    for key, value in (("hidden_pages", "hidden"), ("launcher_only_pages", "list")):
        config[key] = [p for p in config.get(key, []) if p != page] + ([page] if place == value else [])


def fetch_json(host, path, **query):
    with urllib.request.urlopen(f"https://{host}{path}?{urllib.parse.urlencode(query)}", timeout=10) as r:
        return json.load(r)


def find_places(name):
    """[(description, latitude, longitude)] for a place name."""
    found = fetch_json("geocoding-api.open-meteo.com", "/v1/search", name=name, count=5).get("results") or []
    # Two decimals (about 1 km) is all a forecast needs.
    return [(", ".join(filter(None, (p["name"], p.get("admin1"), p.get("country")))),
             round(p["latitude"], 2), round(p["longitude"], 2)) for p in found]
