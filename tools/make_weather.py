"""Generate the weather icon files for the knob's SD card (art/sd/weather/*.wxi) from the Meteocons SVGs in art/meteocons/line and /fill (MIT, by Bas Milius; art/meteocons/LICENSE).

Each SVG has SMIL animation, which is played here frame by frame (rsvg-convert draws one still frame): the loop for each icon is
chosen so it repeats cleanly (falling drops 1 s, the sun's 8 rays turn one eighth in 0.75 s, the storm flash 2 s). The slow 3 px bob
of the clouds is left out. Each file: \"WXI1\", size, frames, loop ms, picture shift x and y (16 byte header), then the frames' colours (RGB565, little
endian) and then their alphas. Copy art/sd/weather to /weather on the card with tools/sd_put.py (the knob loads them when it starts).
    python3 tools/make_weather.py [--png dir]"""
import io
import math
import struct
import subprocess
import sys
import xml.etree.ElementTree as ET
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).parent.parent
SIZE = 80
NS = "{http://www.w3.org/2000/svg}"
# name, loop length in seconds, frames, whether the cloud bob is skipped (always), speed: frames per second = frames / loop
ICONS = [("clear-day", 0.75, 8), ("clear-night", 3, 12), ("partly-cloudy-day", 0.75, 8), ("partly-cloudy-night", 3, 12), ("cloudy", 0, 1),
         ("fog", 0, 1), ("rain", 1, 12), ("sleet", 1, 12), ("snow", 1, 12), ("thunderstorms", 2, 12)]


def numbers(s):
    return [[float(v) for v in part.split()] for part in s.split(";")]


def bezier(spline, x):
    x1, y1, x2, y2 = (float(v) for v in spline.replace(",", " ").split())
    lo, hi = 0.0, 1.0
    for _ in range(30):  # solve for the curve parameter
        t = (lo + hi) / 2
        cx = 3 * (1 - t) ** 2 * t * x1 + 3 * (1 - t) * t * t * x2 + t ** 3
        lo, hi = (t, hi) if cx < x else (lo, t)
    t = (lo + hi) / 2
    return 3 * (1 - t) ** 2 * t * y1 + 3 * (1 - t) * t * t * y2 + t ** 3


def at(anim, t):
    """The value of one animate/animateTransform element at time t, as a list of numbers."""
    values = numbers(anim.get("values"))
    dur, begin = float(anim.get("dur").rstrip("s")), float(anim.get("begin", "0s").rstrip("s"))
    phase = ((t - begin) % dur) / dur
    n = len(values)
    times = [float(k) for k in anim.get("keyTimes").split(";")] if anim.get("keyTimes") else [i / (n - 1) for i in range(n)]
    splines = anim.get("keySplines").split(";") if anim.get("keySplines") else None
    for i in range(n - 1):
        if phase <= times[i + 1] or i == n - 2:
            f = (phase - times[i]) / (times[i + 1] - times[i]) if times[i + 1] > times[i] else 1
            f = min(max(f, 0), 1)
            if splines:
                f = bezier(splines[min(i, len(splines) - 1)], f)
            return [a + (b - a) * f for a, b in zip(values[i], values[i + 1])]
    return values[-1]


def frame(svg: Path, t: float) -> bytes:
    ET.register_namespace("", NS[1:-1])
    tree = ET.parse(svg)
    for el in tree.getroot().iter():
        kids = [c for c in el if c.tag in (NS + "animateTransform", NS + "animate")]
        for c in kids:
            el.remove(c)
        move, opacity = [], None
        for c in kids:
            if c.tag == NS + "animate" and c.get("attributeName") == "opacity":
                opacity = at(c, t)[0]
            elif c.get("type") == "translate" and c.get("values") == "0 0;0 -3;0 0":
                continue  # the cloud's slow bob
            elif c.get("type") == "translate":
                x, y = at(c, t)
                move.append(f"translate({x} {y})")
            elif c.get("type") == "rotate":
                a, cx, cy = at(c, t)
                move.append(f"rotate({a} {cx} {cy})")
        if move:
            el.set("transform", " ".join(move))
        if opacity is not None:
            el.set("opacity", str(opacity))
    return ET.tostring(tree.getroot())


def main():
    pngs = Path(sys.argv[sys.argv.index("--png") + 1]) if "--png" in sys.argv else None
    out = ROOT / "art/sd/weather"
    out.mkdir(parents=True, exist_ok=True)
    total = 0
    for style, name, loop, frames in [(s, *i) for s in ("line", "fill") for i in ICONS]:
        color, alpha = bytearray(), bytearray()
        x0, y0, x1, y1 = SIZE, SIZE, 0, 0  # where the picture is, over all its frames
        for i in range(frames):
            svg = frame(ROOT / f"art/meteocons/{style}/{name}.svg", loop * i / frames)
            png = subprocess.run(["rsvg-convert", "-w", str(SIZE), "-h", str(SIZE)], input=svg, capture_output=True, check=True).stdout
            if pngs:
                pngs.mkdir(parents=True, exist_ok=True)
                (pngs / f"{style}-{name}-{i:02d}.png").write_bytes(png)
            im = Image.open(io.BytesIO(png)).convert("RGBA")
            for r, g, b, a in im.get_flattened_data():
                p = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
                color += struct.pack("<H", p)
                alpha.append(a)
            box = im.getchannel("A").point(lambda v: 255 if v > 40 else 0).getbbox()
            if box:
                x0, y0, x1, y1 = min(x0, box[0]), min(y0, box[1]), max(x1, box[2]), max(y1, box[3])
        sx, sy = round((x0 + x1) / 2 - SIZE / 2), round((y0 + y1) / 2 - SIZE / 2)
        header = b"WXI1" + struct.pack("<HHHbbHH", SIZE, frames, int(loop * 1000), sx, sy, 0, 0)  # 16 bytes
        (out / f"{style}-{name}.wxi").write_bytes(header + bytes(color) + bytes(alpha))
        total += len(color) + len(alpha)
    print(f"20 icons, {SIZE} px, {total // 1024} KB in {out}")


main()
