#!/usr/bin/env python3
"""Settings window for Desk Knob on Windows (opened from the tray icon). Uses the same settings file as the Linux app."""
import os
import socket
import sys
import threading
import tkinter as tk
from tkinter import messagebox, ttk

HERE = os.path.dirname(os.path.abspath(__file__))
for path in (HERE, os.path.join(HERE, "..", "host")):
    if os.path.exists(os.path.join(path, "knob_config.py")):
        sys.path.insert(0, path)
        break

import knob_config  # noqa: E402

DAYS = ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"]


def tell_program(command):
    """Send a command to the running program; False if it is not running."""
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.sendto(command.encode(), ("127.0.0.1", knob_config.CONTROL_PORT))
        return True
    except OSError:
        return False


def days_text(days):
    return "once" if not days else "every day" if len(days) == 7 else ", ".join(DAYS[d] for d in sorted(days))


class Settings(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title("Desk Knob")
        self.geometry("460x560")
        self.config_data = knob_config.load()
        tabs = ttk.Notebook(self)
        tabs.pack(fill="both", expand=True, padx=8, pady=8)
        for name, build in (("Weather", self.weather_tab), ("Timer and alarms", self.alarms_tab), ("Knob", self.knob_tab)):
            frame = ttk.Frame(tabs, padding=12)
            tabs.add(frame, text=name)
            build(frame)

    def save(self, edit):
        self.config_data = knob_config.change(edit)

    # Weather and clock
    def weather_tab(self, f):
        ttk.Label(f, text="Weather comes from open-meteo.com, which is sent the city you pick.", wraplength=400).pack(anchor="w")
        self.place = tk.StringVar(value=self.config_data.get("place", ""))
        row = ttk.Frame(f)
        row.pack(fill="x", pady=8)
        entry = ttk.Entry(row, textvariable=self.place)
        entry.pack(side="left", fill="x", expand=True)
        entry.bind("<Return>", lambda _: self.search())
        ttk.Button(row, text="Search", command=self.search).pack(side="left", padx=(6, 0))
        self.results = tk.Listbox(f, height=5)
        self.results.pack(fill="x")
        self.results.bind("<<ListboxSelect>>", self.pick)
        self.found = []
        self.units = tk.StringVar(value=self.config_data.get("units", "fahrenheit"))
        ttk.Radiobutton(f, text="Fahrenheit and mph", variable=self.units, value="fahrenheit", command=self.set_units).pack(anchor="w", pady=(12, 0))
        ttk.Radiobutton(f, text="Celsius and kph", variable=self.units, value="celsius", command=self.set_units).pack(anchor="w")
        self.full_day = tk.BooleanVar(value=self.config_data.get("clock", 12) == 24)
        ttk.Checkbutton(f, text="24-hour clock", variable=self.full_day, command=lambda: self.save(
            lambda c: c.update(clock=24 if self.full_day.get() else 12))).pack(anchor="w", pady=(12, 0))

    def search(self):
        name = self.place.get().strip()
        if not name:
            return
        self.results.delete(0, "end")
        self.results.insert("end", "Searching ...")

        def work():
            try:
                places = knob_config.find_places(name)
                error = None
            except Exception as e:
                places, error = [], str(e)
            self.after(0, lambda: self.show_places(places, error))
        threading.Thread(target=work, daemon=True).start()

    def show_places(self, places, error):
        self.found = places
        self.results.delete(0, "end")
        for text, *_ in places:
            self.results.insert("end", text)
        if error or not places:
            self.results.insert("end", f"Could not search: {error}" if error else "Nothing found")

    def pick(self, _):
        pick = self.results.curselection()
        if not pick or pick[0] >= len(self.found):
            return
        text, lat, lon = self.found[pick[0]]
        self.place.set(text)
        self.save(lambda c: c.update(place=text, latitude=lat, longitude=lon))

    def set_units(self):
        self.save(lambda c: c.update(units=self.units.get()))

    # Timer and alarms
    def alarms_tab(self, f):
        row = ttk.Frame(f)
        row.pack(fill="x")
        ttk.Label(row, text="Timer, minutes").pack(side="left")
        self.minutes = tk.IntVar(value=5)
        ttk.Spinbox(row, from_=1, to=99, width=5, textvariable=self.minutes).pack(side="left", padx=6)
        ttk.Button(row, text="Start", command=self.start_timer).pack(side="left")
        ttk.Separator(f).pack(fill="x", pady=12)
        ttk.Label(f, text="Alarms (the PC has to be on and awake for one to ring)").pack(anchor="w")
        self.alarm_list = tk.Listbox(f, height=8)
        self.alarm_list.pack(fill="both", expand=True, pady=6)
        self.alarm_list.bind("<Double-Button-1>", lambda _: self.edit_alarm(self.selected_alarm()))
        buttons = ttk.Frame(f)
        buttons.pack(fill="x")
        ttk.Button(buttons, text="Add", command=lambda: self.edit_alarm(None)).pack(side="left")
        ttk.Button(buttons, text="Edit", command=lambda: self.edit_alarm(self.selected_alarm())).pack(side="left", padx=6)
        ttk.Button(buttons, text="Delete", command=self.delete_alarm).pack(side="left")
        ttk.Button(buttons, text="On / off", command=self.toggle_alarm).pack(side="left", padx=6)
        self.show_alarms()

    def start_timer(self):
        try:
            minutes = int(self.minutes.get())
        except tk.TclError:
            return
        if not tell_program(f"timer {minutes * 60}"):
            messagebox.showinfo("Desk Knob", "The knob program is not running.")

    def sorted_alarms(self):
        return sorted(self.config_data.get("alarms", []), key=lambda a: a["time"])

    def show_alarms(self):
        self.alarm_list.delete(0, "end")
        for a in self.sorted_alarms():
            self.alarm_list.insert("end", f"{'on ' if a.get('enabled') else 'off'}  {a['time']}   {a.get('label', '')}   ({days_text(a.get('days'))})")
        if not self.sorted_alarms():
            self.alarm_list.insert("end", "No alarms")

    def selected_alarm(self):
        pick = self.alarm_list.curselection()
        alarms = self.sorted_alarms()
        return alarms[pick[0]] if pick and pick[0] < len(alarms) else None

    def replace_alarm(self, old, new):
        def edit(config):
            alarms = config.setdefault("alarms", [])
            if old in alarms:
                alarms.remove(old)
            if new:
                alarms.append(new)
        self.save(edit)
        self.show_alarms()

    def toggle_alarm(self):
        a = self.selected_alarm()
        if a:
            self.replace_alarm(a, {**a, "enabled": not a.get("enabled", False)})

    def delete_alarm(self):
        a = self.selected_alarm()
        if a:
            self.replace_alarm(a, None)

    def edit_alarm(self, alarm):
        a = alarm or {"time": "07:00", "label": "", "days": []}
        win = tk.Toplevel(self)
        win.title("Edit alarm" if alarm else "New alarm")
        win.transient(self)
        win.grab_set()
        hour, minute = map(int, a["time"].split(":"))
        top = ttk.Frame(win, padding=12)
        top.pack()
        hours, minutes = tk.StringVar(value=f"{hour:02}"), tk.StringVar(value=f"{minute:02}")
        ttk.Spinbox(top, from_=0, to=23, width=3, wrap=True, format="%02.0f", textvariable=hours).grid(row=0, column=0)
        ttk.Label(top, text=":").grid(row=0, column=1)
        ttk.Spinbox(top, from_=0, to=59, width=3, wrap=True, format="%02.0f", textvariable=minutes).grid(row=0, column=2)
        label = tk.StringVar(value=a.get("label", ""))
        ttk.Entry(top, textvariable=label, width=30).grid(row=1, column=0, columnspan=3, pady=8)
        days = [tk.BooleanVar(value=i in a.get("days", [])) for i in range(7)]
        box = ttk.Frame(top)
        box.grid(row=2, column=0, columnspan=3)
        for i, d in enumerate(DAYS):
            ttk.Checkbutton(box, text=d, variable=days[i]).grid(row=0, column=i)
        ttk.Label(top, text="With no days picked, it rings once.").grid(row=3, column=0, columnspan=3, pady=4)

        def save():
            try:
                t = f"{int(hours.get()):02}:{int(minutes.get()):02}"
            except ValueError:
                return
            self.replace_alarm(alarm, {"time": t, "label": label.get().strip()[:50], "enabled": True,
                                       "days": [i for i, v in enumerate(days) if v.get()]})
            win.destroy()
        ttk.Button(top, text="Save", command=save).grid(row=4, column=0, columnspan=3, pady=6)

    # The knob itself
    def knob_tab(self, f):
        ttk.Label(f, text="Knob Wi-Fi", font=("", 10, "bold")).pack(anchor="w")
        ttk.Label(f, text="Lets the knob show the clock and weather on its own, on any computer. The password is kept on the knob and sent to nobody else.",
                  wraplength=400).pack(anchor="w", pady=4)
        self.ssid, self.password = tk.StringVar(), tk.StringVar()
        ttk.Entry(f, textvariable=self.ssid).pack(fill="x", pady=2)
        ttk.Entry(f, textvariable=self.password, show="•").pack(fill="x", pady=2)
        row = ttk.Frame(f)
        row.pack(anchor="w", pady=4)
        ttk.Button(row, text="Send to knob", command=self.send_wifi).pack(side="left")
        ttk.Button(row, text="Forget", command=lambda: self.tell("wifi-forget")).pack(side="left", padx=6)
        ttk.Separator(f).pack(fill="x", pady=12)
        self.usb_top = tk.BooleanVar(value=self.config_data.get("usb_on_top", True))
        ttk.Checkbutton(f, text="USB port on top (the knob also has this in its own Settings)", variable=self.usb_top, command=lambda: self.save(
            lambda c: c.update(usb_on_top=self.usb_top.get()))).pack(anchor="w")
        ttk.Separator(f).pack(fill="x", pady=12)
        ttk.Label(f, text="Desktop notifications are not supported on Windows.").pack(anchor="w")

    def tell(self, command):
        if not tell_program(command):
            messagebox.showinfo("Desk Knob", "The knob program is not running.")

    def send_wifi(self):
        name, password = self.ssid.get().strip(), self.password.get()
        if name and "\t" not in name + password:
            self.tell(f"wifi {name}\t{password}")


if __name__ == "__main__":
    Settings().mainloop()
