"""Draw docs/pages.png, the poster in the README, from the preview program (tools/preview.cpp). Run from anywhere; needs g++ and
Pillow, and the weather pictures in art/sd/weather (python3 tools/make_weather.py makes them)."""
import io, re, subprocess, tempfile
from pathlib import Path
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

ROOT, S = Path(__file__).parent.parent, 360
WHITE, GREY, BACK = (240, 238, 246), (158, 160, 174), (13, 13, 18)
TITLE = "Desk Knob"
LINES = ["A volume knob, a desk display and a remote", "for your PC, your music and Claude,", "on a round touch screen you can turn."]
CHIPS = ["USB", "Wi-Fi", "Bluetooth", "Battery", "Bluetooth speaker", "Open source"]
HERO = [(9, 300), (0, 440), (7, 300)]  # which screens, and how wide
ROWS = [  # a heading and its colour, then the number of the screen in preview.cpp, its name and a few words
    ("At a glance", (122, 200, 255), [
        (950, "Calendar", "Tap the date, turn for months"), (1, "Timer running", "Drains round the time"), (7, "Forecast", "The hours ahead"),
        (240, "Next days", "One swipe further"), (11, "PC stats", "Processor, memory, network")]),
    ("Music and control", (247, 168, 204), [
        (9, "Now playing", "Previous, pause, next"), (40, "Scrub", "Turn to move in the song"), (17, "Volume", "Turn the ring, tap to mute"),
        (12, "Touchpad", "Ring scrolls, finger points"), (71, "Keyboard", "Type on the PC or here")]),
    ("Time and alerts", (240, 224, 192), [
        (300, "Timer", "Turn to set the minutes"), (301, "Alarms", "Kept in the knob itself"), (304, "Set an alarm", "Time, days, done"),
        (16, "It rings", "With or without a PC"), (276, "Notifications", "And sleep, quiet, brightness")]),
    ("Claude at hand", (250, 184, 164), [
        (250, "Ask", "Hold the button and talk"), (233, "Answer", "Read it, or hear it"), (234, "Permission", "Allow it from the knob"),
        (251, "Sessions", "Read them, speak to them"), (253, "Limits", "And where they are heading")]),
    ("Notes, phone and play", (150, 214, 144), [
        (99, "Voice memo", "Records to the SD card"), (95, "Memos", "Play or delete them"), (940, "Camera", "Your phone's shutter"),
        (13, "Dice", "From d4 to d20"), (3, "Page menu", "Drag to change the order")]),
    ("Two chips, one knob", (120, 224, 208), [
        (332, "Find a speaker", "In pairing mode"), (331, "Play on it", "Alarms, memos, answers"), (333, "Its volume", "With the ring")]),
    ("Set up on the knob", (208, 194, 250), [
        (330, "Settings", "They live on the knob"), (70, "Wi-Fi", "Pick one, type, connected"), (265, "Links", "Which one goes first"),
        (244, "Computers", "Several, in your order"), (205, "Battery", "Level, use and time left")]),
]
FOOT = ["For the Waveshare ESP32-S3-Knob-Touch-LCD-1.8  \u00b7  github.com/TimeLincoln/desk-knob", "Not affiliated with Waveshare or Anthropic. The screens show made-up data."]

CHIP_ROW, CHIP_WORDS = 5, ["The main chip flashes the second one:", "a cable on one side does for both.", "Only the first time needs the plug turned over."]

W, SIDE, KNOB, STEP = 1600, 60, 236, 296
HEAD, ROW = 640, 418


def font(size, bold=False):
    return ImageFont.truetype(str(ROOT / f"fonts/GoogleSansFlex-{'w580-wd100-op96' if bold else 'w500-wd110-op20'}.ttf"), size)


def circle(size, inset=0):
    m = Image.new("L", (size * 4, size * 4))
    ImageDraw.Draw(m).ellipse((inset * 4, inset * 4, (size - inset) * 4 - 1, (size - inset) * 4 - 1), fill=255)
    return m.resize((size, size), Image.LANCZOS)


