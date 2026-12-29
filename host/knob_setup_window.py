"""The setup window on Linux: a new knob gets its firmware, Wi-Fi and place, and if wanted the program for a Bluetooth speaker.
knob_setup.py does the work; this shows one step at a time."""
import os
import threading
import time

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Adw", "1")
from gi.repository import Adw, Gio, GLib, Gtk  # noqa: E402

import knob_config  # noqa: E402
import knob_setup as setup  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))


def escape(text):
    return GLib.markup_escape_text(text or "")


class SetupWindow(Adw.Window):
    def __init__(self, parent=None):
        super().__init__(title="Set up a knob", default_width=520, default_height=640, transient_for=parent, modal=bool(parent))
        self.stack = Gtk.Stack(transition_type=Gtk.StackTransitionType.SLIDE_LEFT, vexpand=True)
        view = Adw.ToolbarView(content=self.stack)
        view.add_top_bar(Adw.HeaderBar(show_title=False))
        self.set_content(view)
        self.busy, self.step, self.count, self.speaker_done, self.others = False, None, 0, False, set()
        self.connect("close-request", self.closing)
        self.go("connect")
        GLib.timeout_add(700, self.look)

    # ---- pages: a picture, a title, text, whatever the step needs, and the buttons at the bottom
    def go(self, step):
        self.step, self.since, self.shown = step, time.monotonic(), None
        title, text = setup.TITLES[step]
        page = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=14, margin_start=28, margin_end=28, margin_bottom=24, margin_top=4)
        picture = {"connect": "setup-knob.png", "done": "setup-knob.png", "turn": "setup-turn.png", "back": "setup-turn.png"}.get(step)
        if picture and os.path.exists(os.path.join(HERE, picture)):
            page.append(Gtk.Picture(file=Gio.File.new_for_path(os.path.join(HERE, picture)), content_fit=Gtk.ContentFit.SCALE_DOWN, height_request=130, vexpand=False, valign=Gtk.Align.START, halign=Gtk.Align.CENTER, margin_bottom=6))
        page.append(Gtk.Label(label=title, css_classes=["title-1"], wrap=True, justify=Gtk.Justification.CENTER))
        if text:
            page.append(Gtk.Label(label=text, wrap=True, justify=Gtk.Justification.CENTER, max_width_chars=48))
        self.body = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12, margin_top=8)
        page.append(self.body)
        self.status = Gtk.Label(wrap=True, justify=Gtk.Justification.CENTER, css_classes=["dim-label"], max_width_chars=48)
        page.append(self.status)
        page.append(Gtk.Box(vexpand=True))
        self.buttons = Gtk.Box(spacing=10, halign=Gtk.Align.CENTER)
        page.append(self.buttons)
        getattr(self, "page_" + step)()
        self.count += 1
        old = self.stack.get_visible_child()
        self.stack.add_named(Gtk.ScrolledWindow(child=page, hscrollbar_policy=Gtk.PolicyType.NEVER), str(self.count))
        self.stack.set_visible_child_name(str(self.count))
        if old:
            GLib.timeout_add(600, lambda: self.stack.remove(old))

    def button(self, label, action, main=False):
        b = Gtk.Button(label=label, css_classes=["pill", "suggested-action"] if main else ["pill"])
        b.connect("clicked", lambda _: action())
        self.buttons.append(b)
        return b

    def clear_buttons(self):
        while child := self.buttons.get_first_child():
            self.buttons.remove(child)

    def rows(self, *rows):
        box = Gtk.ListBox(selection_mode=Gtk.SelectionMode.NONE, css_classes=["boxed-list"])
        for row in rows:
            box.append(row)
        self.body.append(box)
        return box

    def look(self):
        """What is plugged in, and what the knob says, a little more often than once a second."""
        if not self.stack.get_root():
            return False
        if not self.busy and (tick := getattr(self, "look_" + self.step, None)):
            tick()
        return True

    def closing(self, _):
        if self.busy:
            self.status.set_label("Please wait: the knob needs this to be finished.")
            return True
        return False

    # ---- connect
    def page_connect(self):
        self.status.set_label("Waiting for the knob")

    def look_connect(self):
        what, self.board = setup.situation()
        waited = time.monotonic() - self.since > 15
        if (what, waited) == self.shown:
            return
        self.shown = what, waited
        self.clear_buttons()
        self.status.set_label({
            "none": "Waiting for the knob" + (". Nothing yet? Turn the USB-C plug over, or try another cable." if waited else ""),
            "speaker": "Almost there: turn the USB-C plug over. The knob has two chips, and this is the other one.",
            "many": "More than one board is plugged in. Leave only the knob.",
            "denied": setup.DENIED,
            "ours": "Found it. It already runs Desk Knob.", "other": "Found it."}[what])
        if what == "ours":
            self.button("Install again", lambda: self.go("again"))
            self.button("Next", lambda: self.go("wifi"), True)
        elif what == "other":
            self.button("Next", lambda: self.go("install"), True)

    # ---- install
    def page_install(self):
        self.install_page(setup.MAIN, True)

    def page_again(self):
        self.install_page(setup.MAIN, False)

    def install_page(self, chip, save):
        self.save = Adw.SwitchRow(title="Save the original program first", subtitle="It is the only way back. Takes a minute or two.", active=save)
        if save:
            self.rows(self.save)
        self.bar = Gtk.ProgressBar(visible=False, margin_top=6)
        self.body.append(self.bar)
        self.back_button = self.button("Back", lambda: self.go("connect" if chip == setup.MAIN else "speaker"))
        self.install_button = self.button("Install", lambda: self.install(chip), True)

    def install(self, chip):
        backup = setup.backup_path(chip) if self.save.get_active() else None
        self.busy = True
        self.status.remove_css_class("error")
        for w in (self.save, self.back_button, self.install_button):
            w.set_sensitive(False)
        self.bar.set_visible(True)

        def tell(text, part):
            GLib.idle_add(show, text, part)

        def show(text, part):
            self.status.set_label(text)
            self.bar.set_fraction(part) if part is not None else self.bar.pulse()

        def work():
            try:
                board = next((b for b in setup.boards() if b.chip == chip), None)
                if not board:
                    raise setup.SetupError("The knob is gone. Plug it in again, and try once more.")
                setup.install(board, backup, tell)
                error = None
            except setup.SetupError as e:
                error = str(e)
            except Exception as e:  # noqa: BLE001: whatever it is, the window must not stay locked
                error = f"Something went wrong: {e}"
            GLib.idle_add(done, error)

        def done(error):
            self.busy = False
            if error:
                self.status.set_label(error)
                self.status.add_css_class("error")
                self.bar.set_visible(False)
                for w in (self.save, self.back_button, self.install_button):
                    w.set_sensitive(True)
                self.install_button.set_label("Try again")
                if backup and os.path.exists(backup):
                    self.save.set_active(False)
                    self.save.set_subtitle(f"Saved: {escape(backup)}")
            elif chip == setup.MAIN:
                self.go("wifi")
            else:
                self.speaker_done = True
                self.go("back")
        threading.Thread(target=work, daemon=True).start()

    # ---- Wi-Fi
    def tell(self, command):
        if not setup.program_command(command):
            self.status.set_label("The Desk Knob program is not running, so the knob can't be reached.")

    def page_wifi(self):
        self.asked = self.sent = False
        self.networks, self.password = None, Adw.PasswordEntryRow(title="Password")
        self.name = Adw.EntryRow(title="Network name")
        self.choice = Adw.ComboRow(title="Network")
        self.choice.connect("notify::selected", lambda *_: self.wifi_fields())
        self.password.connect("entry-activated", lambda _: self.join())
        self.box = self.rows(self.choice, self.name, self.password)
        self.box.set_visible(False)
        self.skip = self.button("Skip", lambda: self.go("place"))
        self.next = self.button("Join", self.join, True)
        self.next.set_sensitive(False)
        self.status.set_label("Waiting for the knob")

    def wifi_fields(self):
        i = self.choice.get_selected()
        chosen = self.networks[i] if self.networks and i < len(self.networks) else None
        self.name.set_visible(chosen is None)
        self.password.set_visible(chosen is None or chosen["locked"])

    def join(self):
        i = self.choice.get_selected()
        chosen = self.networks[i] if self.networks and i < len(self.networks) else None
        name, password = chosen["name"] if chosen else self.name.get_text(), self.password.get_text() if self.password.get_visible() else ""
        if not name or "\t" in name + password or len(name.encode()) > 32 or len(password.encode()) > 63:
            return self.status.set_label("That name or password can't be used.")
        self.sent, self.sent_at = name, time.monotonic()
        self.status.set_label("Connecting")
        self.tell(f"wifi {name}\t{password}")

    def look_wifi(self):
        self.tell("device")
        d = knob_config.device()
        wifi = d.get("wifi") or {}
        if not (d["connected"] and d["settings"]):
            if time.monotonic() - self.since > 12:
                self.status.set_label("Is the knob's screen still dark? Unplug it and plug it in again.")
            return
        if not self.asked:
            self.asked, self.scans = True, d.get("scans", 0)
            if wifi.get("state") != 3:
                self.status.set_label("Looking for networks")
                if not wifi.get("on"):
                    self.tell("set wifi\t1")
                self.tell("set scan\t1")
        state = wifi.get("state") if wifi.get("on") else 0
        if state == 3 and (not self.sent or wifi.get("name") == self.sent):
            self.box.set_visible(False)
            self.status.set_label(f"Connected to {wifi.get('name')}")
            if self.shown != "connected":
                self.shown = "connected"
                self.clear_buttons()
                self.button("Next", lambda: self.go("place"), True)
            return
        networks = d.get("networks") or []
        if self.networks != networks and (networks or d.get("scans", 0) != self.scans or time.monotonic() - self.since > 20):
            self.networks = networks
            self.choice.set_model(Gtk.StringList.new([n["name"] for n in networks] + ["Another one"]))
            self.box.set_visible(True)
            self.next.set_sensitive(True)
            self.wifi_fields()
            if not self.sent:
                self.status.set_label("")
        if self.sent and time.monotonic() - self.sent_at > 3:
            if state == 4 or time.monotonic() - self.sent_at > 40:
                self.status.set_label(f"The knob can't connect to {self.sent}. Check the password and try again.")

    # ---- clock and weather
    def page_place(self):
        settings = knob_config.device().get("settings") or {}
        self.city = Adw.EntryRow(title="City (leave empty: automatic)", text=(settings.get("place", "").split(" ", 2) + ["", ""])[2] if settings.get("place") else "", show_apply_button=True)
        self.city.connect("apply", lambda _: self.search())
        fahrenheit, full_day = Adw.SwitchRow(title="Fahrenheit", subtitle="Off: Celsius", active=settings.get("fahrenheit") == "1"), Adw.SwitchRow(title="24-hour clock", active=settings.get("time24") == "1")
        fahrenheit.connect("notify::active", lambda r, _: self.tell(f"set fahrenheit\t{int(r.get_active())}"))
        full_day.connect("notify::active", lambda r, _: self.tell(f"set time24\t{int(r.get_active())}"))
        self.places = self.rows(self.city, fahrenheit, full_day)
        self.found = []
        self.button("Next", lambda: self.go("speaker"), True)

    def search(self):
        name = self.city.get_text().strip()
        for row in self.found:
            self.places.remove(row)
        self.found = []
        if not name:
            self.tell("set place\t")
            return self.status.set_label("The knob finds its place by itself.")
        self.status.set_label("Searching")

        def work():
            try:
                places, error = knob_config.find_places(name), None
            except (OSError, ValueError) as e:
                places, error = [], str(e)
            GLib.idle_add(show, places, error)

        def show(places, error):
            if self.step != "place":
                return
            self.status.set_label(f"Search failed: {error}" if error else "" if places else f"No place called “{name}” found")
            for i, place in enumerate(places):
                row = Adw.ActionRow(title=escape(place[0]), activatable=True, icon_name="mark-location-symbolic")
                row.connect("activated", lambda _, p=place: self.pick(p))
                self.places.insert(row, 1 + i)
                self.found.append(row)
        threading.Thread(target=work, daemon=True).start()

    def pick(self, place):
        for row in self.found:
            self.places.remove(row)
        self.found = []
        self.city.set_text(place[0].split(",")[0])
        self.tell(f"set place\t{knob_config.place_value(*place)}")
        self.status.set_label(f"The weather is for {place[0]}.")

    # ---- the second chip
    def page_speaker(self):
        self.button("Not now", lambda: self.go("done"))
        self.button("Set it up", lambda: self.go("turn"), True)

    def page_turn(self):
        self.others = {b.port for b in setup.boards() if b.chip == setup.SPEAKER}
        self.install_page(setup.SPEAKER, True)
        self.save.set_subtitle("It makes the knob a Bluetooth speaker for a phone. Takes a minute or two.")
        self.install_button.set_sensitive(False)
        self.status.set_label("Waiting for you to turn it")

    def look_turn(self):
        what, _ = setup.second_situation(self.others)
        if what == self.shown:
            return
        self.shown = what
        self.status.remove_css_class("error")
        self.install_button.set_sensitive(what == "ready")
        self.status.set_label({"none": "Waiting for the knob", "main": "Waiting for you to turn it", "ready": "That's it.", "denied": setup.DENIED,
                               "many": "Another board with the same USB chip is plugged in. Leave only the knob."}[what])

    def page_back(self):
        self.status.set_label("Waiting for you to turn it back")

    def look_back(self):
        if any(b.chip == setup.MAIN for b in setup.boards()):
            self.go("done")

    # ---- the end
    def page_done(self):
        tips = ([setup.SPEAKER_TIP] if self.speaker_done else []) + setup.TIPS
        self.rows(*(Adw.ActionRow(title=a, subtitle=b) for a, b in tips))
        self.button("Close", self.close, True)
