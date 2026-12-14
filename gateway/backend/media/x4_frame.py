"""X4F1 photo batches, independent of the 200px photo frame and X4C1 cards."""

import hashlib
import struct
import time
from pathlib import Path
from typing import Literal

from PIL import Image, ImageOps
from pydantic import BaseModel, ConfigDict, Field

from backend.media.converters import list_photos
from backend.media.x4_cards import photo_card, start_at


class FrameSettings(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True)
    minutes: Literal[0, 1, 5, 15, 30, 60] = 0
    fit: Literal["contain", "cover"] = "contain"
    wallpaper: str = Field(default="", max_length=160)


def options(store, photos):
    cfg = FrameSettings(**(store.get_setting("x4_frame") or {}))
    if cfg.wallpaper and not any(p["id"] == cfg.wallpaper for p in photos):
        cfg.wallpaper = ""
    return cfg


def source(store, item):
    name = Path(item["id"]).name
    root = store.data_dir / "x4-images"
    path = root / (name + ".png")
    if not path.is_file():
        root = store.data_dir / "photos"
        path = root / (name + ".x4.png")
        if not path.is_file():
            path = root / Path(item["preview"]).name
    if path.resolve().parent != root.resolve():
        raise ValueError("Invalid photo")
    with Image.open(path) as img:
        return img.convert("L")


def raster(image, size, fit):
    if fit == "cover":
        frame = ImageOps.fit(image, size, method=Image.Resampling.LANCZOS)
    else:
        frame = ImageOps.pad(image, size, method=Image.Resampling.LANCZOS, color=255)
    return ImageOps.invert(frame).convert("1", dither=Image.Dither.FLOYDSTEINBERG).tobytes()


def frame_pack(store, offset):
    photos = list_photos(store)
    cfg = options(store, photos)
    offset = start_at(offset, len(photos))
    batch = photos[offset : offset + 12]
    data = bytearray(struct.pack(">4sBBIII", b"X4F1", 3, len(batch), offset, len(photos), int(time.time())))
    # Validate the fixed prefix separately at sleep, without loading the album.
    data.extend((cfg.minutes, int(bool(cfg.wallpaper))))
    chosen = next((p for p in photos if p["id"] == cfg.wallpaper), None)
    data.extend(raster(source(store, chosen), (480, 800), cfg.fit) if chosen else bytes(48000))
    data.extend(hashlib.sha256(data).digest())
    for item in batch:
        img = source(store, item)
        data.extend(photo_card(store, item))
        data.extend(raster(img, (480, 800), cfg.fit))
        data.extend(raster(img, (800, 480), cfg.fit))
    data.extend(hashlib.sha256(data).digest())
    return bytes(data)
