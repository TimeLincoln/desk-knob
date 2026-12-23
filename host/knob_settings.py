#!/usr/bin/env python3
"""Settings window for the desk knob. Changes are saved, and used, straight away."""
import os
import re
import shutil
import socket
import subprocess
import threading
import time
import json
import datetime

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Adw", "1")
from gi.repository import Adw, Gio, GLib, Gtk  # noqa: E402

import knob_config  # noqa: E402
import knob_update  # noqa: E402
from knob_version import VERSION  # noqa: E402

DAYS = ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"]
PLACES = {"swipe": "Swipe and app list", "list": "App list only", "hidden": "Hidden"}
PAGE_TITLES = {"volume": "Clock, weather and volume", "stats": "PC stats",
               "claude": "Claude usage", "scroll": "Scroll wheel",
               "media": "Now playing", "dice": "Dice"}


def days_text(days):
    if not days:
        return "Once"
    if len(days) == 7:
        return "Every day"
    return {(0, 1, 2, 3, 4): "Weekdays", (5, 6): "Weekends"}.get(tuple(sorted(days))) or \
        ", ".join(DAYS[d] for d in sorted(days))


class Window(Adw.PreferencesWindow):
    def __init__(self, app):
        super().__init__(application=app, title="Desk Knob", default_width=560, default_height=720,
                         search_enabled=False)
        self.config = knob_config.load()
        self.alarm_rows = []

        clocks = Adw.PreferencesPage(title="Alarms & timer", icon_name="alarm-symbolic")
        clocks.add(self.timer_group())
        self.alarms = Adw.PreferencesGroup(title="Alarms", description="The PC has to be on and awake for an alarm to ring.")
        add = Gtk.Button(icon_name="list-add-symbolic", tooltip_text="Add alarm", css_classes=["flat"])
        add.connect("clicked", lambda _: self.edit_alarm(None))
        self.alarms.set_header_suffix(add)
        clocks.add(self.alarms)
        self.show_alarms()
        self.add(clocks)

        self.memo_rows = []
        self.add(self.memos_page())

        display = Adw.PreferencesPage(title="Display", icon_name="video-display-symbolic")
        display.add(self.wifi_group())
        display.add(self.weather_group())
        display.add(self.pages_group())
        display.add(self.notifications_group())
        display.add(self.screen_group())
        self.add(display)

        self.display = display

        self.add(self.updates_page())

    def save(self, edit):
        self.config = knob_config.change(edit)

    # Voice memos, recorded on the knob: the PC program fetches one from the card when it is wanted
    def memos_page(self):
        page = Adw.PreferencesPage(title="Voice memos", icon_name="audio-input-microphone-symbolic")
        self.memos = Adw.PreferencesGroup(title="Voice memos", description="Recorded on the knob by holding the screen. They stay on its card until you delete them here.")
        refresh = Gtk.Button(icon_name="view-refresh-symbolic", tooltip_text="Refresh", css_classes=["flat"])
        refresh.connect("clicked", lambda _: self.refresh_memos())
        self.memos.set_header_suffix(refresh)
        page.add(self.memos)
        self.memo_list = []
        self.refresh_memos()
        return page

    def ask_memos(self, command):
        """Send a memo command to the PC program; False if it is not running."""
        try:
            with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as s:
                s.sendto(command.encode(), knob_config.SOCKET)
            return True
        except OSError:
            self.toast("The knob program is not running")
            return False

    def wait_for(self, ready, done, seconds=10):
        """Check every quarter second until ready() gives something, then done(it); done(None) after the time."""
        end = time.monotonic() + seconds

        def check():
            found = ready()
            if found or time.monotonic() > end:
                done(found)
                return False
            return True
        GLib.timeout_add(250, check)

    def refresh_memos(self):
        listing = os.path.join(knob_config.CACHE, "memos.json")
        since = time.time()
        if not self.ask_memos("memo-list"):
            return self.show_memos(None)

        def ready():
            try:
                if os.stat(listing).st_mtime >= since:
                    with open(listing) as f:
                        return json.load(f)["memos"] or [None]
            except (OSError, ValueError, KeyError):
                pass

        self.wait_for(ready, lambda found: self.show_memos(None if found is None else [m for m in found if m]))

    def memo_title(self, name):
        m = re.fullmatch(r"(\d{4})-(\d\d)-(\d\d)_(\d\d)-(\d\d)-(\d\d)\.wav", name)
        if not m:
            return name
        when = datetime.datetime(*map(int, m.groups()))
        clock = when.strftime("%H:%M") if self.config.get("clock", 12) == 24 else when.strftime("%I:%M %p").lstrip("0")
        return f"{when.strftime('%a %b')} {when.day}, {when.year} · {clock}"

    def show_memos(self, memos):
        for row in self.memo_rows:
            self.memos.remove(row)
        self.memo_rows = []
        for memo in memos or []:
            seconds = max(0, memo["size"] - 44) // 32000
            row = Adw.ActionRow(title=self.memo_title(memo["name"]), subtitle=f"{seconds // 60}:{seconds % 60:02} · {memo['size'] // 1024} KB")
            for icon, tip, action in (("media-playback-start-symbolic", "Play", self.play_memo),
                                      ("document-save-symbolic", "Save as", self.save_memo),
                                      ("user-trash-symbolic", "Delete", self.delete_memo)):
                button = Gtk.Button(icon_name=icon, tooltip_text=tip, valign=Gtk.Align.CENTER, css_classes=["flat"])
                button.connect("clicked", lambda _, m=memo, a=action: a(m))
                row.add_suffix(button)
            self.memos.add(row)
            self.memo_rows.append(row)
        if not self.memo_rows:
            row = Adw.ActionRow(title="No memos" if memos is not None else "Can't reach the knob", css_classes=["dim-label"])
            self.memos.add(row)
            self.memo_rows.append(row)

    def fetch_memo(self, memo, done):
        """Bring the memo to the PC (if it is not here already) and call done(path)."""
        path = os.path.join(knob_config.CACHE, "memos", memo["name"])
        if os.path.exists(path) and os.path.getsize(path) == memo["size"]:
            return done(path)
        if not self.ask_memos(f"memo-get {memo['name']}"):
            return
        self.toast("Getting it from the knob")

        def ready():
            if os.path.exists(path + ".failed"):
                return "failed"
            return path if os.path.exists(path) else None

        def arrived(found):
            if found == "failed" or not found:
                self.toast("The knob would not send it")
            else:
                done(found)
        self.wait_for(ready, arrived, seconds=180)

    def play_memo(self, memo):
        self.fetch_memo(memo, lambda path: Gio.AppInfo.launch_default_for_uri(Gio.File.new_for_path(path).get_uri(), None))

    def save_memo(self, memo):
        def chosen(dialog, result):
            try:
                target = dialog.save_finish(result).get_path()
            except GLib.Error:
                return
            self.fetch_memo(memo, lambda path: (shutil.copyfile(path, target), self.toast("Saved")))
        dialog = Gtk.FileDialog(initial_name=memo["name"])
        dialog.save(self, None, chosen)

    def delete_memo(self, memo):
        dialog = Adw.AlertDialog(heading="Delete this memo?", body=f"{self.memo_title(memo['name'])} will be removed from the knob's card.")
        dialog.add_response("cancel", "Cancel")
        dialog.add_response("delete", "Delete")
        dialog.set_response_appearance("delete", Adw.ResponseAppearance.DESTRUCTIVE)

        def answered(_, response):
            if response != "delete":
                return
            listing = os.path.join(knob_config.CACHE, "memos.json")
            since = time.time()
            if self.ask_memos(f"memo-del {memo['name']}"):  # the PC program lists them again when it has gone
                try:
                    os.unlink(os.path.join(knob_config.CACHE, "memos", memo["name"]))
                except OSError:
                    pass
                self.wait_for(lambda: os.path.exists(listing) and os.stat(listing).st_mtime >= since, lambda _: self.refresh_memos(), seconds=5)
        dialog.connect("response", answered)
        dialog.present(self)

    # Updates: look on GitHub for a newer release, and install it when asked
    def updates_page(self):
        page = Adw.PreferencesPage(title="Updates", icon_name="software-update-available-symbolic")
        group = Adw.PreferencesGroup(title="Desk Knob", description="Checking sends GitHub a plain request for the latest release and nothing else about you. Nothing is installed until you press Install.")
        self.version_row = Adw.ActionRow(title="Installed version", subtitle=VERSION)
        self.check_button = Gtk.Button(label="Check for updates", valign=Gtk.Align.CENTER)
        self.check_button.connect("clicked", lambda _: self.check_updates())
        self.version_row.add_suffix(self.check_button)
        group.add(self.version_row)
        self.update_row = Adw.ActionRow(title="", visible=False)
        self.install_button = Gtk.Button(label="Download and install", valign=Gtk.Align.CENTER, css_classes=["suggested-action"])
        self.install_button.connect("clicked", lambda _: self.install_update())
        self.update_row.add_suffix(self.install_button)
        group.add(self.update_row)
        page.add(group)
        self.latest_info = None
        return page

    def check_updates(self):
        self.check_button.set_sensitive(False)
        self.update_row.set_visible(False)

        def work():
            try:
                info = knob_update.latest()
                error = None
            except OSError as e:
                info, error = None, str(e)
            GLib.idle_add(self.show_update, info, error)
        threading.Thread(target=work, daemon=True).start()

    def show_update(self, info, error):
        self.check_button.set_sensitive(True)
        self.latest_info = info
        self.update_row.set_visible(True)
        self.install_button.set_visible(False)
        if error:
            self.update_row.set_title("Couldn't check")
            self.update_row.set_subtitle(GLib.markup_escape_text(error))
        elif knob_update.is_newer(info):
            self.update_row.set_title(f"Version {info['version']} is available")
            notes = " ".join(line.strip("-* ") for line in info["notes"].splitlines()[:3] if line.strip())
            self.update_row.set_subtitle(GLib.markup_escape_text(notes[:200]))
            self.install_button.set_visible(True)
            self.install_button.set_sensitive(True)
        else:
            self.update_row.set_title("You have the latest version")
            self.update_row.set_subtitle("")
        return False

    def install_update(self):
        info = self.latest_info
        if not info:
            return
        self.install_button.set_sensitive(False)
        self.check_button.set_sensitive(False)
        self.update_row.set_subtitle("Downloading and installing...")

        def work():
            try:
                message = knob_update.install(info)
            except (OSError, subprocess.SubprocessError, ValueError) as e:
                message = f"Update failed: {e}"
            GLib.idle_add(self.update_done, message)
        threading.Thread(target=work, daemon=True).start()

    def update_done(self, message):
        self.check_button.set_sensitive(True)
        self.update_row.set_subtitle(GLib.markup_escape_text(message))
        self.toast(message[:80])
        return False

    def toast(self, text):
        self.add_toast(Adw.Toast(title=text, timeout=3))

    def screen_group(self):
        group = Adw.PreferencesGroup(title="Screen")
        row = Adw.SwitchRow(title="USB port on top", subtitle="Turn off if the knob sits with its USB port at the bottom",
                            active=self.config.get("usb_on_top", True))
        row.connect("notify::active", lambda r, _: self.save(lambda c: c.update(usb_on_top=r.get_active())))
        group.add(row)
        self.usb_row = row
        return group

    # The knob's own Wi-Fi: it keeps the network, finds its location from its IP address and fetches the weather itself.
    def wifi_group(self):
        group = Adw.PreferencesGroup(title="Knob Wi-Fi", description="Lets the knob show the clock and weather on its own, on any computer. The password is kept on the knob and sent to nobody else.")
        self.wifi_name = Adw.EntryRow(title="Network name")
        self.wifi_pass = Adw.PasswordEntryRow(title="Password")
        send = Gtk.Button(label="Send to knob", valign=Gtk.Align.CENTER, css_classes=["suggested-action"])
        send.connect("clicked", self.send_wifi)
        forget = Gtk.Button(label="Forget", valign=Gtk.Align.CENTER)
        forget.connect("clicked", lambda _: self.tell_knob("wifi-forget", "Told the knob to forget its network"))
        self.wifi_pass.add_suffix(send)
        self.wifi_name.add_suffix(forget)
        group.add(self.wifi_name)
        group.add(self.wifi_pass)
        return group

    def send_wifi(self, _):
        name, password = self.wifi_name.get_text(), self.wifi_pass.get_text()
        if not name or "\t" in name + password:
            self.toast("Enter the network name first")
            return
        self.tell_knob(f"wifi {name}\t{password}", "Sent to the knob")
        self.wifi_pass.set_text("")

    def tell_knob(self, command, done):
        try:
            with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as s:
                s.sendto(command.encode(), knob_config.SOCKET)
            self.toast(done)
        except OSError:
            self.toast("The knob program is not running")

    # Timer
    def timer_group(self):
        group = Adw.PreferencesGroup(title="Timer", description="Shown on the knob's clock screen, where you can also turn to adjust and tap to pause.")
        row = Adw.SpinRow.new_with_range(1, 99, 1)
        row.set_title("Minutes")
        row.set_value(5)
        start = Gtk.Button(label="Start", valign=Gtk.Align.CENTER, css_classes=["suggested-action"])
        start.connect("clicked", lambda _: self.start_timer(int(row.get_value())))
        row.add_suffix(start)
        group.add(row)
        return group

    def start_timer(self, minutes):
        try:
            with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as s:
                s.sendto(f"timer {minutes * 60}".encode(), knob_config.SOCKET)
            self.toast(f"Started a {minutes} minute timer")
        except OSError:
            self.toast("The knob program is not running")

    # Alarms
    def show_alarms(self):
        for row in self.alarm_rows:
            self.alarms.remove(row)
        self.alarm_rows = []
        for alarm in sorted(self.config.get("alarms", []), key=lambda a: a["time"]):
            row = Adw.ActionRow(title=self.time_text(alarm["time"]), activatable=True,
                                subtitle=GLib.markup_escape_text(
                                    " · ".join(filter(None, (alarm.get("label"), days_text(alarm.get("days")))))))
            switch = Gtk.Switch(active=alarm.get("enabled", False), valign=Gtk.Align.CENTER)
            switch.connect("notify::active", lambda s, _, a=alarm: self.replace_alarm(a, {**a, "enabled": s.get_active()}))
            row.add_suffix(switch)
            row.connect("activated", lambda _, a=alarm: self.edit_alarm(a))
            self.alarms.add(row)
            self.alarm_rows.append(row)
        if not self.alarm_rows:
            row = Adw.ActionRow(title="No alarms", css_classes=["dim-label"])
            self.alarms.add(row)
            self.alarm_rows.append(row)

    def time_text(self, time):
        hour, minute = map(int, time.split(":"))
        if self.config.get("clock", 12) == 24:
            return time
        return f"{hour % 12 or 12}:{minute:02} {'AM' if hour < 12 else 'PM'}"

    def replace_alarm(self, old, new):
        """old=None adds, new=None deletes."""
        def edit(config):
            alarms = config.setdefault("alarms", [])
            if old in alarms:
                alarms.remove(old)
            if new:
                alarms.append(new)
        self.save(edit)
        GLib.idle_add(self.show_alarms)

    def edit_alarm(self, alarm):
        a = alarm or {"time": "07:00", "label": "", "days": []}
        hour, minute = map(int, a["time"].split(":"))
        dialog = Adw.AlertDialog(heading="Edit alarm" if alarm else "New alarm")
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)

        def spin(top, value):
            s = Gtk.SpinButton.new_with_range(0, top, 1)
            s.set_wrap(True)
            s.set_orientation(Gtk.Orientation.VERTICAL)
            s.connect("output", lambda s: s.set_text(f"{int(s.get_value()):02}") or True)
            s.set_value(value)
            return s

        hours, minutes = spin(23, hour), spin(59, minute)
        hours.set_tooltip_text("Hour, 0 to 23")
        preview = Gtk.Label(css_classes=["dim-label"])
        picked = lambda: f"{int(hours.get_value()):02}:{int(minutes.get_value()):02}"  # noqa: E731
        for s in (hours, minutes):
            s.connect("value-changed", lambda _: preview.set_text(self.time_text(picked())))
        preview.set_text(self.time_text(a["time"]))
        time_box = Gtk.Box(spacing=8, halign=Gtk.Align.CENTER)
        for w in (hours, Gtk.Label(label=":", css_classes=["title-1"]), minutes, preview):
            time_box.append(w)
        box.append(time_box)

        label = Gtk.Entry(text=a.get("label", ""), placeholder_text="Label (optional)", max_length=50)
        box.append(label)
        day_box = Gtk.Box(halign=Gtk.Align.CENTER, css_classes=["linked"])
        toggles = [Gtk.ToggleButton(label=d, active=i in a.get("days", [])) for i, d in enumerate(DAYS)]
        for t in toggles:
            day_box.append(t)
        box.append(day_box)
        box.append(Gtk.Label(label="With no days picked, it rings once.", css_classes=["dim-label", "caption"]))
        dialog.set_extra_child(box)

        dialog.add_response("cancel", "Cancel")
        if alarm:
            dialog.add_response("delete", "Delete")
            dialog.set_response_appearance("delete", Adw.ResponseAppearance.DESTRUCTIVE)
        dialog.add_response("save", "Save")
        dialog.set_response_appearance("save", Adw.ResponseAppearance.SUGGESTED)
        dialog.set_default_response("save")

        def done(_, response):
            if response == "delete":
                self.replace_alarm(alarm, None)
            elif response == "save":
                self.replace_alarm(alarm, {"time": picked(), "label": label.get_text().strip(), "enabled": True,
                                           "days": [i for i, t in enumerate(toggles) if t.get_active()]})
        dialog.connect("response", done)
        dialog.present(self)

    # Weather and clock
    def weather_group(self):
        group = Adw.PreferencesGroup(title="Clock and weather", description="Weather comes from open-meteo.com, which is sent the city you pick.")
        self.city = Adw.EntryRow(title="City (press Enter to search)", text=self.config.get("place", ""))
        self.city.set_show_apply_button(True)
        self.city.connect("apply", self.search_city)
        group.add(self.city)
        self.weather_grp, self.place_rows = group, []

        fahrenheit = Adw.SwitchRow(title="Fahrenheit", active=self.config.get("units", "fahrenheit") == "fahrenheit")
        fahrenheit.connect("notify::active", lambda r, _: self.save(
            lambda c: c.update(units="fahrenheit" if r.get_active() else "celsius")))
        group.add(fahrenheit)
        full_day = Adw.SwitchRow(title="24-hour clock", active=self.config.get("clock", 12) == 24)

        def set_clock(r, _):
            self.save(lambda c: c.update(clock=24 if r.get_active() else 12))
            self.show_alarms()
        full_day.connect("notify::active", set_clock)
        group.add(full_day)
        return group

    def search_city(self, row):
        name = row.get_text().strip()
        self.clear_places()
        if not name:
            self.save(lambda c: [c.pop(k, None) for k in ("place", "latitude", "longitude")])
            return

        def work():
            try:
                places, error = knob_config.find_places(name), None
            except (OSError, ValueError) as e:
                places, error = [], str(e)
            GLib.idle_add(show, places, error)

        def show(places, error):
            if not places:
                self.toast(f"Search failed: {error}" if error else f"No place called “{name}” found")
            for place in places:
                r = Adw.ActionRow(title=GLib.markup_escape_text(place[0]), activatable=True, icon_name="mark-location-symbolic")
                r.connect("activated", lambda _, p=place: self.pick_place(p))
                self.weather_grp.add(r)
                self.place_rows.append(r)
        threading.Thread(target=work, daemon=True).start()

    def clear_places(self):
        for r in self.place_rows:
            self.weather_grp.remove(r)
        self.place_rows = []

    def pick_place(self, place):
        text, latitude, longitude = place
        self.save(lambda c: c.update(place=text, latitude=latitude, longitude=longitude))
        self.clear_places()
        self.city.set_text(text)
        self.toast("Weather location saved")

    # Pages
    def pages_group(self):
        group = Adw.PreferencesGroup(title="Pages on the knob", description="In the order you swipe through them, also used by the app list (swipe up on the knob). The first swipe page shows when the knob starts.")
        self.pages_list = Gtk.ListBox(selection_mode=Gtk.SelectionMode.NONE, css_classes=["boxed-list"])
        group.add(self.pages_list)
        self.show_pages()
        return group

    def show_pages(self):
        self.pages_list.remove_all()
        order = knob_config.page_order(self.config)
        for i, name in enumerate(order):
            row = Adw.ComboRow(title=PAGE_TITLES[name], model=Gtk.StringList.new(list(PLACES.values())))
            row.set_selected(list(PLACES).index(knob_config.page_place(self.config, name)))
            row.connect("notify::selected", self.set_page, name)
            buttons = Gtk.Box(valign=Gtk.Align.CENTER)
            for icon, tip, step, usable in (("go-up-symbolic", "Move up", -1, i > 0),
                                            ("go-down-symbolic", "Move down", 1, i < len(order) - 1)):
                button = Gtk.Button(icon_name=icon, tooltip_text=tip, sensitive=usable, css_classes=["flat"])
                button.connect("clicked", lambda _, n=name, s=step: self.move_page(n, s))
                buttons.append(button)
            row.add_prefix(buttons)
            self.pages_list.append(row)

    def move_page(self, name, step):
        order = knob_config.page_order(self.config)
        i = order.index(name)
        if 0 <= i + step < len(order):
            order[i], order[i + step] = order[i + step], order[i]
            self.save(lambda c: c.update(page_order=order))
            GLib.idle_add(self.show_pages)

    def notifications_group(self):
        group = Adw.PreferencesGroup(title="Notifications")
        popups = Adw.SwitchRow(title="Show desktop notifications", subtitle="Pops them up on the knob with a buzz",
                               active=self.config.get("notifications", True))
        popups.connect("notify::active", lambda r, _: self.save(lambda c: c.update(notifications=r.get_active())))
        group.add(popups)
        return group

    def set_page(self, row, _, name):
        place = list(PLACES)[row.get_selected()]
        if place != "swipe" and all(knob_config.page_place(self.config, p) != "swipe" for p in knob_config.PAGES if p != name):
            self.toast("At least one page has to stay in the swipe order")
            row.set_selected(0)
            return
        self.save(lambda c: knob_config.set_page_place(c, name, place))


class App(Adw.Application):
    def __init__(self):
        super().__init__(application_id="local.desk_knob.Settings")

    def do_activate(self):
        (self.props.active_window or Window(self)).present()


if __name__ == "__main__":
    os.umask(0o077)
    App().run()
