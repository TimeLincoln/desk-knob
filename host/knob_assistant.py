#!/usr/bin/env python3
"""The assistant on the desk knob: the part that is the same for every coding agent. It hears a question from the knob, hands it to the
agent the user chose (knob_claude.py, ...), and passes on its answers, its sessions and what they ask permission for. One agent at a time:
"assistant" in ~/.config/desk-knob.json, "none" for none. knob_claude.py starts this (knob-claude.service).

Lines from the knob:                              Lines to the knob:
  KH                    hello: what is there?       KG <agent>\t<name>\t<colour, RRGGBB>   who it is; comes first
                                                    KS <state>\t<note>    idle, hearing, thinking, working, problem
  KA [session]          a question starts           KU <text>             what was heard
  KD <base64>           its sound, 16 kHz 16 bit    KT <n>\t<text>        the answer, in parts; part 0 starts a new one
  KE                    its end                     KE <parts>            the answer is complete
  KX                    never mind; stop              KP <id>\t<session>\t<tool>\t<1: all of it is shown>\t<parts>
  KN                    forget the conversation     KQ <id>\t<n>\t<text>  part of what KP asks permission for
  KL                    which sessions are there?   KL <count>           the sessions follow, then KJ
  KR [session]          its history, from now on    KH <session>\t<n>\t<text>  part of its history: turns, \x1d between them,
                        (none: no more)                                   each starts with u (the user) or a (the session)
  KI <session>          a question starts, to be    KV <session>\t<parts>    the history is complete
                        said to that session        KN <session>\t<note>     what became of what was said to it
  KF <session>          stop that one               KI <n>\t<session>\t<0 idle, 1 working, 2 waiting>\t<context %>\t<cost, cents>\t<1: can be stopped>\t<model>\t<name>
  KY <id> <1|0>         allow or deny               KW <id>\t<text>       what it is for, in the session's own words
                                                    KO <id>               no longer asked
                                                    KZ                    there is no assistant (any more)
In the texts \\x1e is a new line.

They come over USB, through knob_stats.py, or over Tailscale (TCP, on this computer's Tailscale address only). There the service first sends
"KC <random>" and the knob answers "KM <HMAC-SHA256 of it with the shared key, hex>"; the key only ever goes to the knob over USB
("KK <address> <port> <key>").

An agent is a class with id, name and color, and what the class Agent below has.
"""
import base64
import hashlib
import hmac
import importlib
import json
import os
import re
import secrets
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import wave

import knob_config

HOME = os.path.expanduser("~")
DATA = os.environ.get("KNOB_CLAUDE_DATA", f"{HOME}/.local/share/desk-knob")
RUN = os.environ.get("KNOB_CLAUDE_SOCKET", os.path.join(os.environ.get("XDG_RUNTIME_DIR", "/tmp"), "desk-knob-claude.sock"))
KEY_FILE = os.environ.get("KNOB_CLAUDE_KEY", f"{HOME}/.config/desk-knob-claude.json")
PORT = int(os.environ.get("KNOB_CLAUDE_PORT", 47811))
WHISPER = f"{HOME}/.local/share/desk-knob/whisper"
VOICE = f"{HOME}/.local/share/desk-knob/voice"  # Piper in env/, and a voice
RATE, LONGEST = 16000, 120  # seconds of one question
HISTORY = 6000              # bytes of a session's history
PART, SHOWN = 180, 1600     # characters in a part; the most of a command that is shown
AGENTS = {"claude": "knob_claude"}  # id: the module with its Agent


def tidy(text, most=4000):
    """Plain text for the knob: no markdown, new lines as \\x1e."""
    text = re.sub(r"```\w*\n?|\*\*|__|`", "", text)
    text = re.sub(r"^#+ *", "", text, flags=re.M)
    text = re.sub(r"^[-*] ", "\u2022 ", text, flags=re.M)
    text = re.sub(r"\n{3,}", "\n\n", text.strip())
    return "".join(c if c == "\x1e" or c.isprintable() else " " for c in text.replace("\n", "\x1e"))[:most]


