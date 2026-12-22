"""Check the media commands against a pretend player. Run inside dbus-run-session."""
import sys, threading
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent.parent / "host"))
from gi.repository import Gio, GLib
import knob_stats

XML = """<node><interface name='org.mpris.MediaPlayer2.Player'>
<method name='PlayPause'/><method name='Next'/><method name='Previous'/>
<method name='Seek'><arg type='x' direction='in'/></method>
<method name='SetPosition'><arg type='o' direction='in'/><arg type='x' direction='in'/></method>
<property name='PlaybackStatus' type='s' access='read'/><property name='Metadata' type='a{sv}' access='read'/>
<property name='Position' type='x' access='read'/><property name='CanSeek' type='b' access='read'/>
</interface></node>"""
state = {"status": "Playing", "track": GLib.Variant("o", "/track/1")}
calls = []
def method(c, s, p, i, name, args, inv):
    calls.append((name, *args.unpack())); inv.return_value(None)
def prop(c, s, p, i, name):
    return {"PlaybackStatus": GLib.Variant("s", state["status"]), "Position": GLib.Variant("x", 83_400_000),
            "CanSeek": GLib.Variant("b", True),
            "Metadata": GLib.Variant("a{sv}", {"xesam:title": GLib.Variant("s", "Song\tX"), "xesam:artist": GLib.Variant("as", ["A", "B"]),
                                               "mpris:length": GLib.Variant("x", 245_000_000), "mpris:trackid": state["track"]})}[name]
server = Gio.DBusConnection.new_for_address_sync(Gio.dbus_address_get_for_bus_sync(Gio.BusType.SESSION),
    Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION)
server.register_object("/org/mpris/MediaPlayer2", Gio.DBusNodeInfo.new_for_xml(XML).interfaces[0], method, prop, None)
Gio.bus_own_name_on_connection(server, "org.mpris.MediaPlayer2.pretend", 0, None, None)
threading.Thread(target=GLib.MainLoop().run, daemon=True).start()
import time; time.sleep(0.3)
m = knob_stats.Media()
assert m.lines() == "M Song X\tA, B\nJ 83 245 1 1\n", m.lines()
m.control("play"); m.control("next"); m.seek(120)
state.update(status="Paused", track=GLib.Variant("s", "odd id"))
assert m.lines().endswith("J 83 245 0 1\n")
m.seek(90)
assert calls == [("PlayPause",), ("Next",), ("SetPosition", "/track/1", 120_000_000), ("Seek", 6_600_000)], calls
state["status"] = "Stopped"
assert m.lines() == "M \t\nJ -1 0 0 0\n"
m.control("play")
print("media ok")
