#!/usr/bin/env python3
"""The setup window on Windows: a new knob gets its firmware, Wi-Fi and place, and if wanted the program for a Bluetooth speaker.
The same steps as on Linux (host/knob_setup_window.py); host/knob_setup.py does the work and has the words."""
import os
import sys
import threading
import time
import tkinter as tk
from tkinter import ttk

HERE = os.path.dirname(os.path.abspath(__file__))
for path in (HERE, os.path.join(HERE, "..", "host")):
    if os.path.exists(os.path.join(path, "knob_config.py")):
        sys.path.insert(0, path)
        break

import knob_config  # noqa: E402
import knob_setup as setup  # noqa: E402

WHITE, INK, GREY, RED = "#ffffff", "#1f2126", "#5f636b", "#b3261e"


class Setup(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title("Set up a knob")
        self.configure(bg=WHITE)
        self.geometry("520x600")
        self.minsize(460, 560)
        try:
            self.iconbitmap(default=os.path.join(HERE, "desk-knob.ico"))
        except tk.TclError:
            pass  # only Windows takes this kind
        family = "Segoe UI" if os.name == "nt" else "sans-serif"
        self.fonts = {"title": (family, 18, "bold"), "text": (family, 10), "bold": (family, 10, "bold")}
        style = ttk.Style(self)
        for name in ("TFrame", "TLabel", "TCheckbutton", "TRadiobutton"):
            style.configure("W." + name, background=WHITE, foreground=INK, font=self.fonts["text"])
        style.configure("W.TButton", font=self.fonts["text"], padding=(14, 5))
        self.busy, self.step, self.frame, self.speaker_done, self.others, self.pictures = False, None, None, False, set(), {}
        self.protocol("WM_DELETE_WINDOW", self.closing)
        self.go("connect")
        self.after(700, self.look)

    # ---- pages: a picture, a title, text, whatever the step needs, and the buttons at the bottom
    def picture(self, name):
        if name not in self.pictures:
            path = next((p for p in (os.path.join(HERE, name), os.path.join(HERE, "..", "host", name)) if os.path.exists(p)), None)
            self.pictures[name] = tk.PhotoImage(file=path) if path else None
        return self.pictures[name]

    def go(self, step):
        self.step, self.since, self.shown = step, time.monotonic(), None
        if self.frame:
            self.frame.destroy()
        self.frame = page = ttk.Frame(self, style="W.TFrame", padding=(28, 20))
        page.pack(fill="both", expand=True)
        self.buttons = ttk.Frame(page, style="W.TFrame")
        self.buttons.pack(side="bottom", pady=(10, 0))
        picture = {"connect": "setup-knob.png", "done": "setup-knob.png", "turn": "setup-turn.png", "back": "setup-turn.png"}.get(step)
        if picture and self.picture(picture):
            ttk.Label(page, image=self.picture(picture), style="W.TLabel").pack(pady=(0, 10))
        title, text = setup.TITLES[step]
        ttk.Label(page, text=title, style="W.TLabel", font=self.fonts["title"], wraplength=440, justify="center").pack()
        if text:
            ttk.Label(page, text=text, style="W.TLabel", wraplength=420, justify="center").pack(pady=(8, 0))
        self.body = ttk.Frame(page, style="W.TFrame")
        self.body.pack(fill="x", pady=(16, 0))
        self.status = tk.StringVar()
        self.status_label = ttk.Label(page, textvariable=self.status, style="W.TLabel", foreground=GREY, wraplength=420, justify="center")
        self.status_label.pack(pady=(12, 0))
        getattr(self, "page_" + step)()

    def button(self, label, action, main=False):
        b = ttk.Button(self.buttons, text=label, command=action, style="W.TButton", default="active" if main else "normal")
        b.pack(side="left", padx=5)
        if main:
            b.focus_set()
        return b

    def clear_buttons(self):
        for child in self.buttons.winfo_children():
            child.destroy()

    def look(self):
        if not self.busy and (tick := getattr(self, "look_" + self.step, None)):
            tick()
        self.after(700, self.look)

    def closing(self):
        if self.busy:
            self.bell()
            return
        self.destroy()

    def say(self, text, wrong=False):
        self.status.set(text)
        self.status_label.configure(foreground=RED if wrong else GREY)

    def field(self, label, value, show=""):
        row = ttk.Frame(self.body, style="W.TFrame")
        row.pack(fill="x", pady=3)
        ttk.Label(row, text=label, style="W.TLabel", width=12).pack(side="left")
        entry = ttk.Entry(row, textvariable=value, show=show, font=self.fonts["text"])
        entry.pack(side="left", fill="x", expand=True)
        return row, entry

    # ---- connect
    def page_connect(self):
        self.say("Waiting for the knob")

    def look_connect(self):
        what, self.board = setup.situation()
        seconds = time.monotonic() - self.since
        # A knob that just came: the program asks it first whether it runs Desk Knob, which takes a moment.
        if what == "other" and self.board.running and self.board.port != getattr(self, "seen_port", None):
            self.seen_port, self.seen_at = self.board.port, time.monotonic()
        if what == "none":
            self.seen_port = None
        if what == "other" and self.board.running and time.monotonic() - self.seen_at < 5:
            return self.say("Found a board. Looking at what runs on it")
        waited = seconds > 15
        if (what, waited) == self.shown:
            return
        self.shown = what, waited
        self.clear_buttons()
        self.say({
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

    def install_page(self, chip, save, about="It is the only way back. Takes a minute or two."):
        self.save = tk.BooleanVar(value=save)
        self.save_box = ttk.Checkbutton(self.body, text="Save the original program first", variable=self.save, style="W.TCheckbutton")
        self.save_text = tk.StringVar(value=about)
        if save:
            self.save_box.pack(anchor="w", padx=30)
            ttk.Label(self.body, textvariable=self.save_text, style="W.TLabel", foreground=GREY, wraplength=340).pack(anchor="w", padx=50)
        self.bar = ttk.Progressbar(self.body, maximum=1000)
        self.back_button = self.button("Back", lambda: self.go("connect" if chip == setup.MAIN else "speaker"))
        self.install_button = self.button("Install", lambda: self.install(chip), True)

    def install(self, chip):
        backup = setup.backup_path(chip) if self.save.get() else None
        self.busy, news, result = True, {}, []
        for w in (self.save_box, self.back_button, self.install_button):
            w.state(["disabled"])
        self.bar.pack(fill="x", padx=30, pady=(16, 0))

        def work():  # not a word to the window from here: Tk is for one thread
            try:
                board = next((b for b in setup.boards() if b.chip == chip), None)
                if not board:
                    raise setup.SetupError("The knob is gone. Plug it in again, and try once more.")
                setup.install(board, backup, lambda text, part: news.update(now=(text, part)))
                result.append(None)
            except setup.SetupError as e:
                result.append(str(e))
            except Exception as e:  # whatever it is, the window must not stay locked
                result.append(f"Something went wrong: {e}")

        def follow():
            if result:
                return done(result[0])
            if "now" in news:
                text, part = news["now"]
                self.say(text)
                self.bar["value"] = 1000 * part if part is not None else 0
            self.after(150, follow)

        def done(error):
            self.busy = False
            if error:
                self.say(error, wrong=True)
                self.bar.pack_forget()
                for w in (self.save_box, self.back_button, self.install_button):
                    w.state(["!disabled"])
                self.install_button.configure(text="Try again")
                if backup and os.path.exists(backup):
                    self.save.set(False)
                    self.save_text.set(f"Saved: {backup}")
            elif chip == setup.MAIN:
                self.go("wifi")
            else:
                self.speaker_done = True
                self.go("back")
        threading.Thread(target=work, daemon=True).start()
        follow()

    # ---- Wi-Fi
    def tell(self, command):
        if not setup.program_command(command):
            self.say("The Desk Knob program is not running, so the knob can't be reached.", wrong=True)

    def page_wifi(self):
        self.asked = self.sent = False
        self.networks = None
        self.name, self.password, self.choice = tk.StringVar(), tk.StringVar(), tk.StringVar()
        self.fields = self.body
        row = ttk.Frame(self.body, style="W.TFrame")
        ttk.Label(row, text="Network", style="W.TLabel", width=12).pack(side="left")
        self.box = ttk.Combobox(row, state="readonly", textvariable=self.choice, font=self.fonts["text"])
        self.box.pack(side="left", fill="x", expand=True)
        self.box.bind("<<ComboboxSelected>>", lambda _: self.wifi_fields())
        self.choice_row = row
        self.name_row, _ = self.field("Its name", self.name)
        self.password_row, entry = self.field("Password", self.password, "•")
        entry.bind("<Return>", lambda _: self.join())
        for r in (self.name_row, self.password_row):
            r.pack_forget()
        self.button("Skip", lambda: self.go("place"))
        self.next = self.button("Join", self.join, True)
        self.next.state(["disabled"])
        self.say("Waiting for the knob")

    def chosen(self):
        i = self.box.current()
        return self.networks[i] if self.networks and 0 <= i < len(self.networks) else None

    def wifi_fields(self):
        chosen = self.chosen()
        for r in (self.name_row, self.password_row):
            r.pack_forget()
        if chosen is None:
            self.name_row.pack(fill="x", pady=3)
        if chosen is None or chosen["locked"]:
            self.password_row.pack(fill="x", pady=3)

    def join(self):
        if self.networks is None:
            return
        chosen = self.chosen()
        name = chosen["name"] if chosen else self.name.get().strip()
        password = self.password.get() if chosen is None or chosen["locked"] else ""
        if not name or "\t" in name + password or len(name.encode()) > 32 or len(password.encode()) > 63:
            return self.say("That name or password can't be used.", wrong=True)
        self.sent, self.sent_at = name, time.monotonic()
        self.say("Connecting")
        self.tell(f"wifi {name}\t{password}")

    def look_wifi(self):
        self.tell("device")
        d = knob_config.device()
        wifi = d.get("wifi") or {}
        if not (d["connected"] and d["settings"]):
            if time.monotonic() - self.since > 12:
                self.say("Is the knob's screen still dark? Unplug it and plug it in again.")
            return
        if not self.asked:
            self.asked, self.scans = True, d.get("scans", 0)
            if wifi.get("state") != 3:
                self.say("Looking for networks")
                if not wifi.get("on"):
                    self.tell("set wifi\t1")
                self.tell("set scan\t1")
        state = wifi.get("state") if wifi.get("on") else 0
        if state == 3 and (not self.sent or wifi.get("name") == self.sent):
            if self.shown != "connected":
                self.shown = "connected"
                self.body.pack_forget()
                self.say(f"Connected to {wifi.get('name')}")
                self.clear_buttons()
                self.button("Next", lambda: self.go("place"), True)
            return
        networks = d.get("networks") or []
        if self.networks != networks and (networks or d.get("scans", 0) != self.scans or time.monotonic() - self.since > 20):
            kept = self.choice.get()
            self.networks = networks
            names = [n["name"] for n in networks] + ["Another one"]
            self.box.configure(values=names)
            self.box.current(names.index(kept) if kept in names else 0)
            self.choice_row.pack(fill="x", pady=3)
            self.next.state(["!disabled"])
            self.wifi_fields()
            if not self.sent:
                self.say("")
        if self.sent and time.monotonic() - self.sent_at > 3 and (state == 4 or time.monotonic() - self.sent_at > 40):
            self.say(f"The knob can't connect to {self.sent}. Check the password and try again.", wrong=True)

    # ---- clock and weather
    def page_place(self):
        settings = knob_config.device().get("settings") or {}
        self.city = tk.StringVar(value=(settings.get("place", "").split(" ", 2) + ["", ""])[2] if settings.get("place") else "")
        row, entry = self.field("City", self.city)
        ttk.Button(row, text="Search", command=self.search).pack(side="left", padx=(6, 0))
        entry.bind("<Return>", lambda _: self.search())
        ttk.Label(self.body, text="Leave it empty and press Search for automatic.", style="W.TLabel", foreground=GREY).pack(anchor="w")
        self.results = tk.Listbox(self.body, height=5, relief="flat", highlightthickness=1, highlightbackground="#d5d7dc", font=self.fonts["text"], activestyle="none")
        self.results.bind("<<ListboxSelect>>", self.pick)
        self.found = []
        self.options = ttk.Frame(self.body, style="W.TFrame")
        self.options.pack(fill="x", pady=(12, 0))
        self.flags = {}
        for name, text in (("fahrenheit", "Fahrenheit and mph"), ("time24", "24-hour clock")):
            value = self.flags[name] = tk.BooleanVar(value=settings.get(name) == "1")
            ttk.Checkbutton(self.options, text=text, variable=value, style="W.TCheckbutton", command=lambda n=name: self.tell(f"set {n}\t{int(self.flags[n].get())}")).pack(anchor="w", pady=2)
        self.button("Next", lambda: self.go("speaker"), True)

    def search(self):
        name, answer = self.city.get().strip(), []
        self.results.pack_forget()
        if not name:
            self.tell("set place\t")
            return self.say("The knob finds its place by itself.")
        self.say("Searching")

        def work():
            try:
                answer.append((knob_config.find_places(name), None))
            except Exception as e:
                answer.append(([], str(e)))

        def follow():
            if self.step != "place":
                return
            if not answer:
                return self.after(150, follow)
            self.found, error = answer[0]
            self.say(f"Search failed: {error}" if error else "" if self.found else f"No place called “{name}” found", wrong=bool(error))
            self.results.delete(0, "end")
            self.results.insert("end", *[p[0] for p in self.found])
            if self.found:
                self.results.pack(fill="x", pady=(8, 0), before=self.options)
        threading.Thread(target=work, daemon=True).start()
        follow()

    def pick(self, _):
        pick = self.results.curselection()
        if not pick or pick[0] >= len(self.found):
            return
        place = self.found[pick[0]]
        self.results.pack_forget()
        self.city.set(place[0].split(",")[0])
        self.tell(f"set place\t{knob_config.place_value(*place)}")
        self.say(f"The weather is for {place[0]}.")

    # ---- the second chip
    def page_speaker(self):
        self.button("Not now", lambda: self.go("done"))
        self.button("Set it up", lambda: self.go("turn"), True)

    def page_turn(self):
        self.others = {b.port for b in setup.boards() if b.chip == setup.SPEAKER}
        self.install_page(setup.SPEAKER, True, "It makes the knob a Bluetooth speaker for a phone. Takes a minute or two.")
        self.install_button.state(["disabled"])
        self.say("Waiting for you to turn it")

    def look_turn(self):
        what, _ = setup.second_situation(self.others)
        late = what == "none" and time.monotonic() - self.since > 25 and os.name == "nt"
        if (what, late) == self.shown:
            return
        self.shown = what, late
        self.install_button.state(["!disabled" if what == "ready" else "disabled"])
        self.say({"none": "Waiting for the knob" + (". If Windows does not see it, it may need the CH340 or CH343 driver from wch-ic.com." if late else ""),
                  "main": "Waiting for you to turn it", "ready": "That's it.", "denied": setup.DENIED,
                  "many": "Another board with the same USB chip is plugged in. Leave only the knob."}[what])

    def page_back(self):
        self.say("Waiting for you to turn it back")

    def look_back(self):
        if any(b.chip == setup.MAIN for b in setup.boards()):
            self.go("done")

    # ---- the end
    def page_done(self):
        for a, b in ([setup.SPEAKER_TIP] if self.speaker_done else []) + setup.TIPS:
            row = ttk.Frame(self.body, style="W.TFrame")
            row.pack(fill="x", padx=20, pady=3)
            ttk.Label(row, text=a, style="W.TLabel", font=self.fonts["bold"], width=18).pack(side="left")
            ttk.Label(row, text=b, style="W.TLabel", foreground=GREY).pack(side="left")
        self.button("Close", self.closing, True)


if __name__ == "__main__":
    Setup().mainloop()
