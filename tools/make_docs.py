"""Draw docs/pages.png from the preview program. Needs g++ and Pillow."""
import io, subprocess, tempfile
from pathlib import Path
from PIL import Image, ImageDraw

ROOT, S = Path(__file__).parent.parent, 360
with tempfile.TemporaryDirectory() as tmp:
    subprocess.run(["g++", "-O2", "-w", "-o", f"{tmp}/preview", ROOT / "tools/preview.cpp"], check=True)
    normal, plain = (Image.open(io.BytesIO(subprocess.run([f"{tmp}/preview", *a], check=True, capture_output=True).stdout))
                     for a in ([], ["plain"]))
shots = [(plain, 0), (normal, 7), (normal, 4), (plain, 7), (normal, 0), (normal, 1), (normal, 9), (normal, 5)]
sheet = Image.new("RGBA", (4 * S + 100, 2 * S + 60))
mask = Image.new("L", (S * 4, S * 4))
ImageDraw.Draw(mask).ellipse((0, 0, S * 4 - 1, S * 4 - 1), fill=255)
for i, (image, n) in enumerate(shots):
    sheet.paste(image.crop((n * S, 0, n * S + S, S)), (20 + i % 4 * (S + 20), 20 + i // 4 * (S + 20)), mask.resize((S, S)))
(ROOT / "docs").mkdir(exist_ok=True)
sheet.resize((sheet.width * 2 // 3, sheet.height * 2 // 3)).save(ROOT / "docs/pages.png", optimize=True)
