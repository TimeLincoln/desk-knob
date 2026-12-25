#!/usr/bin/env python3
"""Tests choosing between computers with the real knob on USB and on the same Wi-Fi, using three pretend computers (two paired). Stop the
PC program first (systemctl --user stop knob-stats), then: .venv/bin/python tools/test_lan_knob.py"""
import glob, os, secrets, socket, ssl, sys, threading, time
import serial
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "host"))
import knob_lan
port = serial.Serial(glob.glob("/dev/serial/by-id/*Desk_Knob*")[0], 115200, timeout=0.1)
PCS = {n: {"id": secrets.token_hex(8), "key": secrets.token_hex(32), "port": 47820 + i, "got": b"", "sock": None} for i, n in enumerate(("test-a", "test-b", "test-c"))}
quiet = set()


def say(line, wait=0.4):
    port.reset_input_buffer()
    port.write(line.encode() + b"\n")
    time.sleep(wait)
    return next((x for x in port.read(20000).decode(errors="ignore").split("\n") if x.startswith("LAN linked")), "")


def answer():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("", 47812))
    while True:
        data, who = s.recvfrom(100)
        for n, p in PCS.items():
            if data == b"DESKKNOB?" and n not in quiet:
                s.sendto(f"DESKKNOB {p['id']} {p['port']}\t{n}".encode(), who)


def serve(n, p):
    c = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    c.maximum_version = ssl.TLSVersion.TLSv1_2
    c.set_ciphers(knob_lan.CIPHERS)
    c.set_psk_server_callback(lambda who: bytes.fromhex(p["key"]) if who == p["id"] else b"")
    server = socket.create_server(("", p["port"]))
    while True:
        s, _ = server.accept()
        try:
            if n in quiet:
                s.close()
                continue
            t = c.wrap_socket(s, server_side=True)
            t.settimeout(0.5)
            p["sock"] = t
            while n not in quiet:
                t.sendall(b"S 5 5 5 5\n")
                try:
                    d = t.recv(4096)
                    if not d:
                        break
                    p["got"] += d
                except TimeoutError:
                    pass
            t.close()
        except OSError as e:
            print(f"  {n}: {e!r}")


def until(name, seconds=22):
    start = time.time()
    while time.time() - start < seconds:
        r = say("LAN ?")
        part = next((x for x in r.split("[")[1:] if x.startswith("paired") and "connected" in x), "") if name is None else r
        if ("linked 1" in r and (name is None or f"link '{name}" in r or PCS[name]["sock"] and shown(r, name))):
            print(f"  ok after {time.time() - start:.1f} s")
            return r
    sys.exit(f"FAILED: {name}: {r}")


def shown(r, name):
    return order.index(name) == next((i for i, x in enumerate(x for x in r.split(" [")[1:] if x.startswith("paired")) if "connected" in x), -1) - before


threading.Thread(target=answer, daemon=True).start()
for n, p in PCS.items():
    threading.Thread(target=serve, args=(n, p), daemon=True).start()
before = say("LAN ?").count("[paired")
order = ["test-a", "test-b"]
try:
    for n in order:
        say(f"LK {PCS[n]['id']} {PCS[n]['port']} {PCS[n]['key']}\t{n}")
    say("LAN 1"); say("LAN m")
    print("chosen: b"); say(f"LAN c{PCS['test-b']['id']}"); until("test-b")
    print("chosen: a"); say(f"LAN c{PCS['test-a']['id']}"); r = until("test-a")
    time.sleep(2.5); r = say("LAN ?")
    print("the unpaired one is listed:", "[seen ]" in r); assert "[seen ]" in r
    PCS["test-a"]["got"] = b""; say("LAN k", 1); assert b"KEY e9" in PCS["test-a"]["got"], PCS["test-a"]["got"]; print("volume key arrived at a")
    print("a goes away; it was chosen, so b is not used"); quiet.add("test-a"); time.sleep(8); assert "linked 0" in say("LAN ?")
    print("automatic: b is used"); say("LAN c"); until("test-b")
finally:
    for n in order:
        say(f"LAN f{PCS[n]['id']}")
    say("LAN c"); say("LAN h")
    print(say("LAN 0"))
