"""Draw docs/pages.png from the preview program (tools/preview.cpp). Run from anywhere; needs g++ and Pillow, and the weather
pictures in art/sd/weather (python3 tools/make_weather.py makes them)."""
import re, subprocess, tempfile
from pathlib import Path
from PIL import Image, ImageDraw

ROOT, S = Path(__file__).parent.parent, 360
SHOTS = [0, 7, 8, 9,        # clock, forecast, timer, now playing
         11, 94, 61, 71,    # PC stats, the page menu, Settings, the keyboard
         90, 91, 95, 101]   # voice memo ready and recording, the memo list, headphone volume
source = (ROOT / "tools/preview.cpp").read_text()
kinds = [int(k) for k in re.findall(r'\{"[^"]+", (\d+)\}', source)]
with tempfile.TemporaryDirectory() as tmp:
    subprocess.run(["g++", "-O2", "-w", "-o", f"{tmp}/preview", ROOT / "tools/preview.cpp"], check=True)
    strip = Image.open(__import__("io").BytesIO(subprocess.run([f"{tmp}/preview"], check=True, capture_output=True, cwd=ROOT).stdout))
cols = 4
rows = (len(SHOTS) + cols - 1) // cols
sheet = Image.new("RGBA", (cols * S + 100, rows * S + 20 * (rows + 1)))
mask = Image.new("L", (S * 4, S * 4))
ImageDraw.Draw(mask).ellipse((0, 0, S * 4 - 1, S * 4 - 1), fill=255)
for i, kind in enumerate(SHOTS):
    n = kinds.index(kind)
    sheet.paste(strip.crop((n * S, 0, n * S + S, S)), (20 + i % cols * (S + 20), 20 + i // cols * (S + 20)), mask.resize((S, S)))
(ROOT / "docs").mkdir(exist_ok=True)
sheet.resize((sheet.width * 2 // 3, sheet.height * 2 // 3)).save(ROOT / "docs/pages.png", optimize=True)