TONE = "\x01tone "


def spoken(text):
    """An answer as it should be read aloud."""
    text = re.sub(r"```.*?(```|\Z)", "\n", text, flags=re.S)  # code is for the eyes
    text = re.sub(r"!?\[([^]]*)\]\([^)]*\)", r"\1", text)
    text = re.sub(r"https?://\S+", "a link", text)
    text = re.sub(r"^\s*\|?[-:| ]{4,}$", "", text, flags=re.M)
    text = re.sub(r"[`*#|\u2022]|__", " ", text)
    lines = [" ".join(line.lstrip("- ").split()) for line in text.splitlines()]
    return " ".join(line if line[-1] in ".!?:;," else line + "." for line in lines if any(c.isalnum() for c in line))


STEPS = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767]


def pack(sound, state):
    """Speech at a quarter of its size (IMA ADPCM), as src/adpcm.h unpacks it. state: [where the wave is, how large its steps are], kept between pieces."""
    at, step = state
    out, codes = bytearray(struct.pack("<hBB", at, step, 0)), []
    for (sample,) in struct.iter_unpack("<h", sound):
        s, off, code = STEPS[step], sample - at, 0
        if off < 0:
            code, off = 8, -off
        by = s >> 3
        for bit, part in ((4, s), (2, s >> 1), (1, s >> 2)):
            if off >= part:
                code, off, by = code | bit, off - part, by + part
        at = max(-32768, min(32767, at - by if code & 8 else at + by))
        step = max(0, min(88, step + (-1, -1, -1, -1, 2, 4, 6, 8)[code & 7]))
        codes.append(code)
    state[:] = at, step
    return bytes(out) + bytes(a | b << 4 for a, b in zip(codes[::2], codes[1::2]))


