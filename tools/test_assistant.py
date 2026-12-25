# The part of the assistant that every agent shares, with a pretend agent: python3 tools/test_assistant.py
import base64, math, os, struct, sys, tempfile, time
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "host"))
import knob_config
import knob_assistant as a

folder = tempfile.mkdtemp()
knob_config.CONFIG = os.path.join(folder, "c.json")


class Agent(a.Agent):
    id, name, color = "pretend", "Pretend", "102030"
    calls = []

    def find(self):
        one = {"context": 10, "cents": 5, "model": "M", "can_stop": True}
        return [{"key": "00000001", "name": "idle", "state": 0, **one}, {"key": "00000002", "name": "waits", "state": 2, **one, "can_stop": False}]

    def stop_session(self, s): self.calls.append(("stop session", s["name"]))
    said = [(True, "hello"), (False, "**hi**\nthere")]
    def history(self, s): return self.said
    def tell(self, s, text): self.calls.append(("tell", s["name"], text)); return "Sent"
    def ask(self, text): self.calls.append(("ask", text)), self.service.show("thinking")
    def stop(self): self.calls.append("stop")
    def forget(self): self.calls.append("forget")
    def close(self): self.calls.append("close")


class Knob:
    def __init__(self): self.got = []
    def send(self, line): self.got.append(line)
    def take(self):
        got, self.got = self.got, []
        return got


sys.modules["pretend"] = sys.modules[__name__]
a.AGENTS["pretend"] = "pretend"
a.hear = lambda sound, agent, names: "what is it doing"
s, k = a.Service(), Knob()
s.links.append(k)
knob_config.change(lambda c: c.update(assistant="none"))
s.choose()
s.line(k, "KH")
assert k.take() == ["KZ"]
knob_config.change(lambda c: c.update(assistant="pretend"))
s.choose()
assert k.take() == ["KZ", "KG pretend\tPretend\t102030", "KS idle\t"]
s.look()
got = k.take()
assert got[0] == "KL 2" and got[1].startswith("KI 0\t00000002\t2\t") and got[1].endswith("\twaits") and got[-1] == "KJ", got
s.look(0)
assert not k.take()  # the same as before
s.line(k, "KF 00000002"), s.line(k, "KF 00000001"), s.line(k, "KF nonsense")
time.sleep(.2)
assert Agent.calls == [("stop session", "idle")], Agent.calls
s.line(k, "KA 00000001"), s.line(k, "KD " + base64.b64encode(bytes(40000)).decode()), s.line(k, "KE")
time.sleep(.2)
assert Agent.calls[-1][0] == "ask" and '"idle"' in Agent.calls[-1][1] and Agent.calls[-1][1].endswith("what is it doing") and "KU what is it doing" in k.take()
s.line(k, "KX")
assert Agent.calls[-1] == "stop" and k.take() == ["KS idle\tStopped"]
s.give("one\ntwo")
assert k.take() == ["KT 0\tone\x1etwo", "KE 1"]
s.line(k, "KR 00000001")
time.sleep(.2)
assert k.take() == ["KH 00000001\t0\tuhello\x1dahi\x1ethere", "KV 00000001\t1"]
s.send_history(k)
assert not k.take()  # nothing new
Agent.said = Agent.said + [(True, "more")]
s.send_history(k)
assert k.take()[0].endswith("\x1dumore")
s.line(k, "KR"), s.send_history(k)
assert not k.take() and not s.reading
s.line(k, "KI 00000001"), s.line(k, "KD " + base64.b64encode(bytes(40000)).decode()), s.line(k, "KE")
time.sleep(.2)
assert Agent.calls[-1] == ("tell", "idle", "what is it doing") and k.take() == ["KN 00000001\tListening back", "KN 00000001\tSent"]
s.line(k, "KI 00000001"), s.line(k, "KX")
assert s.sound is None and not k.take()
long = [(n % 2 == 0, f"{n} " + "x" * 900) for n in range(20)]
text, first = a.turns_text(long)
assert len(text.encode()) <= a.HISTORY and text.endswith("x") and a.turns_text(long + [(True, "new")], first)[1] == first
answers = []
for text, press, want in (("ls", "1", [True]), ("ls", "0", [False]), ("x" * 5000, "1", [])):  # what is not shown in full can't be allowed
    answers.clear()
    asked = a.Asked("one", "Bash", "why", text, answers.append)
    s.request(asked), s.line(k, f"KY {asked.id} {press}")
    assert answers == want, (press, answers)
    s.withdraw(asked)
    assert k.take()[-1] == f"KO {asked.id}" and not s.asked
s.line(k, "KN")
assert Agent.calls[-1] == "forget" and not s.answer
# read aloud: only as much as is asked for
import subprocess
assert a.spoken("## Done\n\n- **one** `x`\n- see [this](http://a.b)\n```py\ncode\n```\n| a | b |\n|---|---|\nEnd?") == "Done. one x. see this. a b. End?"
sound = bytes(range(256)) * 10
a.say_aloud = lambda text: (22050, subprocess.Popen(["printf", "%b", "".join(f"\\x{b:02x}" for b in sound)], stdout=subprocess.PIPE))
s.give("**hi**"), k.take()
s.line(k, "KP"), time.sleep(0.3)
assert k.take() == ["KP 22050"]
s.line(k, "KP 1440"), time.sleep(0.3)
got = k.take()
assert [line.split()[:2] for line in got] == [["KW", "0"], ["KW", "1"]]
s.line(k, "KP 7200"), time.sleep(0.3)
got += k.take()
assert got[-1] == "KP end 4" and b"".join(base64.b64decode(line.split()[2]) for line in got[:-1]) == sound
s.line(k, "KP"), time.sleep(0.2), s.line(k, "KP 0")
assert not s.aloud_to
# packed for the air, and unpacked by the knob's own code
wave = b"".join(struct.pack("<h", int(9000 * math.sin(i * i / 90000) + 4000 * math.sin(i / 3))) for i in range(7200))
state = [0, 0]
packed = b"".join(a.pack(wave[i:i + 720], state) for i in range(0, len(wave), 720))
with tempfile.TemporaryDirectory() as d:
    subprocess.run(["c++", "-O1", "-o", f"{d}/t", os.path.join(os.path.dirname(os.path.abspath(__file__)), "test_adpcm.cpp")], check=True)
    back = subprocess.run([f"{d}/t"], input=packed, capture_output=True, check=True).stdout
one, two = (struct.unpack("<7200h", x) for x in (wave, back))
assert len(packed) * 3.9 < len(wave) and sum((x - y) ** 2 for x, y in zip(one, two)) * 100 < sum(x * x for x in one)
s.line(k, "KP small"), time.sleep(0.2), k.take(), s.line(k, "KP 720"), time.sleep(0.2)
assert len(base64.b64decode(k.take()[0].removeprefix("KW 0 *"))) == 184
s.line(k, "KP 0")
s.give("Sent to web app."), k.take(), s.line(k, "KP")
assert k.take() == ["KP 0"]
import threading
k.take(), threading.Timer(0.3, lambda: s.line(k, "KP")).start(), threading.Timer(1, lambda: s.line(k, "KP 0 played, 0 lost")).start()
assert s.say_this("**Hello**") == "played, 0 lost" and k.take()[0] == "KP go" and s.to_say is None
s.line(k, "KP 0"), time.sleep(0.2), k.take()
knob_config.change(lambda c: c.update(assistant="none"))
s.choose()
assert Agent.calls[-1] == "close" and s.agent is None and k.take()[-1] == "KZ"
print("assistant ok")
