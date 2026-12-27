"""Checks how the PC follows the knob's settings, without a knob: python3 tools/test_settings.py"""
import json, os, sys, tempfile
sys.dont_write_bytecode = True
home = tempfile.mkdtemp()
os.environ["HOME"] = os.environ["XDG_RUNTIME_DIR"] = home
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "host"))
import knob_config, knob_stats  # noqa: E402,E401

os.makedirs(os.path.dirname(knob_config.CONFIG))
json.dump({"clock": 24, "place": "Oslo, Norway", "latitude": 59.91, "longitude": 10.75, "alarms": []}, open(knob_config.CONFIG, "w"))
sent = []
d = knob_stats.Device(sent.append)
report = lambda t24, seen, place, extra=(): [f"CFG time24\t{t24}\t{seen}", "CFG fahrenheit\t1\t0", "CFG usbtop\t0\t1", "CFG usage\t1\t0", "CFG volume\t1\t0",  # noqa: E731
                                             "CFG notify\t1\t0", "CFG btfirst\t0\t0", "CFG links\tusb bluetooth wifi\t0", f"CFG place\t{place}\t{seen}", "CFG wifi\t1 3\tMy net 5",
                                             "CFG bt\t1 0 0", "CFG bond\taa:bb:cc:dd:ee:ff 1\tPixel", *extra, "CFG end"]
feed = lambda lines: [d.line(x.strip().encode()) for x in lines]  # noqa: E731
assert not knob_config.device()["connected"]
d.connected(True)
assert len(sent) == 2 and sent[0].startswith("HOST ") and sent[1] == "CFG?\n"
sent.clear()
assert all(feed(report(0, 0, "")))
assert sent == ["SET time24\t1\n", "SET place\t59.91 10.75 Oslo\n"], sent  # what this PC had, for a knob that never chose
sent.clear()
feed(report(1, 1, "59.91 10.75 Oslo"))
assert not sent
now = knob_config.device()
assert now["connected"] and now["wifi"] == {"on": True, "state": 3, "name": "My net 5"}, now
assert now["bluetooth"] == {"on": True, "phone": False, "pairing": 0, "peer": "", "devices": [{"address": "aa:bb:cc:dd:ee:ff", "connected": True, "name": "Pixel"}]}, now
c = knob_config.with_device(knob_config.load(), now["settings"])
assert (c["clock"], c["place"], c["latitude"], c["usb_on_top"], c["units"]) == (24, "Oslo", 59.91, False, "fahrenheit"), c
feed(report(0, 1, ""))  # changed on the knob: the knob wins over the file
c = knob_config.with_device(knob_config.load(), knob_config.device()["settings"])
assert c["clock"] == 12 and "latitude" not in c and not sent, c
d.connected(False), d.connected(True), sent.clear()
feed(report(0, 1, ""))
assert not sent  # chosen on the knob, so the file is not given again
feed(["NET 3 1\tHome", "NET 1 0\tCafe: free", "NET end"])
assert knob_config.device()["networks"] == [{"name": "Home", "bars": 3, "locked": True}, {"name": "Cafe: free", "bars": 1, "locked": False}]
sent.clear()
assert d.command("set wifi\t0") and d.command("device") and not d.command("set nonsense\t1") and not d.command("wifi-forget")
assert sent == ["SET wifi\t0\n", "CFG?\n"], sent
assert not d.line(b"MEDIA play")
assert knob_config.with_device({"clock": 24}, {}) == {"clock": 24}  # old firmware: as before
mine = [{"time": "07:30", "label": "Get up", "days": [0, 1, 2, 3, 4], "enabled": True}, {"time": "21:00", "label": "", "days": [], "enabled": False}]
knob_config.change(lambda c: c.update(alarms=mine))
d.connected(False), d.connected(True), sent.clear()
feed(report(0, 1, ""))  # older firmware: the PC keeps them
assert not sent and knob_config.alarms(knob_config.load(), knob_config.device()) == mine
d.connected(False), d.connected(True), sent.clear()
feed(report(0, 1, "", ["CFG alarms\t0\t0"]))
assert sent == ["SET alarm\t0 07:30 1 31 Get up\n", "SET alarm\t0 21:00 0 0\n"], sent
assert knob_config.load()["alarms"] == mine  # not gone before the knob has them
sent.clear()
feed(report(0, 1, "", ["CFG alarm\t1 07:30 1 31\tGet up", "CFG alarms\t1\t1"]))
assert not sent and knob_config.load()["alarms"] == mine[1:]
feed(report(0, 1, "", ["CFG alarm\t1 07:30 1 31\tGet up", "CFG alarm\t2 21:00 0 0\t", "CFG alarms\t2\t1"]))
assert not sent and knob_config.load()["alarms"] == []
assert knob_config.alarms(knob_config.load(), knob_config.device()) == [{"id": 1, **mine[0]}, {"id": 2, **mine[1]}]
assert d.command("set alarm\t2 21:15 1 64 Bins") and d.command("set alarmdel\t1") and sent == ["SET alarm\t2 21:15 1 64 Bins\n", "SET alarmdel\t1\n"], sent
feed(report(0, 1, "", ["CFG sleep\t600\t1", "CFG dim\t30\t1"]))
got = knob_config.device()["settings"]
assert [knob_config.WAITS[knob_config.wait_choice(got, name)][0] for name in ("sleep", "dim")] == [600, 30]
assert [knob_config.WAITS[knob_config.wait_choice({}, name)][0] for name in ("sleep", "dim")] == [300, 60]
sent.clear()
assert d.command("set sleep\t0") and d.command("set dim\t120") and sent == ["SET sleep\t0\n", "SET dim\t120\n"], sent
# Notifications: which are new, and which were closed on the computer
import json  # noqa: E402
n = knob_stats.Notifications.__new__(knob_stats.Notifications)
n.recent, n.calls, n.showing = {}, {}, {}
msg = lambda **m: json.dumps(m)  # noqa: E731
notify = lambda sender, cookie, title: msg(type="method_call", cookie=cookie, sender=sender, member="Notify", payload={"data": ["Mail", 0, "", title, "text", [], {}, -1]})  # noqa: E731
closing = lambda number, why: msg(type="signal", cookie=9, member="NotificationClosed", payload={"data": [number, why]})  # noqa: E731
answer = lambda to, cookie, number: msg(type="method_return", reply_cookie=cookie, destination=to, payload={"data": [number]})  # noqa: E731
assert n.message(notify(":1.5", 7, "One")) == "N Mail\tOne\ttext\n" and n.message(notify(":1.6", 7, "Two")) == "N Mail\tTwo\ttext\n"
assert [n.message(x) for x in (answer(":1.5", 7, 41), answer(":1.6", 7, 42), answer(":1.9", 1, 43), "rubbish", closing(41, 1), closing(99, 2))] == [None] * 6 and list(n.showing) == [41, 42]
class Sent:  # the program, with only what hand_over() uses
    fd, given, notes, config, lines = 1, {41}, n, {}, []
    send_whole = lambda self, line: self.lines.append(line)  # noqa: E731