def knob(poster, screen, cx, cy, size):
    """A screen in its metal ring, with a shadow under it."""
    rim = max(9, size // 26)
    full = size + 2 * rim
    x, y = cx - full // 2, cy - full // 2
    shadow = Image.new("L", poster.size)
    ImageDraw.Draw(shadow).ellipse((x + 4, y + 14, x + full - 4, y + full + 14), fill=190)
    poster.paste((0, 0, 0), (0, 0), shadow.filter(ImageFilter.GaussianBlur(14)))
    light = ImageChops.add(Image.linear_gradient("L").resize((full, full)), Image.linear_gradient("L").rotate(90).resize((full, full)), 2)
    metal = Image.composite(Image.new("RGB", (full, full), (38, 39, 47)), Image.new("RGB", (full, full), (150, 152, 166)), light)
    poster.paste(metal, (x, y), circle(full))
    poster.paste((0, 0, 0), (x, y), circle(full, 3))
    poster.paste(screen.resize((size, size), Image.LANCZOS), (x + rim, y + rim), circle(size))


kinds = [int(k) for k in re.findall(r'\{"[^"]+", (\d+)\}', (ROOT / "tools/preview.cpp").read_text())]
with tempfile.TemporaryDirectory() as tmp:
    subprocess.run(["g++", "-O2", "-w", "-o", f"{tmp}/preview", ROOT / "tools/preview.cpp"], check=True)
    strip = Image.open(io.BytesIO(subprocess.run([f"{tmp}/preview", "docs"], check=True, capture_output=True, cwd=ROOT).stdout))


def shot(kind):
    n = kinds.index(kind)
    return strip.crop((n * S, 0, n * S + S, S))


H = HEAD + len(ROWS) * ROW + 130
poster = Image.new("RGB", (W, H), BACK)
glow = Image.new("RGB", (W // 8, H // 8), BACK)  # soft light in each row's colour
g = ImageDraw.Draw(glow)
g.ellipse((105, 2, 195, 78), fill=(46, 58, 104))
for i, (_, colour, _) in enumerate(ROWS):
    y, x = (HEAD + i * ROW + ROW // 2) // 8, 30 if i % 2 else 170
    g.ellipse((x - 45, y - 20, x + 45, y + 20), fill=tuple(b + (c - b) // 7 for b, c in zip(BACK, colour)))
poster.paste(glow.filter(ImageFilter.GaussianBlur(16)).resize((W, H), Image.BICUBIC))
draw = ImageDraw.Draw(poster)

draw.text((SIDE, 190), TITLE, font=font(128, True), fill=WHITE, anchor="ls")
for i, line in enumerate(LINES):
    draw.text((SIDE + 4, 262 + i * 42), line, font=font(29), fill=GREY, anchor="ls")
x, y = SIDE + 4, 402
for chip in CHIPS:
    w = int(draw.textlength(chip, font=font(23))) + 36
    if x + w > 690:
        x, y = SIDE + 4, y + 58
    draw.rounded_rectangle((x, y, x + w, y + 44), 22, fill=(38, 39, 50))
    draw.text((x + w // 2, y + 22), chip, font=font(23), fill=WHITE, anchor="mm")
    x += w + 12
(left, big, right), middle = HERO, 1145
knob(poster, shot(left[0]), middle - 245, 372, left[1])
knob(poster, shot(right[0]), middle + 245, 372, right[1])
knob(poster, shot(big[0]), middle, 290, big[1])

for i, (heading, colour, shots) in enumerate(ROWS):
    y = HEAD + i * ROW
    draw.text((SIDE, y + 28), heading, font=font(40, True), fill=colour, anchor="ls")
    draw.line((SIDE + draw.textlength(heading, font=font(40, True)) + 24, y + 15, W - SIDE, y + 15), fill=(44, 45, 56), width=2)
    for j, (kind, name, words) in enumerate(shots):
        cx = SIDE + STEP // 2 + j * STEP
        knob(poster, shot(kind), cx, y + 184, KNOB)
        draw.text((cx, y + 344), name, font=font(26), fill=WHITE, anchor="ms")
        draw.text((cx, y + 372), words, font=font(19), fill=GREY, anchor="ms")
        assert draw.textlength(words, font=font(19)) < STEP - 8, words
    if i == CHIP_ROW:  # beside its screens: the two chips and the speaker
        teal, x0, top = colour, SIDE + 3 * STEP + 24, y + 66
        for k, (name, what) in enumerate([("ESP32-S3", ["screen, touch", "Wi-Fi, USB"]), ("ESP32-U4WDH", ["Bluetooth", "sound"])]):
            bx = x0 + k * 300
            draw.rounded_rectangle((bx, top, bx + 232, top + 138), 20, fill=(24, 26, 33), outline=teal if k else (96, 98, 114), width=2)
            for pin in range(6):  # its legs
                for py in (top - 9, top + 139):
                    draw.rectangle((bx + 34 + pin * 32, py, bx + 38 + pin * 32, py + 8), fill=(96, 98, 114))
            draw.text((bx + 116, top + 46), name, font=font(27), fill=WHITE, anchor="ms")
            for n, line in enumerate(what):
                draw.text((bx + 116, top + 80 + n * 27), line, font=font(20), fill=GREY, anchor="ms")
        ax = x0 + 240
        draw.line((ax, top + 69, ax + 42, top + 69), fill=teal, width=4)
        draw.polygon([(ax + 52, top + 69), (ax + 38, top + 60), (ax + 38, top + 78)], fill=teal)
        for n, line in enumerate(CHIP_WORDS):
            draw.text((x0 + 266, y + 268 + n * 34), line, font=font(24 if n < 2 else 19), fill=WHITE if n < 2 else GREY, anchor="ms")
for i, line in enumerate(FOOT):
    draw.text((W // 2, H - 74 + i * 34), line, font=font(23 if not i else 18), fill=GREY if not i else (112, 114, 128), anchor="ms")
(ROOT / "docs").mkdir(exist_ok=True)
poster.save(ROOT / "docs/pages.png", optimize=True)
