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
import knob_setup  # noqa: E402
import knob_setup_window  # noqa: E402
import knob_update  # noqa: E402
from knob_version import VERSION  # noqa: E402

DAYS = ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"]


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
        self.device, self.switches, self.showing, self.polls, self.running = knob_config.device(), {}, False, 0, True
        self.place_shown = self.clock_shown = None

        clocks = Adw.PreferencesPage(title="Alarms & timer", icon_name="alarm-symbolic")
        clocks.add(self.timer_group())
        self.alarms = Adw.PreferencesGroup(title="Alarms", description="Kept in the knob, which rings them by itself. The PC plays the sound too while it is connected.")
        add = Gtk.Button(icon_name="list-add-symbolic", tooltip_text="Add alarm", css_classes=["flat"])
        add.connect("clicked", lambda _: self.edit_alarm(None))
        self.alarms.set_header_suffix(add)
        clocks.add(self.alarms)
        self.show_alarms()
        self.add(clocks)

        self.memo_rows = []
        self.add(self.memos_page())

        display = Adw.PreferencesPage(title="Display", icon_name="video-display-symbolic")
        self.device_groups = [self.weather_group(), self.notifications_group(), self.screen_group()]
        display.add(self.connection_group())
        for group in self.device_groups:
            display.add(group)
        self.add(display)
        links = Adw.PreferencesPage(title="Connections", icon_name="network-wireless-symbolic")
        for group in (self.links_group(), self.wifi_group(), self.bluetooth_group()):
            links.add(group)
            self.device_groups.append(group)
        self.add(links)

        self.display = display

        if knob_config.SOCKET:  # Linux
            self.add(self.assistant_page())
        self.add(self.updates_page())
        self.poll_device()
        GLib.timeout_add(1000, self.poll_device)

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
        clock = when.strftime("%H:%M") if self.clock24() else when.strftime("%I:%M %p").lstrip("0")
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
    def assistant_page(self):
        page = Adw.PreferencesPage(title="Assistant", icon_name="user-available-symbolic")
        group = Adw.PreferencesGroup(title="Assistant", description="The coding agent the knob talks to. It gets a place in the knob's menu. "
                                     "You sign in to it on this computer, as usual; the knob never sees the account.")
        chosen, first = self.config.get("assistant", "none"), None
        for key, name, about in (("none", "None", "No assistant on the knob"), *((k, n, None) for k, n, _ in knob_config.ASSISTANTS)):
            there = key == "none" or knob_config.assistant_program(key)
            row = Adw.ActionRow(title=name, subtitle=about or ("Ready on this computer" if there else "Not installed on this computer"), sensitive=bool(there) or key == chosen)
            check = Gtk.CheckButton(valign=Gtk.Align.CENTER, active=key == chosen, group=first)
            first = first or check
            check.connect("toggled", lambda box, k=key: box.get_active() and self.save(lambda c: c.update(assistant=k)))
            row.add_prefix(check)
            row.set_activatable_widget(check)
            group.add(row)
        page.add(group)
        return page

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
        row = Adw.SwitchRow(title="USB port on top", subtitle="Turn off if the knob sits with its USB port at the bottom")
        self.follow(row, "usbtop")
        group.add(row)
        usage = Adw.SwitchRow(title="Claude usage on the clock")
        self.follow(usage, "usage")
        group.add(usage)
        volume = Adw.SwitchRow(title="Volume control", subtitle="Turning the knob changes the volume")
        self.follow(volume, "volume")
        group.add(volume)
        self.wait_rows = {}
        for name, title, subtitle in (("dim", "Auto-dim", "The screen dims when the knob has not been touched or turned for this long, whatever the computer sends it"),
                                      ("sleep", "Screen timeout", "On battery the knob then sleeps, off every link, until the screen is touched or an alarm rings")):
            row = self.wait_rows[name] = Adw.ComboRow(title=title, subtitle=subtitle, model=Gtk.StringList.new([text for _, text in knob_config.WAITS]))
            row.connect("notify::selected", lambda r, _, name=name: self.showing or self.set_device(name, knob_config.WAITS[r.get_selected()][0]))
            group.add(row)
        return group

    # The knob holds the settings. This window shows its last report and asks it for changes; it answers with a new report.
    def clock24(self):
        return knob_config.with_device(self.config, self.device["settings"]).get("clock", 12) == 24

    def place_name(self):
        return knob_config.with_device(self.config, self.device["settings"]).get("place", "").split(",")[0]

    def follow(self, row, name):
        """A switch for one of the knob's settings."""
        self.switches[name] = row
        row.connect("notify::active", lambda r, _: self.showing or self.set_device(name, int(r.get_active())))

    def set_device(self, name, value):
        return self.ask_memos(f"set {name}\t{value}")

    def connection_group(self):
        group = Adw.PreferencesGroup(description="These settings are kept in the knob, so they are the same on every computer.")
        self.link_row = Adw.ActionRow(title="Desk Knob")
        group.add(self.link_row)
        new = Adw.ActionRow(title="Set up a knob", subtitle="Install its firmware, connect it to Wi-Fi, or add the Bluetooth speaker")
        new.add_suffix(self.button("Set up", lambda: knob_setup_window.SetupWindow(self).present()))
        group.add(new)
        if knob_config.SOCKET:  # Linux
            wireless = Adw.SwitchRow(title="Wireless", subtitle="Reach the knob over the network when it is unplugged. Plug it in once first.",
                                     active=self.config.get("wireless", True))
            wireless.connect("notify::active", lambda row, _: self.save(lambda c: c.update(wireless=row.get_active())))
            group.add(wireless)
        return group

    def poll_device(self):
        """Every second: read the last report; every other second, ask for a new one."""
        self.polls += 1
        if self.polls % 2:
            try:
                with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as s:
                    s.sendto(b"device", knob_config.SOCKET)
                self.running = True
            except OSError:
                self.running = False
        now = knob_config.device() if self.running else {"connected": False, "settings": {}}
        if now != self.device or self.polls == 1:
            self.device = now
            self.show_device()
        return True

    def show_device(self):
        d, wifi, bt = self.device, self.device.get("wifi") or {}, self.device.get("bluetooth") or {}
        known = d["connected"] and bool(d["settings"])
        self.showing = True
        for name, row in self.switches.items():
            row.set_active(d["settings"].get(name) == "1")
        self.wifi_switch.set_active(wifi.get("on", False))
        self.bt_switch.set_active(bt.get("on", False))
        self.bt_pairing.set_active(bt.get("pairing", 0) > 0)
        self.bt_target.set_selected(int(bt.get("phone", False)))
        for name, row in self.wait_rows.items():
            row.set_visible(name in d["settings"])  # older firmware has fewer
            row.set_selected(knob_config.wait_choice(d["settings"], name))
        self.showing = False
        for group in self.device_groups:
            group.set_sensitive(known)
        self.link_row.set_subtitle(("Connected over the network" if d.get("wireless") else "Connected") if known else "Connected, but its firmware is too old to share its settings" if d["connected"]
                                   else "The knob program is not running" if not self.running else "Not connected")
        place = self.place_name()
        if place != self.place_shown:
            self.place_shown = place
            self.city.set_text(place)
        auto = known and not d["settings"].get("place")
        self.auto_button.set_visible(not auto)
        self.auto_row.set_subtitle(f"In use: {GLib.markup_escape_text(d['settings'].get('found') or 'looking')}" if auto else "From the internet address of the knob's Wi-Fi")
        self.show_links(d["settings"].get("links") or "")
        clock = self.clock24()
        if clock != self.clock_shown or self.alarms_shown != knob_config.alarms(self.config, d):
            self.clock_shown = clock
            self.show_alarms()
        # Wi-Fi
        self.wifi_switch.set_subtitle({1: "No network chosen", 2: "Connecting", 3: "Connected", 4: "Can't connect"}.get(wifi.get("state"), "Off") if wifi.get("on") else "Off")
        rows = (wifi.get("on"), wifi.get("name"), wifi.get("state"), str(d.get("networks")))
        if rows != self.wifi_shown:
            self.wifi_shown = rows
            self.show_networks(wifi, d.get("networks") or [])
        self.bt_switch.set_subtitle(f"Connected to {bt['peer']}" if bt.get("peer") else "Not connected" if bt.get("on") else "Off")
        left = bt.get("pairing", 0)
        self.bt_pairing.set_subtitle(f"Visible for {left // 60}:{left % 60:02}. Check the six digits and accept on the knob." if left else "Lets a new computer or phone find the knob")
        self.bt_pairing.set_sensitive(bt.get("on", False))
        if bt.get("devices", []) != self.bt_shown:
            self.bt_shown = bt.get("devices", [])
            self.show_bonds()

    def replace_rows(self, group, old, new):
        for row in old:
            group.remove(row)
        for row in new:
            group.add(row)
        return new

    @staticmethod
    def button(label, action, style=None):
        b = Gtk.Button(label=label, valign=Gtk.Align.CENTER, css_classes=[style] if style else [])
        b.connect("clicked", lambda _: action())
        return b

    def confirm(self, heading, body, verb, action):
        dialog = Adw.AlertDialog(heading=heading, body=body)
        dialog.add_response("cancel", "Cancel")
        dialog.add_response("go", verb)
        dialog.set_response_appearance("go", Adw.ResponseAppearance.DESTRUCTIVE)
        dialog.connect("response", lambda _, response: response == "go" and action())
        dialog.present(self)

    # Wi-Fi: the knob keeps the network and its password; the password is never read back
    def wifi_group(self):
        group = Adw.PreferencesGroup(title="Wi-Fi", description="Gives the knob its own time and weather. The password is kept on the knob and sent to nobody else.")
        scan = Gtk.Button(icon_name="view-refresh-symbolic", tooltip_text="Look for networks", css_classes=["flat"], valign=Gtk.Align.CENTER)
        scan.connect("clicked", lambda _: self.scan_wifi())
        group.set_header_suffix(scan)
        self.wifi_switch = Adw.SwitchRow(title="Wi-Fi")
        self.wifi_switch.connect("notify::active", lambda r, _: self.showing or self.set_device("wifi", int(r.get_active())))
        group.add(self.wifi_switch)
        self.wifi_grp, self.wifi_rows, self.wifi_shown = group, [], None
        return group

    def show_networks(self, wifi, networks):
        rows = []
        if wifi.get("on"):
            if wifi.get("name"):
                row = Adw.ActionRow(title=GLib.markup_escape_text(wifi["name"]), icon_name="emblem-ok-symbolic" if wifi.get("state") == 3 else "network-wireless-symbolic",
                                    subtitle="Connected" if wifi.get("state") == 3 else "Saved on the knob")
                row.add_suffix(self.button("Forget", lambda: self.confirm("Forget this network?", f"The knob will forget “{wifi['name']}” and its password.", "Forget",
                                                                          lambda: self.tell_knob("wifi-forget", "The knob forgot its network"))))
                rows.append(row)
            for n in networks:
                if n["name"] == wifi.get("name"):
                    continue
                row = Adw.ActionRow(title=GLib.markup_escape_text(n["name"]), subtitle=("Password" if n["locked"] else "Open") + (", weak" if n["bars"] == 1 else ""),
                                    icon_name=["network-wireless-signal-weak-symbolic", "network-wireless-signal-ok-symbolic", "network-wireless-signal-excellent-symbolic"][n["bars"] - 1])
                row.add_suffix(self.button("Join", lambda n=n: self.join_wifi(n)))
                rows.append(row)
        other = Adw.ActionRow(title="Other network", subtitle="Type its name")
        other.add_suffix(self.button("Join", lambda: self.join_wifi(None)))
        self.wifi_rows = self.replace_rows(self.wifi_grp, self.wifi_rows, rows + [other])

    def scan_wifi(self):
        before = self.device.get("scans", 0)
        if not self.set_device("scan", 1):
            return
        self.toast("Looking for networks")
        self.wait_for(lambda: knob_config.device().get("scans", 0) != before,
                      lambda found: self.toast("The knob did not answer") if not found else None, seconds=20)

    def join_wifi(self, network):
        if network and not network["locked"]:
            return self.tell_knob(f"wifi {network['name']}\t", "Sent to the knob")
        dialog = Adw.AlertDialog(heading=f"Join “{network['name']}”" if network else "Join a network")
        box = Gtk.ListBox(selection_mode=Gtk.SelectionMode.NONE, css_classes=["boxed-list"])
        name, password = Adw.EntryRow(title="Network name"), Adw.PasswordEntryRow(title="Password")
        if not network:
            box.append(name)
        box.append(password)
        dialog.set_extra_child(box)
        dialog.add_response("cancel", "Cancel")
        dialog.add_response("join", "Join")
        dialog.set_response_appearance("join", Adw.ResponseAppearance.SUGGESTED)
        dialog.set_default_response("join")

        def done(_, response):
            wanted = network["name"] if network else name.get_text()
            if response != "join":
                return
            if not wanted or "\t" in wanted + password.get_text() or len(wanted.encode()) > 32 or len(password.get_text().encode()) > 63:
                return self.toast("That name or password can't be used")
            self.tell_knob(f"wifi {wanted}\t{password.get_text()}", "Sent to the knob")
        dialog.connect("response", done)
        dialog.present(self)

    # Bluetooth
    LINKS = {"usb": "USB", "wifi": "Wi-Fi", "bluetooth": "Bluetooth"}

    def links_group(self):
        group = Adw.PreferencesGroup(title="Preferred link", description="Which one the knob uses when it has more than one. On the knob: Settings, Preferred link.")
        self.links_grp, self.link_rows, self.links_shown = group, [], None
        return group

    def show_links(self, text):
        order = text.split()
        if sorted(order) != sorted(self.LINKS) or order == self.links_shown:
            return
        self.links_shown, rows = order, []
        for i, key in enumerate(order):
            row = Adw.ActionRow(title=f"{i + 1}. {self.LINKS[key]}")
            if i:
                up = [*order[:i - 1], key, order[i - 1], *order[i + 1:]]
                button = Gtk.Button(icon_name="go-up-symbolic", tooltip_text="Move up", valign=Gtk.Align.CENTER, css_classes=["flat"])
                button.connect("clicked", lambda _, up=up: self.set_device("links", " ".join(up)))
                row.add_suffix(button)
            rows.append(row)
        self.replace_rows(self.links_grp, self.link_rows, rows)
        self.link_rows = rows

    def bluetooth_group(self):
        group = Adw.PreferencesGroup(title="Bluetooth")
        self.bt_switch = Adw.SwitchRow(title="Bluetooth")
        self.bt_switch.connect("notify::active", lambda r, _: self.showing or self.set_device("bt", int(r.get_active())))
        self.bt_pairing = Adw.SwitchRow(title="Pairing mode")
        self.bt_pairing.connect("notify::active", lambda r, _: self.showing or self.set_device("pairing", int(r.get_active())))
        self.bt_target = Adw.ComboRow(title="Connects to", subtitle="Changing this restarts the knob and removes its paired devices", model=Gtk.StringList.new(["Computer", "Phone"]))
        self.bt_target.connect("notify::selected", self.change_target)
        for row in (self.bt_switch, self.bt_pairing, self.bt_target):
            group.add(row)
        self.bt_grp, self.bt_rows, self.bt_shown = group, [], []
        return group

    def change_target(self, row, _):
        if self.showing:
            return
        wanted = row.get_selected()
        self.showing = True
        row.set_selected(int((self.device.get("bluetooth") or {}).get("phone", False)))  # as it is, until the knob says otherwise
        self.showing = False
        self.confirm("Restart the knob?", f"To connect to a {('computer', 'phone')[wanted]}, the knob restarts and removes its paired devices.", "Restart",
                     lambda: self.set_device("btphone", wanted))

    def show_bonds(self):
        rows = []
        for d in self.bt_shown:
            row = Adw.ActionRow(title=GLib.markup_escape_text(d["name"] or d["address"]), subtitle="Connected" if d["connected"] else "Paired", icon_name="bluetooth-symbolic")
            row.add_suffix(self.button("Forget", lambda d=d: self.confirm("Forget this device?", f"“{d['name'] or d['address']}” has to be paired again to use the knob.", "Forget",
                                                                          lambda: self.set_device("unbond", d["address"]))))
            rows.append(row)
        self.bt_rows = self.replace_rows(self.bt_grp, self.bt_rows, rows)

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
        self.alarms_shown = knob_config.alarms(self.config, self.device)
        for alarm in sorted(self.alarms_shown, key=lambda a: a["time"]):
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
        if self.clock24():
            return time
        return f"{hour % 12 or 12}:{minute:02} {'AM' if hour < 12 else 'PM'}"

    def replace_alarm(self, old, new):
        """old=None adds, new=None deletes."""
        if "alarms" in self.device["settings"]:  # they are in the knob, which answers with the new list
            if not self.device["connected"]:
                self.toast("Connect the knob to change its alarms")
            elif not old and len(self.alarms_shown) >= knob_config.MOST_ALARMS:
                self.toast(f"The knob has room for {knob_config.MOST_ALARMS} alarms")
            elif new:
                self.set_device("alarm", knob_config.alarm_value({**new, "id": old["id"] if old else 0}))
            else:
                self.set_device("alarmdel", old["id"])
            return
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

        label = Gtk.Entry(text=a.get("label", ""), placeholder_text="Label (optional)", max_length=42)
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
        self.city = Adw.EntryRow(title="City (press Enter to search)", text=self.place_name())
        self.city.set_show_apply_button(True)
        self.city.connect("apply", self.search_city)
        group.add(self.city)
        self.auto_row = Adw.ActionRow(title="Find the place automatically")
        self.auto_button = self.button("Use", lambda: self.set_device("place", "") and self.toast("The knob finds its place by itself"))
        self.auto_row.add_suffix(self.auto_button)
        group.add(self.auto_row)
        self.weather_grp, self.place_rows = group, []

        fahrenheit = Adw.SwitchRow(title="Fahrenheit", subtitle="Off: Celsius")
        self.follow(fahrenheit, "fahrenheit")
        group.add(fahrenheit)
        full_day = Adw.SwitchRow(title="24-hour clock", active=self.clock24())
        self.follow(full_day, "time24")
        group.add(full_day)
        return group

    def search_city(self, row):
        name = row.get_text().strip()
        self.clear_places()
        if not name:
            self.set_device("place", "")
            self.toast("The knob finds its place by itself")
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
        self.clear_places()
        if self.set_device("place", knob_config.place_value(text, latitude, longitude)):
            self.city.set_text(text.split(",")[0])
            self.toast("Weather location sent to the knob")

    def notifications_group(self):
        group = Adw.PreferencesGroup(title="Notifications")
        popups = Adw.SwitchRow(title="Show desktop notifications", subtitle="Pops them up on the knob with a buzz",
                               )
        self.follow(popups, "notify")
        group.add(popups)
        return group


class App(Adw.Application):
    def __init__(self):
        super().__init__(application_id="local.desk_knob.Settings")

    def do_activate(self):
        window = self.props.active_window
        if window:
            return window.present()
        window = Window(self)
        window.present()
        if knob_setup.first_time():
            knob_setup_window.SetupWindow(window).present()


if __name__ == "__main__":
    os.umask(0o077)
    App().run()
