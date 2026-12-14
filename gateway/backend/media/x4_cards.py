"""Bounded, independently cached X4 collections. One MSB-first bit per pixel."""

import hashlib
import struct
import time
from functools import lru_cache
from pathlib import Path

from PIL import Image, ImageDraw, ImageOps

from backend.media.converters import count_vocab, list_photos
from backend.media.renderer import _load_font
from backend.media.x4_study import active_deck, lesson

SPECS = {"mijia": (1, 16, 320), "words": (2, 12, 320), "photos": (3, 12, 400)}


@lru_cache(maxsize=20)
def font(size):
    return _load_font(size)


def center(draw, text, y, size, width=384):
    text = " ".join(str(text or "").split())[:120]
    while size > 17 and draw.textlength(text, font=font(size)) > width:
        size -= 2
    if draw.textlength(text, font=font(size)) > width:
        while text and draw.textlength(text + "…", font=font(size)) > width:
            text = text[:-1]
        text += "…"
    left, top, right, bottom = draw.textbbox((0, 0), text, font=font(size))
    draw.text(((400 - right - left) // 2, y - (bottom + top) // 2), text, fill=255, font=font(size))


def ink(image):
    return image.point(lambda p: 255 if p >= 108 else 0, "1").tobytes()


def word_card(word, phonetic, meaning, example):
    image = Image.new("L", (400, 320))
    draw = ImageDraw.Draw(image)
    center(draw, word, 56, 47)
    center(draw, phonetic, 112, 23)
    draw.line((14, 151, 385, 151), 255, 2)
    text = " ".join((meaning or "").split())
    for i in range(3):
        if not text:
            break
        take = min(len(text), 38)
        while take > 1 and draw.textlength(text[:take], font=font(24)) > 370:
            take -= 1
        part, text = text[:take], text[take:]
        center(draw, part + ("…" if i == 2 and text else ""), 187 + i * 35, 24)
    center(draw, example, 299, 20)
    return ink(image)


def home_card(device, allowed):
    image = Image.new("L", (400, 320))
    draw = ImageDraw.Draw(image)
    center(draw, device.get("name"), 40, 32)
    center(draw, device.get("model"), 87, 19)
    draw.line((14, 126, 385, 126), 255, 2)
    state = (
        "离线"
        if not device.get("online")
        else {True: "已开启", False: "已关闭"}.get(device.get("on"), "在线")
    )
    center(draw, state, 182, 43)
    center(draw, device.get("summary"), 241, 21)
    center(draw, "可控制" if allowed else "只读", 297, 21)
    return ink(image)


def photo_card(store, item):
    root = store.data_dir / "photos"
    path = root / (Path(item["id"]).name + ".x4.png")
    if not path.exists():
        path = root / Path(item["preview"]).name
    if path.resolve().parent != root.resolve():
        raise ValueError("Invalid photo")
    with Image.open(path) as photo:
        bw = ImageOps.fit(photo.convert("L"), (400, 400), method=Image.Resampling.NEAREST)
        return ImageOps.invert(bw).convert("1").tobytes()


def start_at(offset, total):
    return offset if 0 <= offset < total else 0


def collection(store, kind, offset, devices=(), tickets=None, study_reader=None):
    code, limit, height = SPECS[kind]
    frames = []
    if kind == "words" and study_reader is not None:
        offset, total, rows = lesson(store, study_reader, offset, limit)
        frames = [(3, token, word_card(*row)) for token, row in rows]
    elif kind == "words":
        deck = active_deck(store)
        total = count_vocab(store, deck=deck)
        offset = start_at(offset, total)
        with store._conn() as conn:
            rows = conn.execute(
                "SELECT word,phonetic,meaning,example FROM vocab_words WHERE deck=? "
                "ORDER BY next_due_ts,id LIMIT ? OFFSET ?",
                (deck, limit, offset),
            ).fetchall()
        for row in rows:
            frames.append((0, b"", word_card(*row)))
    else:
        items = list_photos(store) if kind == "photos" else devices
        total = len(items)
        offset = start_at(offset, total)
        for item in items[offset : offset + limit]:
            if kind == "photos":
                frames.append((0, b"", photo_card(store, item)))
            else:
                action, token = tickets.get(item["did"], (0, b""))
                frames.append((action, token, home_card(item, bool(action))))
    # Header, then fixed-size records for a single SD seek, then SHA-256.
    data = bytearray(struct.pack(">4sBBIII", b"X4C1", code, len(frames), offset, total, int(time.time())))
    for action, token, bitmap in frames:
        if len(bitmap) != height * 50:
            raise ValueError("Invalid bitmap length")
        data.extend(struct.pack(">B32s", action, token))
        data.extend(bitmap)
    data.extend(hashlib.sha256(data).digest())
    return bytes(data)
