"""Shared 1-bit e-paper image packing and CJK font loading helpers."""

from pathlib import Path
from typing import Optional

from PIL import Image, ImageFont

SYSTEM_FONT_CANDIDATES = (
    "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/System/Library/Fonts/PingFang.ttc",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
)


def load_cjk_font(
    size: int,
    data_dir: Optional[Path] = None,
    *,
    basic_layout: bool = False,
) -> ImageFont.FreeTypeFont:
    """Resolve a CJK-capable TrueType font from store data_dir or system paths."""
    candidates = []
    if data_dir is not None:
        candidates.append(Path(data_dir) / "fonts" / "lxgw-neoxihei.ttf")
    candidates.extend(Path(p) for p in SYSTEM_FONT_CANDIDATES)
    kwargs = {"layout_engine": ImageFont.Layout.BASIC} if basic_layout else {}
    for p in candidates:
        if p.exists():
            try:
                return ImageFont.truetype(str(p), size, **kwargs)
            except Exception:
                continue
    return ImageFont.load_default()


def pack_1bit_epimg(img: Image.Image) -> bytes:
    """Pack a 200x200 1-bit PIL image into 5000-byte MSB-first EPD buffer (1=white, 0=black)."""
    bw = img if img.mode == "1" else img.convert("1")
    if bw.size != (200, 200):
        raise ValueError(f"Expected 200x200 image, got {bw.size}")
    return bw.tobytes()
