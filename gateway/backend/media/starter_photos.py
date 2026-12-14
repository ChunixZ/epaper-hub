"""Curated 200x200 1-bit e-paper artworks & standby covers (pixel-crisp, zero external download needed)."""

import json
import math
import time
from pathlib import Path
from typing import Any, Dict, List

from PIL import Image, ImageDraw, ImageFont

FONT_CANDIDATES = [
    "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
]


def _load_font(size: int) -> ImageFont.FreeTypeFont:
    for p in FONT_CANDIDATES:
        if Path(p).exists():
            try:
                return ImageFont.truetype(p, size, layout_engine=ImageFont.Layout.BASIC)
            except Exception:
                pass
    return ImageFont.load_default()


def _pack_1bit(bw: Image.Image) -> bytes:
    """Pack 200x200 1-bit PIL image into 5000-byte MSB-first EPD buffer (1=white, 0=black)."""
    bw = bw.convert("1")
    packed = bytearray(5000)
    px = bw.load()
    for y in range(200):
        for x in range(200):
            if px[x, y]:
                packed[y * 25 + (x >> 3)] |= (0x80 >> (x & 7))
    return bytes(packed)


def _stipple_fill(draw: ImageDraw.ImageDraw, x0: int, y0: int, x1: int, y1: int, step: int = 3) -> None:
    for y in range(y0, y1, step):
        off = (y // step) % 2
        for x in range(x0 + off * (step // 2), x1, step):
            draw.point((x, y), fill=0)


def _draw_shan_shui() -> Image.Image:
    """1. Minimalist Chinese ink mountains, crescent moon & lone boat."""
    img = Image.new("1", (200, 200), 1)
    d = ImageDraw.Draw(img)
    # Outer thin frame
    d.rectangle((4, 4, 195, 195), outline=0, width=2)
    # Crescent moon top-right
    d.ellipse((142, 22, 174, 54), fill=0)
    d.ellipse((150, 18, 180, 48), fill=1)
    # Distant misty mountain (stippled)
    far_poly = [(6, 128), (44, 78), (78, 108), (118, 66), (162, 112), (193, 94), (193, 134), (6, 134)]
    d.polygon(far_poly, outline=0, fill=1)
    for y in range(70, 132, 3):
        for x in range(8, 192, 4):
            # Simple point-in-mountain mist effect below ridge
            ridge = 104 + int(22 * math.sin(x * 0.045) - 16 * math.cos(x * 0.08))
            if y > ridge and (x + y) % 5 == 0:
                d.point((x, y), fill=0)
    # Foreground bold silhouette mountains
    d.polygon([(6, 146), (38, 102), (72, 132), (110, 96), (146, 136), (193, 118), (193, 146)], fill=0)
    # Calm lake horizon & reflections
    d.line((6, 147, 193, 147), fill=0, width=2)
    for ry, x0, x1 in [(154, 18, 72), (160, 102, 174), (168, 34, 96), (176, 112, 166), (184, 52, 140)]:
        d.line((x0, ry, x1, ry), fill=0, width=1)
    # Lone fishing boat
    d.polygon([(62, 162), (114, 162), (104, 170), (70, 170)], fill=0)
    d.polygon([(80, 162), (96, 148), (100, 162)], outline=0, fill=1)
    d.ellipse((74, 152, 81, 159), fill=0)  # fisherman hat/head
    d.line((68, 155, 84, 155), fill=0, width=2)
    # Traditional vertical seal stamp top-left
    d.rectangle((16, 18, 36, 56), fill=0)
    f = _load_font(16)
    d.text((18, 20), "静", font=f, fill=1)
    d.text((18, 37), "观", font=f, fill=1)
    return img


def _draw_retro_mac() -> Image.Image:
    """2. Classic Macintosh 128K pixel illustration."""
    img = Image.new("1", (200, 200), 1)
    d = ImageDraw.Draw(img)
    # Subtle pixel-dithered background pattern (classic Mac desktop!)
    for y in range(0, 200, 2):
        for x in range((y // 2) % 2, 200, 2):
            if (x + y) % 4 == 0:
                d.point((x, y), fill=0)
    # White halo behind computer
    d.rounded_rectangle((30, 14, 170, 186), radius=10, fill=1, outline=0, width=3)
    # Inner chassis bezel
    d.rounded_rectangle((36, 20, 164, 166), radius=6, fill=1, outline=0, width=2)
    # CRT Screen frame (thick black)
    d.rounded_rectangle((46, 30, 154, 110), radius=6, fill=0)
    d.rounded_rectangle((52, 36, 148, 104), radius=4, fill=1)
    # Happy Mac face inside CRT!
    d.rectangle((80, 52, 85, 62), fill=0)
    d.rectangle((115, 52, 120, 62), fill=0)
    d.line((100, 50, 100, 72), fill=0, width=3)
    d.line((96, 72, 101, 72), fill=0, width=3)
    d.arc((82, 68, 118, 92), start=20, end=160, fill=0, width=3)
    # Floppy disk drive slot + eject hole
    d.rectangle((108, 130, 152, 137), fill=0)
    d.rectangle((124, 127, 136, 140), fill=0)
    d.rectangle((146, 142, 150, 146), fill=0)
    # Tiny Apple/rainbow badge placeholder on left
    d.rectangle((48, 130, 62, 144), fill=0)
    d.rectangle((51, 133, 59, 141), fill=1)
    d.rectangle((53, 135, 57, 139), fill=0)
    # Bottom pedestal base
    d.rectangle((42, 166, 158, 184), fill=0)
    f = _load_font(12)
    d.text((64, 169), "HELLO 1984", font=f, fill=1)
    return img


def _draw_space() -> Image.Image:
    """3. Minimalist deep-space Saturn, rocket & stars."""
    img = Image.new("1", (200, 200), 0)
    d = ImageDraw.Draw(img)
    # Starfield
    stars = [
        (20, 22), (46, 14), (82, 28), (130, 18), (176, 26), (186, 62),
        (16, 74), (34, 118), (18, 158), (62, 178), (144, 172), (180, 146),
        (158, 96), (92, 162), (118, 184), (28, 186), (168, 184), (66, 46),
    ]
    for sx, sy in stars:
        d.rectangle((sx, sy, sx + 1, sy + 1), fill=1)
    # Sparkle cross stars
    for cx, cy in [(38, 44), (166, 52), (42, 148)]:
        d.line((cx - 5, cy, cx + 5, cy), fill=1, width=1)
        d.line((cx, cy - 5, cx, cy + 5), fill=1, width=1)
    # Saturn planet
    d.ellipse((62, 62, 138, 138), fill=1)
    # Crescent shadow on planet
    d.ellipse((74, 62, 144, 138), fill=0)
    d.ellipse((62, 62, 138, 138), outline=1, width=2)
    # Tilted planetary rings (white ellipse arcs)
    d.arc((24, 84, 176, 122), start=345, end=195, fill=1, width=3)
    d.arc((32, 88, 168, 118), start=350, end=190, fill=1, width=1)
    # Crisp little rocket top-right
    d.polygon([(144, 34), (156, 46), (148, 54), (136, 42)], fill=1)
    d.polygon([(156, 30), (156, 46), (144, 34)], fill=1)
    d.line((132, 48, 122, 58), fill=1, width=2)
    # Caption
    f = _load_font(14)
    d.text((48, 170), "EXPLORE SPACE", font=f, fill=1)
    return img


def _draw_pixel_cat() -> Image.Image:
    """4. Cute high-contrast cat sitting on a moonlit windowsill."""
    img = Image.new("1", (200, 200), 1)
    d = ImageDraw.Draw(img)
    # Window arch frame
    d.rectangle((6, 6, 193, 193), outline=0, width=3)
    # Night sky upper window pane
    d.rectangle((14, 14, 185, 110), fill=0)
    # Window cross muntins
    d.rectangle((97, 14, 102, 110), fill=1)
    d.rectangle((14, 60, 185, 65), fill=1)
    # Moon & stars outside window
    d.ellipse((134, 24, 160, 50), fill=1)
    d.ellipse((142, 22, 166, 46), fill=0)
    for sx, sy in [(32, 30), (54, 44), (74, 26), (38, 82), (160, 84)]:
        d.rectangle((sx, sy, sx + 2, sy + 2), fill=1)
    # Windowsill ledge
    d.rectangle((6, 164, 193, 174), fill=0)
    # Cat silhouette sitting on sill!
    # Body
    d.ellipse((66, 108, 132, 168), fill=0)
    d.rectangle((66, 140, 132, 168), fill=0)
    # Head
    d.ellipse((74, 78, 124, 122), fill=0)
    # Pointy ears
    d.polygon([(76, 92), (76, 66), (94, 82)], fill=0)
    d.polygon([(122, 92), (122, 66), (104, 82)], fill=0)
    # Bright cute eyes & tiny nose
    d.ellipse((86, 94, 94, 102), fill=1)
    d.ellipse((106, 94, 114, 102), fill=1)
    d.rectangle((89, 96, 91, 100), fill=0)
    d.rectangle((109, 96, 111, 100), fill=0)
    # Whiskers
    d.line((58, 102, 74, 104), fill=0, width=2)
    d.line((58, 108, 74, 108), fill=0, width=2)
    d.line((124, 104, 140, 102), fill=0, width=2)
    d.line((124, 108, 140, 108), fill=0, width=2)
    # Curled tail wrapping right
    d.arc((114, 134, 166, 170), start=270, end=90, fill=0, width=7)
    # Little caption on sill
    f = _load_font(12)
    d.text((62, 178), "MEOW · 桌面小猫", font=f, fill=0)
    return img


def _draw_vinyl() -> Image.Image:
    """5. Geometric retro vinyl turntable poster."""
    img = Image.new("1", (200, 200), 1)
    d = ImageDraw.Draw(img)
    d.rounded_rectangle((8, 8, 191, 191), radius=12, outline=0, width=3)
    # Black vinyl disc
    cx, cy = 90, 102
    d.ellipse((cx - 72, cy - 72, cx + 72, cy + 72), fill=0)
    # Crisp white vinyl grooves
    for r in (62, 54, 46, 38):
        d.arc((cx - r, cy - r, cx + r, cy + r), start=20, end=110, fill=1, width=1)
        d.arc((cx - r, cy - r, cx + r, cy + r), start=200, end=290, fill=1, width=1)
    # Center white label + spindle hole
    d.ellipse((cx - 24, cy - 24, cx + 24, cy + 24), fill=1)
    d.ellipse((cx - 4, cy - 4, cx + 4, cy + 4), fill=0)
    # Tonearm assembly top-right
    d.ellipse((154, 24, 180, 50), fill=0)
    d.ellipse((160, 30, 174, 44), fill=1)
    d.line((167, 50, 167, 114, 146, 138), fill=0, width=5)
    d.rectangle((136, 132, 152, 146), fill=0)
    # Corner speed indicator & label
    d.rectangle((156, 160, 178, 176), fill=0)
    f = _load_font(13)
    d.text((18, 16), "LO-FI · 33 RPM", font=f, fill=0)
    return img


def _draw_quote_curious() -> Image.Image:
    """6. Editorial Swiss typography quote poster."""
    img = Image.new("1", (200, 200), 1)
    d = ImageDraw.Draw(img)
    d.rectangle((0, 0, 199, 199), outline=0, width=6)
    d.rectangle((10, 10, 189, 44), fill=0)
    f14 = _load_font(14)
    f26 = _load_font(28)
    f20 = _load_font(20)
    d.text((22, 19), "DAILY NOTE · 每日一签", font=f14, fill=1)
    d.text((18, 60), "STAY", font=f26, fill=0)
    d.text((18, 92), "CURIOUS.", font=f26, fill=0)
    d.line((18, 132, 182, 132), fill=0, width=3)
    d.text((18, 144), "保持好奇，慢下来", font=f20, fill=0)
    d.text((18, 172), "LESS NOISE · MORE FOCUS", font=f14, fill=0)
    return img


def _draw_coffee_code() -> Image.Image:
    """7. Steaming coffee cup + desk focus poster."""
    img = Image.new("1", (200, 200), 1)
    d = ImageDraw.Draw(img)
    d.rectangle((5, 5, 194, 194), outline=0, width=2)
    # Steam waves
    for sx in (76, 98, 120):
        d.arc((sx - 8, 22, sx + 8, 46), start=90, end=270, fill=0, width=3)
        d.arc((sx - 8, 44, sx + 8, 68), start=270, end=90, fill=0, width=3)
    # Coffee mug body
    d.rounded_rectangle((56, 74, 140, 146), radius=10, fill=0)
    # Handle
    d.arc((126, 86, 160, 132), start=270, end=90, fill=0, width=7)
    # White code symbol </> on mug
    f22 = _load_font(22)
    d.text((78, 98), "</>", font=f22, fill=1)
    # Saucer plate
    d.rounded_rectangle((40, 148, 158, 158), radius=4, fill=0)
    # Label
    f15 = _load_font(15)
    d.text((38, 168), "COFFEE & CODE", font=f15, fill=0)
    return img


def _draw_standby_moon() -> Image.Image:
    """8. Clean dark standby / power-off cover."""
    img = Image.new("1", (200, 200), 0)
    d = ImageDraw.Draw(img)
    d.rounded_rectangle((8, 8, 191, 191), radius=14, outline=1, width=2)
    # Big crisp crescent moon
    d.ellipse((64, 28, 136, 100), fill=1)
    d.ellipse((82, 22, 146, 88), fill=0)
    # Stars
    for sx, sy in [(34, 38), (156, 42), (44, 86), (162, 86), (138, 102)]:
        d.rectangle((sx, sy, sx + 2, sy + 2), fill=1)
    # Center divider & Chinese/English wake prompt
    d.line((32, 118, 168, 118), fill=1, width=1)
    f18 = _load_font(18)
    f13 = _load_font(13)
    d.text((54, 128), "休眠待机中", font=f18, fill=1)
    d.rounded_rectangle((36, 158, 164, 180), radius=6, fill=1)
    d.text((46, 162), "按电源键唤醒", font=f13, fill=0)
    return img


def _draw_fuji_wave() -> Image.Image:
    """9. Ukiyo-e inspired Mount Fuji, sun & stylized wave."""
    img = Image.new("1", (200, 200), 1)
    d = ImageDraw.Draw(img)
    d.rectangle((4, 4, 195, 195), outline=0, width=2)
    # Bold black sun disc top-left
    d.ellipse((24, 22, 62, 60), fill=0)
    # Mount Fuji silhouette with white snow cap
    d.polygon([(38, 140), (104, 58), (126, 58), (192, 140)], fill=0)
    d.polygon([(104, 58), (126, 58), (140, 82), (128, 76), (118, 86), (108, 76), (94, 84)], fill=1)
    # Stylized wave crest sweeping left-to-right
    d.pieslice((-20, 96, 130, 224), start=220, end=360, fill=0)
    d.ellipse((24, 122, 110, 194), fill=1)
    d.pieslice((60, 134, 210, 232), start=195, end=350, fill=0)
    # Sea foam dots
    for sx, sy in [(78, 108), (94, 100), (106, 112), (62, 118), (120, 126), (138, 132)]:
        d.ellipse((sx - 2, sy - 2, sx + 2, sy + 2), fill=0)
    f = _load_font(13)
    d.rectangle((148, 16, 184, 54), fill=0)
    d.text((158, 18), "富", font=f, fill=1)
    d.text((158, 35), "士", font=f, fill=1)
    return img


def _draw_cyber_city() -> Image.Image:
    """10. Crisp pixel night skyline with glowing windows."""
    img = Image.new("1", (200, 200), 0)
    d = ImageDraw.Draw(img)
    # Full moon & stars
    d.ellipse((142, 18, 174, 50), fill=1)
    for sx, sy in [(20, 20), (48, 34), (82, 18), (112, 30), (30, 56), (96, 52)]:
        d.rectangle((sx, sy, sx + 1, sy + 1), fill=1)
    # Skyscrapers (white outlines & lit window grids)
    buildings = [
        (6, 92, 34, 162), (38, 66, 72, 162), (76, 46, 110, 162),
        (114, 80, 146, 162), (150, 58, 192, 162),
    ]
    for x0, y0, x1, y1 in buildings:
        d.rectangle((x0, y0, x1, y1), fill=0, outline=1, width=2)
        for wy in range(y0 + 8, y1 - 8, 10):
            for wx in range(x0 + 6, x1 - 6, 8):
                if (wx * 3 + wy * 7) % 5 != 0:
                    d.rectangle((wx, wy, wx + 3, wy + 5), fill=1)
    # Antenna spire
    d.line((93, 24, 93, 46), fill=1, width=2)
    # Horizon water reflection
    d.line((0, 164, 199, 164), fill=1, width=2)
    for ry, gap in [(170, 8), (176, 14), (183, 18), (190, 24)]:
        for rx in range(8, 190, gap + 12):
            d.line((rx, ry, rx + gap, ry), fill=1, width=1)
    return img


def _draw_zen_bamboo() -> Image.Image:
    """11. Minimalist ink bamboo stalks & Zen seal."""
    img = Image.new("1", (200, 200), 1)
    d = ImageDraw.Draw(img)
    d.rectangle((5, 5, 194, 194), outline=0, width=2)
    # Three bamboo stalks with crisp segment joints
    for bx, w in [(48, 6), (82, 9), (122, 5)]:
        for seg_y in range(12, 190, 38):
            d.rectangle((bx, seg_y, bx + w, min(192, seg_y + 34)), fill=0)
            d.line((bx - 2, seg_y + 35, bx + w + 2, seg_y + 35), fill=0, width=2)
    # Crisp pointed bamboo leaves
    leaves = [
        [(88, 56), (130, 38), (112, 56)],
        [(88, 60), (144, 62), (116, 70)],
        [(50, 92), (18, 76), (34, 94)],
        [(50, 96), (14, 108), (38, 106)],
        [(126, 114), (172, 94), (150, 114)],
        [(126, 118), (176, 128), (148, 128)],
        [(84, 142), (42, 158), (64, 158)],
    ]
    for poly in leaves:
        d.polygon(poly, fill=0)
    # Seal stamp
    d.rectangle((154, 20, 180, 50), fill=0)
    f = _load_font(18)
    d.text((158, 25), "禅", font=f, fill=1)
    return img


def _draw_chess_king() -> Image.Image:
    """12. Graphic black & white Chess King on checkerboard."""
    img = Image.new("1", (200, 200), 1)
    d = ImageDraw.Draw(img)
    d.rectangle((4, 4, 195, 195), outline=0, width=3)
    # Checkerboard floor at bottom
    for r in range(2):
        for c in range(8):
            if (r + c) % 2 == 0:
                d.rectangle((4 + c * 24, 152 + r * 22, 28 + c * 24, 174 + r * 22), fill=0)
    # Chess King silhouette centered
    d.rectangle((96, 20, 104, 46), fill=0)
    d.rectangle((86, 28, 114, 35), fill=0)
    d.polygon([(70, 56), (130, 56), (120, 82), (80, 82)], fill=0)
    d.ellipse((74, 48, 126, 66), fill=0)
    d.rectangle((78, 84, 122, 92), fill=0)
    d.polygon([(82, 94), (118, 94), (128, 136), (72, 136)], fill=0)
    d.rounded_rectangle((62, 136, 138, 150), radius=5, fill=0)
    # Crisp white detail rings
    d.line((80, 88, 120, 88), fill=1, width=2)
    d.line((76, 136, 124, 136), fill=1, width=2)
    f = _load_font(13)
    d.text((14, 14), "THINK AHEAD", font=f, fill=0)
    return img


def _draw_botanical() -> Image.Image:
    """13. Scandinavian minimalist Monstera botanical print."""
    img = Image.new("1", (200, 200), 1)
    d = ImageDraw.Draw(img)
    d.rectangle((8, 8, 191, 191), outline=0, width=2)
    # Stem
    d.line((100, 186, 100, 56), fill=0, width=5)
    # Large heart-shaped Monstera leaf silhouette
    d.ellipse((42, 30, 158, 148), fill=0)
    d.polygon([(52, 118), (148, 118), (100, 158)], fill=0)
    # Central white rib & iconic Monstera fenestrations (white slits)
    d.line((100, 44, 100, 148), fill=1, width=4)
    for y0, y1 in [(56, 66), (78, 88), (100, 110), (122, 130)]:
        d.polygon([(40, y0), (92, y0 + 10), (92, y1 + 8), (40, y1)], fill=1)
        d.polygon([(160, y0), (108, y0 + 10), (108, y1 + 8), (160, y1)], fill=1)
    f = _load_font(13)
    d.text((54, 168), "BOTANICAL · 绿意", font=f, fill=0)
    return img


def _draw_compass() -> Image.Image:
    """14. Geometric nautical compass rose."""
    img = Image.new("1", (200, 200), 1)
    d = ImageDraw.Draw(img)
    cx, cy = 100, 100
    d.ellipse((14, 14, 186, 186), outline=0, width=3)
    d.ellipse((22, 22, 178, 178), outline=0, width=1)
    # Degree tick marks
    for deg in range(0, 360, 15):
        rad = math.radians(deg)
        r0 = 72 if deg % 45 == 0 else 78
        d.line((cx + int(r0 * math.cos(rad)), cy + int(r0 * math.sin(rad)),
                cx + int(85 * math.cos(rad)), cy + int(85 * math.sin(rad))), fill=0, width=2 if deg % 90 == 0 else 1)
    # 4-point compass star (split dark/light facets)
    d.polygon([(cx, 30), (cx + 14, cy), (cx, cy)], fill=0)
    d.polygon([(cx, 30), (cx - 14, cy), (cx, cy)], outline=0, fill=1)
    d.polygon([(cx, 170), (cx - 14, cy), (cx, cy)], fill=0)
    d.polygon([(cx, 170), (cx + 14, cy), (cx, cy)], outline=0, fill=1)
    d.polygon([(170, cy), (cx, cy + 14), (cx, cy)], fill=0)
    d.polygon([(170, cy), (cx, cy - 14), (cx, cy)], outline=0, fill=1)
    d.polygon([(30, cy), (cx, cy - 14), (cx, cy)], fill=0)
    d.polygon([(30, cy), (cx, cy + 14), (cx, cy)], outline=0, fill=1)
    d.ellipse((cx - 8, cy - 8, cx + 8, cy + 8), fill=0)
    d.ellipse((cx - 3, cy - 3, cx + 3, cy + 3), fill=1)
    f = _load_font(14)
    d.text((95, 2), "N", font=f, fill=0)
    d.text((96, 184), "S", font=f, fill=0)
    d.text((3, 92), "W", font=f, fill=0)
    d.text((188, 92), "E", font=f, fill=0)
    return img


STARTER_ARTWORKS = [
    ("art_shan_shui",    "山水行舟 · 水墨",   _draw_shan_shui),
    ("art_retro_mac",    "复古麦金塔 1984",   _draw_retro_mac),
    ("art_space",        "星际漫游 · 土星",   _draw_space),
    ("art_pixel_cat",    "窗边小猫 · 月夜",   _draw_pixel_cat),
    ("art_vinyl",        "黑胶唱片 · Lo-Fi",  _draw_vinyl),
    ("art_quote",        "极简格言 · 保持好奇", _draw_quote_curious),
    ("art_coffee",       "咖啡与代码",        _draw_coffee_code),
    ("art_standby_moon", "月夜休眠待机封面",   _draw_standby_moon),
    ("art_fuji_wave",    "浮世绘 · 富士山",    _draw_fuji_wave),
]


def install_starter_photos(store) -> Dict[str, Any]:
    """Generate & save all 8 crisp 200x200 1-bit artworks into data/photos."""
    from backend.media.converters import list_photos

    pdir = store.data_dir / "photos"
    pdir.mkdir(parents=True, exist_ok=True)
    existing = list_photos(store)
    existing_ids = {p["id"] for p in existing}
    base_order = max([int(p.get("order", 0)) for p in existing] or [0]) + 1

    installed: List[Dict[str, Any]] = []
    for idx, (pid, title, fn) in enumerate(STARTER_ARTWORKS):
        if pid in existing_ids:
            installed.append({"id": pid, "title": title, "status": "already_exists"})
            continue
        bw = fn()
        packed = _pack_1bit(bw)
        epimg_path = pdir / f"{pid}.epimg"
        prev_path = pdir / f"{pid}.png"
        epimg_path.write_bytes(packed)
        bw.save(prev_path)
        meta = {
            "id": pid,
            "title": title,
            "dither": "pixel-art",
            "file": epimg_path.name,
            "preview": prev_path.name,
            "size_bytes": len(packed),
            "order": base_order + idx,
            "updated_ts": int(time.time()),
        }
        (pdir / f"{pid}.json").write_text(json.dumps(meta, ensure_ascii=False, indent=2), encoding="utf-8")
        installed.append({"id": pid, "title": title, "status": "created"})

    return {"ok": True, "installed": installed, "total_photos": len(list_photos(store))}
