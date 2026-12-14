"""Render a two-line card for X4 without requiring CJK fonts on the reader."""
import base64
from functools import lru_cache

from PIL import Image, ImageDraw

from backend.media.renderer import _load_font


@lru_cache(maxsize=16)
def note_bitmap(text: str) -> str:
    # 16 full-width glyphs on each line. 1 = ink, most significant bit first.
    image = Image.new("L", (416, 56), 0)
    draw = ImageDraw.Draw(image)
    lines = [text[:16], text[16:]] if len(text) > 16 else [text]
    font = _load_font(25)
    for i, line in enumerate(lines):
        left, top, right, bottom = draw.textbbox((0, 0), line, font=font)
        x = (416 - right - left) // 2
        y = (56 // len(lines)) * i + (56 // len(lines) - bottom - top) // 2
        draw.text((x, y), line, fill=255, font=font)
    pixels = image.point(lambda p: 255 if p >= 108 else 0, "1")
    return base64.b64encode(pixels.tobytes()).decode("ascii")
