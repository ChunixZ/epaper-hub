"""X4F1 photo batches, independent of the 200px photo frame and X4C1 cards."""

from collections import OrderedDict
import hashlib
import struct
import threading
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


_RASTER_CACHE: OrderedDict = OrderedDict()
_RASTER_LOCK = threading.Lock()
_RASTER_MAX = 64


def _source_path(store, item) -> Path:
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
    return path


def source(store, item):
    with Image.open(_source_path(store, item)) as img:
        return img.convert("L")


def raster(image, size, fit):
    if fit == "cover":
        frame = ImageOps.fit(image, size, method=Image.Resampling.LANCZOS)
    else:
        frame = ImageOps.pad(image, size, method=Image.Resampling.LANCZOS, color=255)
    return ImageOps.invert(frame).convert("1", dither=Image.Dither.FLOYDSTEINBERG).tobytes()


def _cached_raster(store, item, size, fit) -> bytes:
    path = _source_path(store, item)
    st = path.stat()
    key = (str(path), st.st_mtime_ns, st.st_size, size, fit)
    with _RASTER_LOCK:
        hit = _RASTER_CACHE.get(key)
        if hit is not None:
            _RASTER_CACHE.move_to_end(key)
            return hit
    with Image.open(path) as img:
        rendered = raster(img.convert("L"), size, fit)
    with _RASTER_LOCK:
        _RASTER_CACHE[key] = rendered
        _RASTER_CACHE.move_to_end(key)
        while len(_RASTER_CACHE) > _RASTER_MAX:
            _RASTER_CACHE.popitem(last=False)
    return rendered


def frame_pack(store, offset):
    photos = list_photos(store)
    cfg = options(store, photos)
    offset = start_at(offset, len(photos))
    batch = photos[offset : offset + 12]
    data = bytearray(struct.pack(">4sBBIII", b"X4F1", 3, len(batch), offset, len(photos), int(time.time())))
    # Validate the fixed prefix separately at sleep, without loading the album.
    data.extend((cfg.minutes, int(bool(cfg.wallpaper))))
    chosen = next((p for p in photos if p["id"] == cfg.wallpaper), None)
    data.extend(_cached_raster(store, chosen, (480, 800), cfg.fit) if chosen else bytes(48000))
    data.extend(hashlib.sha256(data).digest())
    for item in batch:
        data.extend(photo_card(store, item))
        data.extend(_cached_raster(store, item, (480, 800), cfg.fit))
        data.extend(_cached_raster(store, item, (800, 480), cfg.fit))
    data.extend(hashlib.sha256(data).digest())
    return bytes(data)
