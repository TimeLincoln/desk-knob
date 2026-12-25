#!/usr/bin/env python3
"""Checks the wireless link's PC side with a pretend knob, on its own port: python3 tools/test_lan.py"""
import os, socket, ssl, sys, tempfile, time
d = tempfile.mkdtemp()
os.environ.update(KNOB_LAN_PORT="47899", KNOB_LAN_FILE=d + "/k.json")
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "host"))
import knob_lan
lan = knob_lan.Lan()
assert os.stat(knob_lan.FILE).st_mode & 0o777 == 0o600 and knob_lan.identity() == (lan.id, lan.key)
time.sleep(0.3)
u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
u.settimeout(2)
u.sendto(b"DESKKNOB?", ("127.0.0.1", 47899))
assert u.recv(200).decode() == f"DESKKNOB {lan.id} 47899\t{knob_lan.name()}"
assert lan.key not in u.__repr__()


def knob(who, key):
    c = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    c.check_hostname, c.verify_mode, c.maximum_version = False, ssl.CERT_NONE, ssl.TLSVersion.TLSv1_2
    c.set_ciphers(knob_lan.CIPHERS)
    c.set_psk_client_callback(lambda hint: (who, bytes.fromhex(key)))
    return c.wrap_socket(socket.create_connection(("127.0.0.1", 47899), 3))


for who, key in ((lan.id, "00" * 32), ("0" * 16, lan.key), ("0" * 16, "")):
    try:
        knob(who, key or "00")
        sys.exit("a wrong key was accepted")
    except (ssl.SSLError, ConnectionError):
        pass
assert lan.take() is None
k = knob(lan.id, lan.key)
time.sleep(0.2)
fd = lan.take()
os.write(fd, b"S 1 2 3\n")
assert k.recv(100) == b"S 1 2 3\n"
k.sendall(b"MEDIA play\n")
assert os.read(fd, 100) == b"MEDIA play\n"
big, got = os.urandom(300000), b""
sent = 0
os.set_blocking(fd, False)
while len(got) < len(big):
    try:
        sent += os.write(fd, big[sent:sent + 4000]) if sent < len(big) else 0
    except BlockingIOError:
        pass
    got += k.recv(65536)
assert got == big
os.close(fd)
assert k.recv(10) == b""
print("lan ok, cipher", k.cipher()[0])
