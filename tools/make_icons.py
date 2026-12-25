#!/usr/bin/env python3
"""Makes the apps' icons from ICON: the Windows .ico and the Android drawables (install.sh takes the SVG itself). To change the icon,
change ICON here and in install.sh, then: .venv/bin/python tools/make_icons.py    Needs rsvg-convert and Pillow.

The SVG is a side (M L A L Z), two ellipses turned by the same angle, and an arc, as the ones in art/ are."""
import io
import math
import os
import re
import subprocess
import xml.etree.ElementTree as ET
from PIL import Image

ICON = "art/desk-knob-45-right-30-leanback.svg"
os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))


def picture(size):
    png = subprocess.run(["rsvg-convert", "-w", str(size), ICON], check=True, capture_output=True).stdout
    return Image.open(io.BytesIO(png)).convert("RGBA")


sizes = [16, 24, 32, 48, 64, 128, 256]
pictures = [picture(n) for n in sizes]
pictures[-1].save("windows/desk-knob.ico", sizes=[(n, n) for n in sizes], append_images=pictures[:-1])

# Android shows a circle of 66 out of 108: the middle of the drawing goes to its middle, the farthest point stays inside
big = picture(512)
alpha = big.getchannel("A").point(lambda a: 255 * (a > 128))
x0, y0, x1, y1 = alpha.getbbox()
cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
px = alpha.load()
far = max(math.hypot(x - cx, y - cy) for y in range(y0, y1) for x in range(x0, x1) if px[x, y])
units = 128 / 512
k = 31.5 / (far * units)
move = 54 - cx * units * k, 54 - cy * units * k

shapes = [e.attrib for e in ET.parse(ICON).getroot()]
side, face, screen, arc = shapes


def oval(e):
    x, y, rx, ry = (float(e[n]) for n in ("cx", "cy", "rx", "ry"))
    turn = float(re.search(r"rotate\(([-\d.]+)", e.get("transform", "rotate(0")).group(1))
    dx, dy = rx * math.cos(math.radians(turn)), rx * math.sin(math.radians(turn))
    a, b = f"{x - dx:.2f},{y - dy:.2f}", f"{x + dx:.2f},{y + dy:.2f}"
    return f"M{a}A{rx},{ry} {turn} 0,1 {b}A{rx},{ry} {turn} 0,1 {a}Z"


def path(d, e, white=False):
    out = f'        <path android:pathData="{d}"'
    for svg, android in (("fill", "fillColor"), ("stroke", "strokeColor")):
        if e.get(svg, "none") != "none":
            out += f' android:{android}="{"#FFFFFF" if white else e[svg]}"'
    if "stroke" in e:
        out += f' android:strokeWidth="{e["stroke-width"]}"'
    if "stroke-linecap" in e:
        out += f' android:strokeLineCap="{e["stroke-linecap"]}"'
    return out + ' android:fillType="evenOdd" />\n'


def write(name, body):
    with open(f"android/app/src/main/res/drawable/{name}.xml", "w") as f:
        f.write(f'''<?xml version="1.0" encoding="utf-8"?>
<!-- Made by tools/make_icons.py from {ICON} -->
<vector xmlns:android="http://schemas.android.com/apk/res/android" android:width="108dp" android:height="108dp" android:viewportWidth="108" android:viewportHeight="108">
    <group android:scaleX="{k:.4f}" android:scaleY="{k:.4f}" android:translateX="{move[0]:.3f}" android:translateY="{move[1]:.3f}">
{body}    </group>
</vector>
''')


write("ic_launcher_foreground", path(side["d"], side) + path(oval(face), face) + path(oval(screen), screen) + path(arc["d"], arc))
# One colour, for themed icons: the side starts halfway down, so a gap keeps it apart from the face
ax, ay, bx, by, rx, ry, turn, _, _, ex, ey, fx, fy = map(float, re.findall(r"-?\d+\.?\d*", side["d"]))
gx, gy = (bx - ax) / 2, (by - ay) / 2
lower = f"M{ax + gx:.2f},{ay + gy:.2f}L{bx},{by}A{rx},{ry} {turn} 0,0 {ex},{ey}L{fx + gx:.2f},{fy + gy:.2f}A{rx},{ry} {turn} 0,1 {ax + gx:.2f},{ay + gy:.2f}Z"
write("ic_launcher_monochrome", path(oval(face) + oval(screen), {"fill": "x"}, True) + path(lower, {"fill": "x"}, True) + path(arc["d"], arc, True))