p = Sent()
knob_stats.Program.hand_over(p)
assert p.lines == ["N Mail\tTwo\ttext\n"] and p.given == {41, 42}  # only what the knob does not have
p.given, p.lines = set(), []
assert n.message(closing(42, 2)) is None
knob_stats.Program.hand_over(p)
assert p.lines == ["N Mail\tOne\ttext\n"], p.lines  # not what was dismissed
now_s = int(__import__("time").time())
knob_stats.CLAUDE_USAGE = os.path.join(home, "u.json")
assert knob_stats.usage_known_line() is None  # no file: the knob keeps what it has
json.dump({"capturedAt": (now_s - 60) * 1000, "rateLimits": {"fiveHour": {"usedPercent": 33.6, "resetsAt": now_s + 100}, "sevenDay": None}}, open(knob_stats.CLAUDE_USAGE, "w"))
assert knob_stats.usage_known_line().rsplit(" ", 1)[0] == f"UL 34 {now_s + 100} -1 0 {now_s - 60}"
if len(sys.argv) > 1:  # also the window (needs GTK and a display)
    import time, socket, threading
    import knob_settings as ks
    s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM); s.bind(knob_config.SOCKET)
    got = []
    threading.Thread(target=lambda: [got.append(s.recv(300).decode()) for _ in iter(int, 1)], daemon=True).start()
    app = ks.App()
    def look():
        w = app.props.active_window
        assert w.link_row.get_subtitle() == "Connected", w.link_row.get_subtitle()
        assert len(w.wifi_rows) == 4 and len(w.bt_rows) == 1 and w.wifi_switch.get_active() and not w.switches["usbtop"].get_active()
        assert not [g for g in got if g.startswith("set")], got  # showing a report changes nothing
        w.switches["fahrenheit"].set_active(False)
        w.set_visible_page(w.wifi_grp.get_ancestor(ks.Adw.PreferencesPage))
        ks.GLib.timeout_add(700, finish)
    def finish():
        global result
        result = [g for g in got if g.startswith("set")]
        app.quit()
    ks.GLib.timeout_add(1500, look)
    app.run([])
    assert result == ["set fahrenheit\t0"], result
    print("window ok")
print("settings ok")
