#!/usr/bin/env python3
"""Settings window for the desk knob. Changes are saved, and used, straight away."""
import os
import socket
import threading

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Adw", "1")
from gi.repository import Adw, Gio, GLib, Gtk  # noqa: E402

import knob_config  # noqa: E402

DAYS = ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"]
PLACES = {"swipe": "Swipe and app list", "list": "App list only", "hidden": "Hidden"}
PAGE_TITLES = {"volume": "Clock, weather and volume", "stats": "PC stats", "clock": "Weather forecast",
               "claude": "Claude usage", "timer": "Timer", "notifications": "Notifications", "scroll": "Scroll wheel",
               "controller": "Controller", "games": "Games", "media": "Now playing", "dice": "Dice"}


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

        display = Adw.PreferencesPage(title="Display", icon_name="video-display-symbolic")
        display.add(self.weather_group())
        display.add(self.pages_group())
        display.add(self.notifications_group())
        display.add(self.screen_group())
        self.add(display)

        controller = Adw.PreferencesPage(title="Controller", icon_name="input-gaming-symbolic")
        controller.add(self.buttons_group())
        self.add(controller)
        self.display = display

    def save(self, edit):
        self.config = knob_config.change(edit)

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

    # Timer
    def timer_group(self):
        group = Adw.PreferencesGroup(title="Timer", description="Shown on the knob, where you can also turn to adjust and tap to pause.")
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

    # Controller buttons
    def buttons_group(self):
        group = Adw.PreferencesGroup(title="Controller buttons", description=f"On the knob, turn to choose one and tap to press it. Up to {knob_config.MAX_BUTTONS}.")
        add = Gtk.Button(icon_name="list-add-symbolic", tooltip_text="Add button", css_classes=["flat"])
        add.connect("clicked", lambda _: self.add_button())
        group.set_header_suffix(add)
        self.buttons_list = Gtk.ListBox(selection_mode=Gtk.SelectionMode.NONE, css_classes=["boxed-list"])
        group.add(self.buttons_list)
        self.show_buttons()
        return group

    def show_buttons(self):
        self.buttons_list.remove_all()
        buttons = knob_config.buttons(self.config)
        for i, b in enumerate(buttons):
            detail = b.get("command") if b["do"] == "command" else knob_config.ACTIONS.get(b["do"], "")
            row = Adw.ActionRow(title=GLib.markup_escape_text(b["label"]), subtitle=GLib.markup_escape_text(detail or ""))
            for icon, tip, change, usable in (("go-up-symbolic", "Move up", -1, i > 0),
                                              ("go-down-symbolic", "Move down", 1, i < len(buttons) - 1),
                                              ("user-trash-symbolic", "Remove", 0, True)):
                button = Gtk.Button(icon_name=icon, tooltip_text=tip, sensitive=usable, valign=Gtk.Align.CENTER, css_classes=["flat"])
                button.connect("clicked", lambda _, n=i, c=change: self.change_button(n, c))
                row.add_suffix(button)
            self.buttons_list.append(row)

    def change_button(self, index, move):
        """move = -1 or 1; 0 removes."""
        buttons = list(knob_config.buttons(self.config))
        button = buttons.pop(index)
        if move:
            buttons.insert(index + move, button)
        self.save_buttons(buttons)

    def save_buttons(self, buttons):
        self.save(lambda c: c.update(buttons=buttons))
        GLib.idle_add(self.show_buttons)

    def add_button(self):
        if len(knob_config.buttons(self.config)) >= knob_config.MAX_BUTTONS:
            self.toast(f"The knob holds up to {knob_config.MAX_BUTTONS} buttons")
            return
        actions = list(knob_config.ACTIONS)
        apps = sorted((a for a in Gio.AppInfo.get_all() if a.should_show() and a.get_id()), key=lambda a: a.get_name().lower())
        kind = Gtk.DropDown.new_from_strings(list(knob_config.ACTIONS.values()))
        app = Gtk.DropDown.new_from_strings([a.get_name() for a in apps])
        app.set_expression(Gtk.PropertyExpression.new(Gtk.StringObject, None, "string"))
        app.set_enable_search(True)
        command = Gtk.Entry(placeholder_text="Command")
        label = Gtk.Entry(placeholder_text="Name on the knob (optional)", max_length=20)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        for w in (kind, app, command, label):
            box.append(w)

        def show_fields(*_):
            app.set_visible(actions[kind.get_selected()] == "app")
            command.set_visible(actions[kind.get_selected()] == "command")
        kind.connect("notify::selected", show_fields)
        show_fields()

        dialog = Adw.AlertDialog(heading="Add button", extra_child=box)
        dialog.add_response("cancel", "Cancel")
        dialog.add_response("add", "Add")
        dialog.set_response_appearance("add", Adw.ResponseAppearance.SUGGESTED)
        dialog.set_default_response("add")

        def done(_, response):
            if response != "add":
                return
            action = actions[kind.get_selected()]
            button = {"label": label.get_text().strip() or knob_config.ACTIONS[action], "do": action}
            if action == "app":
                if not apps:
                    return
                chosen = apps[app.get_selected()]
                button["app"] = chosen.get_id()
                button["label"] = label.get_text().strip() or chosen.get_name()
            elif action == "command":
                button["command"] = command.get_text().strip()
                if not button["command"]:
                    self.toast("Nothing added: no command given")
                    return
                button["label"] = label.get_text().strip() or button["command"][:20]
            self.save_buttons([*knob_config.buttons(self.config), button])
        dialog.connect("response", done)
        dialog.present(self)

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