class Reading:
    """An answer read aloud for one knob, sent as it asks for more."""
    BLOCK = 720  # bytes in a line

    def __init__(self, link, text, small=False):
        self.link, self.wanted, self.over = link, threading.Semaphore(0), False
        self.state = [0, 0] if small else None  # packed, for the air
        threading.Thread(target=self.run, args=(text,), daemon=True).start()

    def more(self, count):
        self.wanted.release(max(1, min(count // self.BLOCK, 500)))

    def stop(self):
        self.over = True
        self.wanted.release()

    def run(self, text):
        out = None
        try:
            n, (rate, out) = 0, say_aloud(text)
            self.link.send(f"KP {rate}")
            while True:
                self.wanted.acquire()
                if self.over:
                    return
                block = out.stdout.read(self.BLOCK)
                if not block:
                    break
                if self.state:
                    block = pack(block.ljust(self.BLOCK, b"\0"), self.state)
                self.link.send(f"KW {n} {'*' if self.state else ''}{base64.b64encode(block).decode()}")
                n += 1
            self.link.send(f"KP end {n}")
        except (OSError, StopIteration, ValueError, KeyError) as e:
            print("reading aloud:", repr(e), flush=True)
            self.link.send("KP 0")
        finally:
            if out:
                out.kill()
                out.wait()


def say_aloud(text):
    """The sound's rate, and a program that writes the sound (16 bit, one channel) as it is made, on this computer."""
    if text.startswith(TONE):  # to listen for faults: a steady note, so everything else that is heard is one
        code = "import math,struct,sys\nfor i in range(22050*int(sys.argv[1])): sys.stdout.buffer.write(struct.pack('<h', int(8000*math.sin(i*2*math.pi*441/22050))))"
        return 22050, subprocess.Popen([sys.executable, "-c", code, text[len(TONE):]], stdout=subprocess.PIPE)
    model = next(os.path.join(VOICE, f) for f in sorted(os.listdir(VOICE)) if f.endswith(".onnx"))
    with open(model + ".json") as f:
        rate = json.load(f)["audio"]["sample_rate"]
    out = subprocess.Popen([f"{VOICE}/env/bin/python", "-m", "piper", "-m", model, "--output-raw"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    out.stdin.write(text.encode() + b"\n")
    out.stdin.close()
    return rate, out


def turns_text(turns, first=None):
    """The last turns [(the user's?, text)] as the knob wants them, and the one it starts with. That stays the same while there is room, so
    that what is being read stays where it is."""
    lines = [("u" if mine else "a") + tidy(text, 2500) for mine, text in turns]
    def fits(n, most):
        return sum(len(t.encode()) + 1 for t in lines[n:]) <= most
    start = next((n for n in range(len(lines)) if lines[n] == first and fits(n, HISTORY)), None)
    if start is None:
        start = next((n for n in range(len(lines)) if fits(n, HISTORY * 2 // 3)), max(len(lines) - 1, 0))
    return "\x1d".join(lines[start:]), lines[start] if lines else None


def exact(text):
    """A command as it is: whatever might look like something else, or like nothing, is written out."""
    return "".join("\x1e" if c == "\n" else c if " " <= c <= "~" else "\\t" if c == "\t" else f"\\u{{{ord(c):x}}}" for c in text)


def parts(text):
    """Pieces that fit the knob's lines: at most PART bytes."""
    out, size = [""], 0
    for c in text:
        size += len(c.encode())
        if size > PART:
            out.append("")
            size = len(c.encode())
        out[-1] += c
    return out


def key():
    try:
        with open(KEY_FILE) as f:
            return json.load(f)["key"]
    except (OSError, ValueError, KeyError):
        new = secrets.token_hex(32)
        with open(os.open(KEY_FILE, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w") as f:
            json.dump({"key": new}, f)
        return new


def tailscale_address():
    try:
        out = subprocess.run(["tailscale", "ip", "-4"], capture_output=True, text=True, timeout=5).stdout.split()
        return out[0] if out else None
    except (OSError, subprocess.TimeoutExpired):
        return None


def session_lines(found):
    """The sessions for the knob: the ones that wait first, then the ones at work."""
    found = sorted(found, key=lambda s: (-s["state"], s["name"].lower()))[:12]
    return [f"KL {len(found)}"] + ["\t".join((f"KI {i}", s["key"], str(s["state"]), str(s["context"]), str(s["cents"]), str(int(s["can_stop"])), tidy(s["model"], 20),
                                              tidy(s["name"], 44))) for i, s in enumerate(found)] + ["KJ"]


class Link:
    """One way to the knob."""
    def __init__(self, service, sock, name):
        self.service, self.sock, self.name, self.lock = service, sock, name, threading.Lock()

    def send(self, line):
        try:
            with self.lock:
                self.sock.sendall(line.encode() + b"\n")
        except OSError:
            self.close()

    def close(self):
        try:
            self.sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass


class Asked:
    """A session waits for permission. decide(allow) tells the agent."""
    def __init__(self, session, tool, why, text, decide):
        self.id, self.session, self.tool, self.decide = secrets.token_hex(4), session, tool, decide
        self.why = tidy(str(why), 170).replace("\x1e", " ")
        text = exact(text)
        self.whole = len(text) <= SHOWN
        self.parts = parts(text[:SHOWN])

    def lines(self):
        yield f"KP {self.id}\t{exact(self.session)[:40]}\t{exact(self.tool)[:40]}\t{int(self.whole)}\t{len(self.parts)}"
        yield f"KW {self.id}\t{self.why}"
        for i, text in enumerate(self.parts):
            yield f"KQ {self.id}\t{i}\t{text}"


class Agent:
    """What the service wants of an agent. It answers with service.show(state, note), service.give(text), and service.request(Asked)."""
    id, name, color = "", "", "FFBFAC"

    def __init__(self, service):
        self.service = service

    def find(self):
        """The sessions: [{key: 8 hex digits, name, state: 0 idle, 1 working, 2 waiting, context: %, cents, model, can_stop}], -1 for what is
        not known. None if it could not look."""
        return []

    def changed(self):
        """Something that differs when it is worth looking again."""
        return 0

    def stop_session(self, session):
        pass

    def history(self, session):
        """What was said in it: [(True for the user, text)], the newest last. None if it can't be told."""
        return None

    def tell(self, session, text):
        """Says that to the session, as the user. Returns a few words for the knob on what became of it."""
        return "Can't speak to this one"

    def ask(self, text):
        """A question; comes back at once, the answer follows."""

    def stop(self):
        """Stop answering; the conversation stays."""

    def forget(self):
        """Stop, and start a new conversation with the next question."""

    def close(self):
        self.stop()


class Service:
    def __init__(self):
        self.aloud, self.to_say, self.aloud_to, self.saying = "", None, {}, threading.Lock()  # the answer in words to be read aloud; for which knob it is being read
        self.how = ""  # what the knob told of the last one
        self.lock = threading.RLock()
        self.links, self.asked = [], {}
        self.state, self.note, self.heard, self.answer = "idle", "", "", ""
        self.sound, self.sound_from = None, None
        self.agent = None
        self.listed, self.listed_at, self.listed_lines, self.listing = [], 0, [], threading.Lock()
        self.about = ""  # the session a question is about
        self.direct = None  # the session it is said to, instead of to the agent
        self.reading, self.sending = {}, threading.Lock()  # link: [the session whose history it shows, the turn that starts with, the last text]
        self.turn = 0  # answers to questions before the last "never mind" are dropped

    def say(self, line):
        for link in list(self.links):
            link.send(line)

    def show(self, state, note=""):
        with self.lock:
            self.state, self.note = state, note
        self.say(f"KS {state}\t{note}")

    def answer_lines(self):
        given = parts(self.answer)
        return [f"KT {i}\t{p}" for i, p in enumerate(given)] + [f"KE {len(given)}"]

    def give(self, text):
        self.answer, self.aloud = tidy(text), "" if re.fullmatch(r"\s*Sent to [^.\n]{1,80}\.?\s*", text) else spoken(text)  # only that it was sent: to see, not to hear
        for line in self.answer_lines():
            self.say(line)

    def say_this(self, text):
        """Has a text read aloud, after what is being read now, and tells how that went."""
        with self.saying:
            how = self.say_once(text)
            return self.say_once(text) if how.startswith("failed") else how

    def say_once(self, text):
        self.to_say = text if text.startswith(TONE) else spoken(text)
        for n in range(900):  # a knob that is still saying something, or is busy, doesn't take it up: asked again
            if n % 10 == 0:
                self.say("KP go")
            time.sleep(0.1)
            if self.to_say is None:
                break
        else:
            self.to_say = None
            return "nobody is listening: no knob, no speaker, or it is busy"
        self.how = "no word from the knob"
        for _ in range(1800):
            time.sleep(0.1)
            if not self.aloud_to:
                break
        return self.how

    # the list of sessions
    def look(self, most_age=4):
        """Finds the sessions again if the last look is older than that, and tells every knob if something changed."""
        with self.listing:
            agent = self.agent
            if not agent or (time.monotonic() - self.listed_at < most_age and self.listed_lines):
                return
            found = agent.find()
            if found is None or agent is not self.agent:
                return
            lines = session_lines(found)
            self.listed, self.listed_at = found, time.monotonic()
            changed, self.listed_lines = lines != self.listed_lines, lines
        if changed:
            for line in lines:
                self.say(line)

    def watch(self):
        """Looks when the agent has news of a session, while there is a knob to tell; and whether another agent was chosen."""
        seen, stamp = None, knob_config.stamp()
        while True:
            time.sleep(1)
            if knob_config.stamp() != stamp:
                stamp = knob_config.stamp()
                self.choose()
            agent = self.agent
            if not self.links or not agent:
                continue
            for link in list(self.reading):
                self.send_history(link)
            now = (agent, agent.changed())
            if (now != seen and time.monotonic() - self.listed_at > 4) or time.monotonic() - self.listed_at > 60:
                seen = now
                self.look()

    def session_of(self, key):
        return next((s for s in self.listed if s["key"] == key), None)

    def send_history(self, link):
        with self.sending:
            open_, agent = self.reading.get(link), self.agent
            if link not in self.links:
                self.reading.pop(link, None)
                return
            s = self.session_of(open_[0]) if open_ else None
            if not s or not agent:
                return
            try:
                turns = agent.history(s)
            except (OSError, ValueError) as e:
                print("history:", e, flush=True)
                return
            text, open_[1] = turns_text(turns or [], open_[1])
            if text == open_[2]:
                return
            open_[2] = text
            given = parts(text)
            for i, p in enumerate(given):
                link.send(f"KH {s['key']}\t{i}\t{p}")
            link.send(f"KV {s['key']}\t{len(given)}")

    def tell(self, session, sound, turn):
        note = lambda text: self.say(f"KN {session['key']}\t{text}")
        if len(sound) < RATE:
            return note("")
        note("Listening back")
        try:
            text = hear(sound, self.agent.name if self.agent else "", [s["name"] for s in self.listed])
            if turn != self.turn or not self.agent:
                return note("")
            note(self.agent.tell(session, " ".join(text.split())) if text.strip() else "I didn't hear anything")
        except (OSError, subprocess.SubprocessError) as e:
            print("telling:", e, flush=True)
            note("That did not work")

    def stop_session(self, key):
        s = self.session_of(key)
        if s and s["can_stop"] and self.agent:
            self.agent.stop_session(s)
            self.look(0)

    # what the knob says
    def hello(self, link):
        if not self.agent:
            return link.send("KZ")
        link.send(f"KG {self.agent.id}\t{self.agent.name}\t{self.agent.color}")
        link.send(f"KS {self.state}\t{self.note}")
        if self.heard:
            link.send(f"KU {self.heard}")
        if self.answer:
            for line in self.answer_lines():
                link.send(line)
        for a in list(self.asked.values()):
            for line in a.lines():
                link.send(line)
        for line in self.listed_lines:
            link.send(line)

    def line(self, link, line):
        what, rest = line[:2], line[3:]
        if what == "KH":
            self.hello(link)
        elif what == "KB":  # is this still here?
            link.send("KB")
        elif not self.agent:
            link.send("KZ")
        elif what == "KL":
            for line in self.listed_lines:
                link.send(line)
            threading.Thread(target=self.look, daemon=True).start()
        elif what == "KP":  # read the answer aloud; so many bytes more; or 0, enough
            now = self.aloud_to.get(link)
            if rest in ("", "small"):
                if now:
                    now.stop()
                text, self.to_say = self.to_say or self.aloud, None
                if text:
                    self.aloud_to[link] = Reading(link, text, rest == "small")
                else:
                    link.send("KP 0")
            elif now and rest.isdigit() and rest != "0":
                now.more(int(rest))
            elif now:  # "0" and how it went
                self.aloud_to.pop(link).stop()
                self.how = rest[2:]
                print("read aloud:", self.how, flush=True)
        elif what == "KF":
            threading.Thread(target=self.stop_session, args=(rest,), daemon=True).start()
        elif what == "KR":
            self.reading.pop(link, None)
            if self.session_of(rest):
                self.reading[link] = [rest, None, None]
                threading.Thread(target=self.send_history, args=(link,), daemon=True).start()
        elif what == "KI":
            self.direct = self.session_of(rest)
            self.sound, self.sound_from = bytearray() if self.direct else None, link
        elif what == "KA":
            self.sound, self.sound_from, self.direct = bytearray(), link, None
            about = self.session_of(rest)
            self.about = about["name"] if about else ""
            self.show("hearing")
        elif what == "KD" and self.sound is not None and link is self.sound_from:
            if len(self.sound) < LONGEST * RATE * 2:
                try:
                    self.sound += base64.b64decode(rest, validate=True)
                except ValueError:
                    pass
        elif what == "KE" and self.sound is not None and link is self.sound_from:
            sound, self.sound = bytes(self.sound), None
            self.turn += 1
            direct, self.direct = self.direct, None
            threading.Thread(target=self.tell if direct else self.question, args=(direct, sound, self.turn) if direct else (sound, self.turn), daemon=True).start()
        elif what == "KX":
            recording, self.sound = self.sound is not None, None
            if self.direct:
                self.direct = None
                return
            self.turn += 1
            if not recording and self.state in ("thinking", "working"):  # the stop button: the conversation goes on with the next question
                self.agent.stop()
                self.show("idle", "Stopped")
            else:
                self.show("idle")
        elif what == "KN":
            self.turn += 1
            self.agent.forget()
            self.heard, self.answer = "", ""
            self.show("idle")
        elif what == "KY":
            if m := re.fullmatch(r"([0-9a-f]{8}) ([01])", rest):
                with self.lock:
                    a = self.asked.get(m[1])
                if a and (a.whole or m[2] == "0"):  # what could not be shown in full can't be allowed from the knob
                    self.decide(a, m[2] == "1")

    def question(self, sound, turn):
        if len(sound) < RATE:  # half a second
            return self.show("idle")
        self.show("thinking", "Listening back")
        try:
            text = hear(sound, self.agent.name if self.agent else "", [s["name"] for s in self.listed])
        except (OSError, subprocess.SubprocessError) as e:
            print("hearing:", e, flush=True)
            return self.show("problem", "Speech recognition failed")
        if turn != self.turn:
            return
        if not text:
            return self.show("problem", "I didn't hear anything")
        self.heard = tidy(text, 300)
        self.say(f"KU {self.heard}")
        if agent := self.agent:
            agent.ask(f'(The user has the session "{self.about}" open on the screen, and most likely means that one.) {text}' if self.about else text)

    # permissions
    def request(self, a):
        with self.lock:
            self.asked[a.id] = a
        for line in a.lines():
            self.say(line)

    def withdraw(self, a):
        """It is no longer asked: answered at the computer, say."""
        with self.lock:
            gone = self.asked.pop(a.id, None)
        if gone:
            self.say(f"KO {a.id}")

    def decide(self, a, allow):
        with self.lock:
            if not self.asked.pop(a.id, None):
                return
        a.decide(allow)
        self.say(f"KO {a.id}")

    # which agent
    def choose(self):
        """Takes the agent the user chose. The knob is told if that is another one than before."""
        config = knob_config.load()
        if "assistant" not in config and importlib.import_module("knob_claude").connected():  # set up before there was a choice
            knob_config.change(lambda c: c.update(assistant="claude"))
            config = knob_config.load()
        want = config.get("assistant")
        if want not in AGENTS:
            want = ""
        if want == (self.agent.id if self.agent else ""):
            return
        old, self.agent = self.agent, None
        if old:
            old.close()
        self.turn += 1
        with self.lock:
            self.asked.clear()
            self.state, self.note, self.heard, self.answer, self.sound, self.about = "idle", "", "", "", None, ""
            self.listed, self.listed_at, self.listed_lines = [], 0, []
        if want:
            self.agent = importlib.import_module(AGENTS[want]).Agent(self)
        print("assistant:", want or "none", flush=True)
        self.say("KZ")
        for link in list(self.links):
            self.hello(link)

    # connections
    def serve_link(self, sock, f, name):
        link = Link(self, sock, name)
        with self.lock:
            self.links.append(link)
        print(name, "connected", flush=True)
        try:
            for line in f:
                self.line(link, line.decode(errors="ignore").rstrip("\r\n"))
        except (OSError, ValueError):
            pass
        with self.lock:
            self.links.remove(link)
        if link in self.aloud_to:
            self.aloud_to.pop(link).stop()
        if self.sound_from is link and self.sound is not None:
            self.sound = None
            self.show("idle")
        print(name, "gone", flush=True)

    def local(self, sock):
        with sock, sock.makefile("rb") as f:
            first = f.readline(4_000_000).decode(errors="ignore").strip()
            if first == "LINK":
                self.serve_link(sock, f, "usb")
            elif first == "KEY":  # for knob_stats.py, to give to the knob over USB
                sock.sendall(f"KK {tailscale_address() or '-'} {PORT} {key()}\n".encode())
            elif first.startswith("SAY "):  # from "knob_assistant.py say": on the knob's speaker
                sock.sendall((self.say_this(json.loads(first[4:])) + "\n").encode())
            elif first.startswith("HOOK "):
                try:
                    if self.agent and hasattr(self.agent, "hook"):
                        self.agent.hook(sock, json.loads(first[5:]))
                except ValueError:
                    pass

    def remote(self, sock, address):
        with sock, sock.makefile("rb") as f:
            sock.settimeout(10)
            nonce = secrets.token_hex(16)
            try:
                sock.sendall(f"KC {nonce}\n".encode())
                line = f.readline(200).decode(errors="ignore").strip()
            except OSError:
                return
            want = hmac.new(bytes.fromhex(key()), nonce.encode(), hashlib.sha256).hexdigest()
            if not hmac.compare_digest(line, "KM " + want):
                print("refused", address[0], flush=True)
                return time.sleep(1)
            sock.settimeout(None)
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_KEEPALIVE, 1)
            sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_KEEPIDLE, 20)
            sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_KEEPINTVL, 10)
            sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_KEEPCNT, 3)
            self.serve_link(sock, f, "tailscale")

    def tailscale(self):
        """Listens on this computer's Tailscale address, and nowhere else."""
        while True:
            address = tailscale_address()
            if not address:
                time.sleep(30)
                continue
            try:
                with socket.create_server((address, PORT)) as server:
                    print("listening on", address, PORT, flush=True)
                    while True:
                        sock, peer = server.accept()
                        if threading.active_count() > 60:
                            sock.close()
                            continue
                        threading.Thread(target=self.remote, args=(sock, peer), daemon=True).start()
            except OSError as e:
                print("tailscale:", e, flush=True)
                time.sleep(15)

    def run(self):
        if os.path.exists(RUN):
            os.unlink(RUN)
        server = socket.socket(socket.AF_UNIX)
        old = os.umask(0o177)  # only this user
        server.bind(RUN)
        os.umask(old)
        server.listen(16)
        self.choose()
        threading.Thread(target=self.tailscale, daemon=True).start()
        threading.Thread(target=self.watch, daemon=True).start()
        print("ready", flush=True)
        while True:
            sock, _ = server.accept()
            threading.Thread(target=self.local, args=(sock,), daemon=True).start()


def hear(sound, agent, names):
    """The words in 16 kHz 16 bit sound, on this computer."""
    names = ", ".join(names)[:600]
    model = next(p for p in (f"{WHISPER}/ggml-small.en.bin", f"{WHISPER}/ggml-base.en.bin") if os.path.exists(p))
    with tempfile.NamedTemporaryFile(suffix=".wav") as f:
        with wave.open(f, "wb") as w:
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(RATE)
            w.writeframes(sound)
        f.flush()
        out = subprocess.run([f"{WHISPER}/src/build/bin/whisper-cli", "-m", model, "-f", f.name, "-nt", "-np", "--prompt", f"To {agent}, about the sessions {names}."],
                             capture_output=True, text=True, timeout=60, check=True).stdout
    return " ".join(re.sub(r"\[[^]]*\]|\([^)]*\)", "", out).split())  # without [BLANK_AUDIO] and (noises)


def say_on_knob(text):
    """knob_assistant.py say <text>, or the text on standard input: the knob's speaker says it."""
    with socket.socket(socket.AF_UNIX) as c:
        c.connect(RUN)
        c.sendall(b"SAY " + json.dumps(text).encode() + b"\n")
        answer = c.makefile().readline().strip()
    print(answer)
    return 0 if answer.startswith("played") else 1


def main():
    if sys.argv[1:2] == ["say"]:
        sys.exit(say_on_knob(" ".join(sys.argv[2:]) or sys.stdin.read()))
    if sys.argv[1:2] == ["tone"]:  # for testing: a note of so many seconds
        sys.exit(say_on_knob(TONE + str(int(sys.argv[2]))))
    service = Service()

    def end(*_):
        if service.agent:
            service.agent.close()
        os._exit(0)
    signal.signal(signal.SIGTERM, end)
    try:
        service.run()
    except KeyboardInterrupt:
        end()


if __name__ == "__main__":
    main()
