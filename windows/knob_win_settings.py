#!/usr/bin/env python3
"""Settings window for Desk Knob on Windows (opened from the tray icon). Uses the same settings file as the Linux app."""
import datetime
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import threading
import time
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

HERE = os.path.dirname(os.path.abspath(__file__))
for path in (HERE, os.path.join(HERE, "..", "host")):
    if os.path.exists(os.path.join(path, "knob_config.py")):
        sys.path.insert(0, path)
        break

import knob_config  # noqa: E402
import knob_update  # noqa: E402
import knob_version  # noqa: E402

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
        try:
            self.iconbitmap(default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "desk-knob.ico"))
        except tk.TclError:
            pass  # only Windows takes this kind
        self.geometry("460x560")
        self.config_data = knob_config.load()
        self.device, self.flags, self.shown = knob_config.device(), {}, {}
        tabs = ttk.Notebook(self)
        tabs.pack(fill="both", expand=True, padx=8, pady=8)
        for name, build in (("Weather", self.weather_tab), ("Timer and alarms", self.alarms_tab), ("Voice memos", self.memos_tab), ("Knob", self.knob_tab), ("Wi-Fi", self.wifi_tab), ("Bluetooth", self.bluetooth_tab), ("Updates", self.updates_tab)):
            frame = ttk.Frame(tabs, padding=12)
            tabs.add(frame, text=name)
            build(frame)
        self.poll_device()

    # The knob holds the settings. This window shows its last report and asks it for changes; it answers with a new report.
    def flag(self, f, text, name):
        value = self.flags[name] = tk.BooleanVar()
        ttk.Checkbutton(f, text=text, variable=value, command=lambda: self.tell(f"set {name}\t{int(value.get())}")).pack(anchor="w", pady=2)

    def poll_device(self):
        tell_program("device")
        now = knob_config.device()
        if now != self.device or not self.shown:
            self.device = now
            self.show_device()
        self.after(1500, self.poll_device)

    def fill(self, box, name, lines):
        """Replace a list only when it changed, so the choice in it stays."""
        if self.shown.get(name) != lines:
            self.shown[name] = lines
            box.delete(0, "end")
            box.insert("end", *lines)

    def show_device(self):
        d, wifi, bt = self.device, self.device.get("wifi") or {}, self.device.get("bluetooth") or {}
        values = {**d["settings"], "wifi": str(int(wifi.get("on", False))), "bt": str(int(bt.get("on", False))), "pairing": str(int(bt.get("pairing", 0) > 0))}
        for name, value in self.flags.items():
            value.set(values.get(name) == "1")
        self.units.set("celsius" if values.get("fahrenheit") == "0" else "fahrenheit")
        for name, box in self.waits.items():
            if self.shown.get(name) != values.get(name):
                self.shown[name] = values.get(name)
                box.current(knob_config.wait_choice(values, name))
        self.target.set("phone" if bt.get("phone") else "computer")
        if self.shown.get("alarms") != self.sorted_alarms():
            self.shown["alarms"] = self.sorted_alarms()
            self.show_alarms()
        place = knob_config.with_device(self.config_data, d["settings"]).get("place", "")
        if self.shown.get("place") != place:
            self.shown["place"] = place
            self.place.set(place)
        self.link.set("Connected. These settings are kept in the knob." if d["connected"] and d["settings"] else "The knob is not connected over USB.")
        state = {1: "no network chosen", 2: "connecting to", 3: "connected to", 4: "can't connect to"}.get(wifi.get("state"), "off") if wifi.get("on") else "off"
        self.wifi_text.set(f"Wi-Fi: {state} {wifi.get('name', '') if wifi.get('on') else ''}".strip())
        self.networks = d.get("networks") or []
        self.fill(self.network_list, "networks", [f"{'▂▄▆'[:n['bars']]}  {n['name']}{'' if n['locked'] else '  (open)'}" for n in self.networks])
        self.bt_text.set(f"Bluetooth: {'connected to ' + bt['peer'] if bt.get('peer') else 'on' if bt.get('on') else 'off'}"
                         + (f", visible for {bt['pairing']} s. Accept on the knob." if bt.get("pairing") else ""))
        self.bonds = bt.get("devices", [])
        self.fill(self.bond_list, "bonds", [b["name"] or b["address"] for b in self.bonds])

    def save(self, edit):
        self.config_data = knob_config.change(edit)

    # Weather and clock
    def weather_tab(self, f):
        ttk.Label(f, text="Weather comes from open-meteo.com, which is sent the city you pick.", wraplength=400).pack(anchor="w")
        self.place = tk.StringVar()
        row = ttk.Frame(f)
        row.pack(fill="x", pady=8)
        entry = ttk.Entry(row, textvariable=self.place)
        entry.pack(side="left", fill="x", expand=True)
        entry.bind("<Return>", lambda _: self.search())
        ttk.Button(row, text="Search", command=self.search).pack(side="left", padx=(6, 0))
        ttk.Button(row, text="Automatic", command=lambda: self.tell("set place\t")).pack(side="left", padx=(6, 0))
        self.results = tk.Listbox(f, height=5)
        self.results.pack(fill="x")
        self.results.bind("<<ListboxSelect>>", self.pick)
        self.found = []
        self.units = tk.StringVar(value="fahrenheit")
        ttk.Radiobutton(f, text="Fahrenheit and mph", variable=self.units, value="fahrenheit", command=self.set_units).pack(anchor="w", pady=(12, 0))
        ttk.Radiobutton(f, text="Celsius and kph", variable=self.units, value="celsius", command=self.set_units).pack(anchor="w")
        self.flag(f, "24-hour clock", "time24")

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
        self.tell(f"set place\t{knob_config.place_value(text, lat, lon)}")

    def set_units(self):
        self.tell(f"set fahrenheit\t{int(self.units.get() == 'fahrenheit')}")

    # Timer and alarms
    def alarms_tab(self, f):
        row = ttk.Frame(f)
        row.pack(fill="x")
        ttk.Label(row, text="Timer, minutes").pack(side="left")
        self.minutes = tk.IntVar(value=5)
        ttk.Spinbox(row, from_=1, to=99, width=5, textvariable=self.minutes).pack(side="left", padx=6)
        ttk.Button(row, text="Start", command=self.start_timer).pack(side="left")
        ttk.Separator(f).pack(fill="x", pady=12)
        ttk.Label(f, text="Alarms, kept in the knob, which rings them by itself").pack(anchor="w")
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
        return sorted(knob_config.alarms(self.config_data, self.device), key=lambda a: a["time"])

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
        if "alarms" in self.device["settings"]:  # in the knob, which answers with the new list
            if not self.device["connected"]:
                messagebox.showinfo("Desk Knob", "Connect the knob to change its alarms.")
            elif not old and len(self.sorted_alarms()) >= knob_config.MOST_ALARMS:
                messagebox.showinfo("Desk Knob", f"The knob has room for {knob_config.MOST_ALARMS} alarms.")
            elif new:
                self.tell("set alarm\t" + knob_config.alarm_value({**new, "id": old["id"] if old else 0}))
            else:
                self.tell(f"set alarmdel\t{old['id']}")
            return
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
            self.replace_alarm(alarm, {"time": t, "label": label.get().strip()[:42], "enabled": True,
                                       "days": [i for i, v in enumerate(days) if v.get()]})
            win.destroy()
        ttk.Button(top, text="Save", command=save).grid(row=4, column=0, columnspan=3, pady=6)

    # Voice memos, recorded on the knob: the program fetches one from its card when it is wanted
    def memos_tab(self, f):
        ttk.Label(f, text="Recorded on the knob by holding its screen. They stay on its card until you delete them here.", wraplength=400).pack(anchor="w")
        self.memo_list = tk.Listbox(f, height=12)
        self.memo_list.pack(fill="both", expand=True, pady=6)
        self.memos = []
        buttons = ttk.Frame(f)
        buttons.pack(fill="x")
        for text, action in (("Play", self.play_memo), ("Save as", self.save_memo), ("Delete", self.delete_memo), ("Refresh", self.refresh_memos)):
            ttk.Button(buttons, text=text, command=action).pack(side="left", padx=(0, 6))
        self.memo_status = tk.StringVar()
        ttk.Label(f, textvariable=self.memo_status).pack(anchor="w", pady=4)
        self.refresh_memos()

    def wait_for(self, ready, done, seconds=10):
        end = time.monotonic() + seconds

        def check():
            found = ready()
            if found or time.monotonic() > end:
                done(found)
            else:
                self.after(250, check)
        self.after(250, check)

    def refresh_memos(self):
        listing = os.path.join(knob_config.CACHE, "memos.json")
        since = time.time()
        if not tell_program("memo-list"):
            self.memo_status.set("The knob program is not running.")
            return

        def ready():
            try:
                if os.stat(listing).st_mtime >= since:
                    with open(listing) as f:
                        return json.load(f)["memos"] or [None]
            except (OSError, ValueError, KeyError):
                pass

        def show(found):
            self.memos = [m for m in found or [] if m]
            self.memo_list.delete(0, "end")
            for m in self.memos:
                seconds = max(0, m["size"] - 44) // 32000
                self.memo_list.insert("end", f"{self.memo_title(m['name'])}    {seconds // 60}:{seconds % 60:02}    {m['size'] // 1024} KB")
            self.memo_status.set("" if self.memos else "No memos." if found is not None else "Could not reach the knob.")
        self.wait_for(ready, show)

    def memo_title(self, name):
        m = re.fullmatch(r"(\d{4})-(\d\d)-(\d\d)_(\d\d)-(\d\d)-(\d\d)\.wav", name)
        if not m:
            return name
        when = datetime.datetime(*map(int, m.groups()))
        clock = when.strftime("%H:%M") if self.device["settings"].get("time24") == "1" else when.strftime("%I:%M %p").lstrip("0")
        return f"{when.strftime('%a %b')} {when.day}, {when.year}  {clock}"

    def selected_memo(self):
        pick = self.memo_list.curselection()
        return self.memos[pick[0]] if pick and pick[0] < len(self.memos) else None

    def fetch_memo(self, memo, done):
        path = os.path.join(knob_config.CACHE, "memos", memo["name"])
        if os.path.exists(path) and os.path.getsize(path) == memo["size"]:
            return done(path)
        if not tell_program(f"memo-get {memo['name']}"):
            self.memo_status.set("The knob program is not running.")
            return
        self.memo_status.set("Getting it from the knob ...")

        def ready():
            return "failed" if os.path.exists(path + ".failed") else path if os.path.exists(path) else None

        def arrived(found):
            if found in (None, "failed"):
                self.memo_status.set("The knob would not send it.")
            else:
                self.memo_status.set("")
                done(found)
        self.wait_for(ready, arrived, seconds=180)

    def play_memo(self):
        memo = self.selected_memo()
        if memo:
            self.fetch_memo(memo, os.startfile)

    def save_memo(self):
        memo = self.selected_memo()
        target = memo and filedialog.asksaveasfilename(initialfile=memo["name"], defaultextension=".wav")
        if target:
            self.fetch_memo(memo, lambda path: (shutil.copyfile(path, target), self.memo_status.set("Saved.")))

    def delete_memo(self):
        memo = self.selected_memo()
        if not memo or not messagebox.askyesno("Delete", f"Delete {self.memo_title(memo['name'])} from the knob's card?"):
            return
        if tell_program(f"memo-del {memo['name']}"):
            try:
                os.unlink(os.path.join(knob_config.CACHE, "memos", memo["name"]))
            except OSError:
                pass
            self.after(1500, self.refresh_memos)

    # The knob itself
    def knob_tab(self, f):
        self.link = tk.StringVar()
        ttk.Label(f, textvariable=self.link, wraplength=400).pack(anchor="w", pady=(0, 8))
        ttk.Button(f, text="Set up a knob", command=self.set_up).pack(anchor="w", pady=(0, 8))
        self.flag(f, "USB port on top", "usbtop")
        self.flag(f, "Claude usage on the clock", "usage")
        self.waits = {}
        for name, title, text in (("dim", "Auto-dim", "The screen dims when the knob has not been touched or turned for this long."),
                                  ("sleep", "Screen timeout on battery", "The knob then sleeps, off every link, until the screen is touched or an alarm rings.")):
            row = ttk.Frame(f)
            row.pack(fill="x", pady=(8, 0))
            ttk.Label(row, text=title).pack(side="left")
            box = self.waits[name] = ttk.Combobox(row, state="readonly", width=12, values=[t for _, t in knob_config.WAITS])
            box.pack(side="left", padx=8)
            box.bind("<<ComboboxSelected>>", lambda _, name=name, box=box: self.tell(f"set {name}\t{knob_config.WAITS[box.current()][0]}"))
            ttk.Label(f, text=text, wraplength=400).pack(anchor="w")
        ttk.Label(f, text="Desktop notifications are not supported on Windows.").pack(anchor="w", pady=12)

    def set_up(self):
        if getattr(sys, "frozen", False):
            subprocess.Popen([sys.executable, "--setup"])
        else:
            subprocess.Popen([sys.executable, os.path.join(HERE, "knob_win_setup.py")])

    def wifi_tab(self, f):
        self.wifi_text, self.networks = tk.StringVar(), []
        ttk.Label(f, textvariable=self.wifi_text, wraplength=400).pack(anchor="w")
        self.flag(f, "Wi-Fi on", "wifi")
        ttk.Label(f, text="Gives the knob its own time and weather. The password is kept on the knob and sent to nobody else.", wraplength=400).pack(anchor="w", pady=4)
        self.network_list = tk.Listbox(f, height=8, exportselection=False)
        self.network_list.pack(fill="x", pady=4)
        self.network_list.bind("<<ListboxSelect>>", self.pick_network)
        self.ssid, self.password = tk.StringVar(), tk.StringVar()
        for text, value, show in (("Network", self.ssid, ""), ("Password", self.password, "•")):
            row = ttk.Frame(f)
            row.pack(fill="x", pady=2)
            ttk.Label(row, text=text, width=10).pack(side="left")
            ttk.Entry(row, textvariable=value, show=show).pack(side="left", fill="x", expand=True)
        row = ttk.Frame(f)
        row.pack(anchor="w", pady=6)
        ttk.Button(row, text="Join", command=self.send_wifi).pack(side="left")
        ttk.Button(row, text="Look for networks", command=lambda: self.tell("set scan\t1")).pack(side="left", padx=6)
        ttk.Button(row, text="Forget", command=self.forget_wifi).pack(side="left")

    def pick_network(self, _):
        pick = self.network_list.curselection()
        if pick and pick[0] < len(self.networks):
            self.ssid.set(self.networks[pick[0]]["name"])

    def forget_wifi(self):
        if messagebox.askyesno("Forget", "Make the knob forget its network and password?"):
            self.tell("wifi-forget")

    def bluetooth_tab(self, f):
        self.bt_text, self.bonds, self.target = tk.StringVar(), [], tk.StringVar(value="computer")
        ttk.Label(f, textvariable=self.bt_text, wraplength=400).pack(anchor="w")
        self.flag(f, "Bluetooth on", "bt")
        self.flag(f, "Pairing mode (visible for two minutes)", "pairing")
        self.flag(f, "Prefer Bluetooth when USB is connected too", "btfirst")
        ttk.Label(f, text="Connects to").pack(anchor="w", pady=(10, 0))
        for value, text in (("computer", "A computer"), ("phone", "A phone")):
            ttk.Radiobutton(f, text=text, variable=self.target, value=value, command=self.change_target).pack(anchor="w")
        ttk.Label(f, text="Paired devices").pack(anchor="w", pady=(10, 0))
        self.bond_list = tk.Listbox(f, height=5, exportselection=False)
        self.bond_list.pack(fill="x", pady=4)
        ttk.Button(f, text="Forget the chosen one", command=self.forget_bond).pack(anchor="w")

    def change_target(self):
        now = "phone" if (self.device.get("bluetooth") or {}).get("phone") else "computer"
        if self.target.get() == now:
            return
        if messagebox.askyesno("Restart the knob?", "To change this, the knob restarts and removes its paired devices. Go on?"):
            self.tell(f"set btphone\t{int(self.target.get() == 'phone')}")
        else:
            self.target.set(now)

    def forget_bond(self):
        pick = self.bond_list.curselection()
        if pick and pick[0] < len(self.bonds):
            bond = self.bonds[pick[0]]
            if messagebox.askyesno("Forget", f"Forget {bond['name'] or bond['address']}? It has to be paired again to use the knob."):
                self.tell(f"set unbond\t{bond['address']}")

    # Updates: look on GitHub for a newer release, and install it when asked
    def updates_tab(self, f):
        ttk.Label(f, text="Checking sends GitHub a plain request for the latest release and nothing else about you. Nothing is installed until you press Install.",
                  wraplength=400).pack(anchor="w")
        ttk.Label(f, text=f"Installed version: {knob_version.VERSION}", font=("", 10, "bold")).pack(anchor="w", pady=(12, 4))
        self.check_button = ttk.Button(f, text="Check for updates", command=self.check_updates)
        self.check_button.pack(anchor="w")
        self.update_text = tk.StringVar()
        ttk.Label(f, textvariable=self.update_text, wraplength=400, justify="left").pack(anchor="w", pady=8)
        self.install_button = ttk.Button(f, text="Download and install", command=self.install_update)
        self.latest_info = None

    def check_updates(self):
        self.check_button.state(["disabled"])
        self.install_button.pack_forget()
        self.update_text.set("Checking...")

        def work():
            try:
                info, error = knob_update.latest(), None
            except OSError as e:
                info, error = None, str(e)
            self.after(0, self.show_update, info, error)
        threading.Thread(target=work, daemon=True).start()

    def show_update(self, info, error):
        self.check_button.state(["!disabled"])
        self.latest_info = info
        if error:
            self.update_text.set(f"Couldn't check: {error}")
        elif knob_update.is_newer(info):
            notes = "\n".join(line.strip("-* ") for line in info["notes"].splitlines()[:4] if line.strip())
            self.update_text.set(f"Version {info['version']} is available.\n{notes}")
            self.install_button.state(["!disabled"])
            self.install_button.pack(anchor="w")
        else:
            self.update_text.set("You have the latest version.")

    def install_update(self):
        info = self.latest_info
        if not info:
            return
        self.install_button.state(["disabled"])
        self.check_button.state(["disabled"])
        self.update_text.set("Downloading and installing...")

        def work():
            try:
                message, error = knob_update.install(info), False
            except (OSError, subprocess.SubprocessError, ValueError) as e:
                message, error = f"Update failed: {e}", True
            self.after(0, self.update_done, message, error)
        threading.Thread(target=work, daemon=True).start()

    def update_done(self, message, error):
        self.update_text.set(message)
        self.check_button.state(["!disabled"])
        if not error and os.name == "nt":
            self.after(1500, self.destroy)  # the installer restarts the program

    def tell(self, command):
        if not tell_program(command):
            messagebox.showinfo("Desk Knob", "The knob program is not running.")

    def send_wifi(self):
        name, password = self.ssid.get().strip(), self.password.get()
        if name and "\t" not in name + password:
            self.tell(f"wifi {name}\t{password}")
            self.password.set("")


if __name__ == "__main__":
    Settings().mainloop()
