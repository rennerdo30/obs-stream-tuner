# Draws installer/icon.ico and installer/side.bmp. Needs Pillow.
from pathlib import Path

from PIL import Image, ImageDraw

HERE = Path(__file__).parent
BACKGROUND = (28, 32, 44)
CARD = (232, 236, 244)
ACCENT = (66, 133, 244)
SCALE = 4  # drawn larger, then reduced for smooth edges
ICON = 256
SIDE = (328, 628)  # twice the size NSIS shows, for high-DPI screens


def draw_card(draw, x, y, w):
    """A graphics card with two fans, w wide and w * 0.56 high."""
    u = w / 100
    draw.rounded_rectangle((x + 8 * u, y, x + 100 * u, y + 46 * u), 6 * u, fill=CARD)
    draw.rounded_rectangle((x, y - 4 * u, x + 5 * u, y + 56 * u), 2 * u, fill=CARD)
    draw.rectangle((x + 24 * u, y + 46 * u, x + 70 * u, y + 53 * u), fill=ACCENT)
    for cx in (x + 32 * u, x + 76 * u):
        cy = y + 23 * u
        draw.ellipse((cx - 17 * u, cy - 17 * u, cx + 17 * u, cy + 17 * u), fill=BACKGROUND)
        draw.ellipse((cx - 6 * u, cy - 6 * u, cx + 6 * u, cy + 6 * u), fill=ACCENT)


size = ICON * SCALE
icon = Image.new("RGBA", (size, size), (0, 0, 0, 0))
draw = ImageDraw.Draw(icon)
draw.rounded_rectangle((0, 0, size - 1, size - 1), size * 0.2, fill=BACKGROUND)
draw_card(draw, size * 0.13, size * 0.31, size * 0.74)
icon = icon.resize((ICON, ICON), Image.LANCZOS)
icon.save(HERE / "icon.ico", sizes=[(s, s) for s in (16, 24, 32, 48, 64, 128, 256)])

w, h = SIDE[0] * SCALE, SIDE[1] * SCALE
side = Image.new("RGB", (w, h), BACKGROUND)
draw_card(ImageDraw.Draw(side), w * 0.2, h * 0.4, w * 0.6)
side.resize(SIDE, Image.LANCZOS).save(HERE / "side.bmp")
