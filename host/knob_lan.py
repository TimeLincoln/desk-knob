"""The wireless way between the PC program and the knob, for when the knob is on the same network and not plugged in.

The knob asks the network who is there (UDP broadcast "DESKKNOB?"), each PC answers "DESKKNOB <id> <port>\\t<name>", and the knob connects to
the one it is told to use. The connection is TLS with a key that the knob was given over USB ("LK <id> <port> <key>\\t<name>"): without that
key neither side can read it or pretend to be the other. Inside are the same lines as over USB.
"""
import json
import os
import queue
import re
import secrets
import select
import socket
import ssl
import threading
import time

PORT = int(os.environ.get("KNOB_LAN_PORT", 47812))
FILE = os.environ.get("KNOB_LAN_FILE", os.path.expanduser("~/.config/desk-knob-link.json"))
CIPHERS = "ECDHE-PSK-CHACHA20-POLY1305:ECDHE-PSK-AES128-CBC-SHA256"


def identity():
    """This PC's id and key, made the first time."""
    try:
        with open(FILE) as f:
            d = json.load(f)
        if re.fullmatch(r"[0-9a-f]{16}", d["id"]) and re.fullmatch(r"[0-9a-f]{64}", d["key"]):
            return d["id"], d["key"]
    except (OSError, ValueError, KeyError, TypeError):
        pass
    d = {"id": secrets.token_hex(8), "key": secrets.token_hex(32)}
    os.makedirs(os.path.dirname(FILE), exist_ok=True)
    with open(os.open(FILE, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w") as f:
        json.dump(d, f)
    return d["id"], d["key"]


def name():
    return re.sub(r"[^\x20-\x7e]", "", socket.gethostname().split(".")[0])[:31] or "Computer"


def available():
    return hasattr(ssl.SSLContext, "set_psk_server_callback")  # Python 3.13


class Lan:
    def __init__(self, allowed=lambda: True):
        self.allowed = allowed  # turned off: nothing is answered
        self.id, self.key = identity()
        self.waiting = queue.Queue(1)  # a connected knob, as the end of a socket pair
        self.context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.context.maximum_version = ssl.TLSVersion.TLSv1_2
        self.context.set_ciphers(CIPHERS)
        self.context.set_psk_server_callback(lambda who: bytes.fromhex(self.key) if who == self.id else b"")
        for job in (self.answer, self.listen):
            threading.Thread(target=self.forever, args=(job,), daemon=True).start()

    def pairing_line(self):
        return f"LK {self.id} {PORT} {self.key}\t{name()}\n"

    def take(self):
        """A knob that connected, as a file descriptor to read and write, or None."""
        try:
            return self.waiting.get_nowait().detach()
        except queue.Empty:
            return None

    @staticmethod
    def forever(job):
        said = None
        while True:
            try:
                job()
            except OSError as e:
                if str(e) != said:
                    said = str(e)
                    print(f"network: {e}", flush=True)
            time.sleep(10)

    def answer(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.bind(("", PORT))
            while True:
                data, who = s.recvfrom(100)
                if data.strip() == b"DESKKNOB?" and self.allowed():
                    s.sendto(f"DESKKNOB {self.id} {PORT}\t{name()}".encode(), who)

    def listen(self):
        with socket.create_server(("", PORT)) as server:
            while True:
                sock, _ = server.accept()
                if threading.active_count() > 40 or not self.allowed():
                    sock.close()
                    continue
                threading.Thread(target=self.serve, args=(sock,), daemon=True).start()

    def serve(self, sock):
        try:
            sock.settimeout(10)
            sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            tls = self.context.wrap_socket(sock, server_side=True)
        except (OSError, ValueError) as e:
            print(f"network: a knob could not connect: {e}", flush=True)
            return sock.close()
        ours, theirs = socket.socketpair()
        try:
            while not self.waiting.empty():  # one that nobody took: this one is newer
                self.waiting.get_nowait().close()
            self.waiting.put_nowait(theirs)
            pump(tls, ours)
        except (OSError, ValueError, queue.Empty, queue.Full):
            pass
        finally:
            ours.close()
            tls.close()


def pump(tls, plain):
    """Carries bytes both ways until one side closes."""
    tls.setblocking(False)
    plain.setblocking(False)
    to_knob, to_us = b"", b""
    heard = time.monotonic()
    while True:
        want_read = ([] if to_us else [tls]) + ([] if to_knob else [plain])
        want_write = ([tls] if to_knob else []) + ([plain] if to_us else [])
        if not tls.pending() or to_us:
            select.select(want_read, want_write, [], 5)
        if time.monotonic() - heard > 60:
            return  # the knob says something every few seconds
        if not to_us:
            try:
                to_us = tls.recv(16384)
                if not to_us:
                    return
                heard = time.monotonic()
            except (ssl.SSLWantReadError, ssl.SSLWantWriteError):
                pass
        if to_us:
            try:
                to_us = to_us[plain.send(to_us):]
            except BlockingIOError:
                pass
        if not to_knob:
            try:
                to_knob = plain.recv(4096)
                if not to_knob:
                    return
            except BlockingIOError:
                pass
        if to_knob:
            try:
                to_knob = to_knob[tls.send(to_knob):]
            except (ssl.SSLWantReadError, ssl.SSLWantWriteError):
                pass
