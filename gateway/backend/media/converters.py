"""Media converters for e-books, custom 1-bit e-paper fonts, 1-bit dither photos, and vocabulary."""

import asyncio
import csv
import hashlib
import io
import json
import os
import re
import struct
import time
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

from bs4 import BeautifulSoup
from charset_normalizer import from_bytes
from PIL import Image, ImageDraw, ImageEnhance, ImageFont, ImageOps


def _slugify(name: str) -> str:
    # Pure ASCII slug so ESP32 esp_http_client & FATFS never hit non-ASCII URL/path issues
    stem = re.sub(r"[^a-zA-Z0-9_-]+", "_", name).strip("_")
    h = hashlib.md5(name.encode("utf-8")).hexdigest()[:8]
    return f"{stem[:24]}_{h}" if stem else f"item_{h}"


# ============================================================================
# 1. E-BOOKS (TXT / EPUB / MD / DOCX / PDF / URL -> UTF-8 + toc.json)
# ============================================================================

CHAPTER_RE = re.compile(
    r"^(第[零一二三四五六七八九十百千万0-9]+[章回节卷部篇][^\n]{0,40}|Chapter\s+\d+[^\n]{0,40}|#{1,3}\s+[^\n]{1,50})$",
    re.MULTILINE | re.IGNORECASE,
)


def _extract_toc_from_text(text: str) -> List[Dict[str, Any]]:
    toc = []
    for m in CHAPTER_RE.finditer(text):
        title = m.group(0).lstrip("# ").strip()
        byte_offset = len(text[: m.start()].encode("utf-8"))
        toc.append({"title": title, "offset": byte_offset})
    if not toc:
        toc.append({"title": "正文", "offset": 0})
    return toc[:300]


def convert_book_bytes(store, filename: str, raw: bytes) -> Dict[str, Any]:
    ext = Path(filename).suffix.lower()
    title = Path(filename).stem
    text = ""
    toc: List[Dict[str, Any]] = []

    if ext in (".txt", ".md", ".markdown"):
        try:
            text = raw.decode("utf-8-sig")
        except UnicodeDecodeError:
            best = from_bytes(raw).best()
            text = str(best) if best else raw.decode("utf-8", errors="replace")
        if ext in (".md", ".markdown"):
            text = re.sub(r"`{1,3}", "", text)
            text = re.sub(r"\*\*([^*]+)\*\*", r"\1", text)
            text = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", text)
        toc = _extract_toc_from_text(text)
    elif ext == ".epub":
        import ebooklib
        from ebooklib import epub
        book = epub.read_epub(io.BytesIO(raw))
        meta_title = book.get_metadata("DC", "title")
        if meta_title:
            title = meta_title[0][0]
        parts: List[str] = []
        offset = 0
        for item in book.get_items_of_type(ebooklib.ITEM_DOCUMENT):
            soup = BeautifulSoup(item.get_content(), "html.parser")
            h = soup.find(["h1", "h2", "h3", "title"])
            ch_title = h.get_text(" ", strip=True)[:40] if h else f"章节 {len(toc) + 1}"
            body = "\n".join(ln.strip() for ln in soup.get_text("\n").splitlines() if ln.strip())
            if not body:
                continue
            toc.append({"title": ch_title, "offset": offset})
            chunk = body + "\n\n"
            parts.append(chunk)
            offset += len(chunk.encode("utf-8"))
        text = "".join(parts)
    elif ext == ".docx":
        import docx
        doc = docx.Document(io.BytesIO(raw))
        text = "\n".join(p.text.strip() for p in doc.paragraphs if p.text.strip())
        toc = _extract_toc_from_text(text)
    elif ext == ".pdf":
        from pypdf import PdfReader
        reader = PdfReader(io.BytesIO(raw))
        pages = [(p.extract_text() or "").strip() for p in reader.pages]
        text = "\n\n".join(p for p in pages if p)
        toc = _extract_toc_from_text(text)
    else:
        raise ValueError(f"暂不支持的电子书格式: {ext}")

    text = re.sub(r"\r\n?", "\n", text)
    text = re.sub(r"\n{3,}", "\n\n", text).strip() + "\n"
    slug = _slugify(title)
    bdir = store.data_dir / "books" / slug
    bdir.mkdir(parents=True, exist_ok=True)
    content_bytes = text.encode("utf-8")
    (bdir / "content.txt").write_bytes(content_bytes)
    (bdir / "toc.json").write_text(json.dumps(toc, ensure_ascii=False, indent=2), encoding="utf-8")
    meta = {
        "id": slug,
        "title": title,
        "orig_ext": ext.lstrip(".").upper(),
        "size_bytes": len(content_bytes),
        "chapters": len(toc),
        "sha256": hashlib.sha256(content_bytes).hexdigest()[:16],
        "updated_ts": int(time.time()),
    }
    if ext == ".epub":
        # Keep the exact uploaded archive for readers. Micro displays use content.txt.
        pending = bdir / "original.epub.part"
        pending.write_bytes(raw)
        pending.replace(bdir / "original.epub")
        meta["epub_original"] = True
    else:
        (bdir / "original.epub").unlink(missing_ok=True)
    for cached in bdir.glob("x4-*.epub"):
        cached.unlink(missing_ok=True)
    (bdir / "meta.json").write_text(json.dumps(meta, ensure_ascii=False, indent=2), encoding="utf-8")
    return meta


def _validate_public_http_url(url: str) -> str:
    import ipaddress
    import socket
    from urllib.parse import urlparse

    parsed = urlparse((url or "").strip())
    if parsed.scheme not in ("http", "https") or not parsed.hostname:
        raise ValueError("仅支持有效的 http/https 网址")
    host = parsed.hostname.strip().lower()
    if host in ("localhost", "localhost.localdomain") or host.endswith(".local"):
        raise ValueError("不允许导入本机或局域网地址")
    try:
        infos = socket.getaddrinfo(host, parsed.port or (443 if parsed.scheme == "https" else 80), type=socket.SOCK_STREAM)
    except OSError as exc:
        raise ValueError(f"无法解析目标域名: {host}") from exc
    if not infos:
        raise ValueError(f"无法解析目标域名: {host}")
    for info in infos:
        ip = ipaddress.ip_address(info[4][0])
        if ip.is_private or ip.is_loopback or ip.is_link_local or ip.is_multicast or ip.is_reserved or ip.is_unspecified:
            raise ValueError("不允许导入内网或保留地址")
    return parsed.geturl()


async def import_book_from_url(
    store,
    url: str,
    *,
    custom_title: str = "",
    transport: Any = None,
    validate_url: bool = True,
) -> Dict[str, Any]:
    import datetime
    import httpx
    import trafilatura
    from urllib.parse import urljoin, urlparse

    max_bytes = 10 * 1024 * 1024
    current = await asyncio.to_thread(_validate_public_http_url, url) if validate_url else url.strip()
    client_kwargs: Dict[str, Any] = {"timeout": 15.0, "follow_redirects": False}
    if transport is not None:
        client_kwargs["transport"] = transport
    async with httpx.AsyncClient(**client_kwargs) as client:
        raw = bytearray()
        for _ in range(5):
            async with client.stream("GET", current, headers={"User-Agent": "Mozilla/5.0 ePaperHub/1.0"}) as r:
                if r.status_code in (301, 302, 303, 307, 308) and r.headers.get("location"):
                    nxt = urljoin(current, r.headers["location"])
                    current = await asyncio.to_thread(_validate_public_http_url, nxt) if validate_url else nxt
                    continue
                r.raise_for_status()
                raw.clear()
                async for chunk in r.aiter_bytes():
                    raw.extend(chunk)
                    if len(raw) > max_bytes:
                        raise ValueError("网页内容超过 10 MB 限制")
                html = raw.decode(r.encoding or "utf-8", errors="replace")
                break
        else:
            raise ValueError("重定向次数过多")
    soup = BeautifulSoup(html, "html.parser")
    extracted = trafilatura.extract(html, include_comments=False, include_tables=True) or ""
    if not extracted.strip():
        clean_soup = BeautifulSoup(html, "html.parser")
        for tag in clean_soup(["script", "style", "nav", "header", "footer", "aside", "form", "iframe", "noscript"]):
            tag.decompose()
        main_node = clean_soup.find("article") or clean_soup.find("main") or clean_soup.body or clean_soup
        for br in main_node.find_all("br"):
            br.replace_with("\n")
        for blk in main_node.find_all(["p", "div", "li", "blockquote", "h1", "h2", "h3", "h4"]):
            blk.append("\n")
        lines = [ln.strip() for ln in main_node.get_text().splitlines()]
        extracted = "\n".join(ln for ln in lines if ln)
    if not extracted.strip():
        raise ValueError("未能从网页中提取正文内容")

    og_title = soup.find("meta", attrs={"property": "og:title"})
    h1 = soup.find("h1")
    detected_title = (
        (custom_title or "").strip()
        or ((og_title.get("content") or "").strip() if og_title else "")
        or (h1.get_text(strip=True) if h1 else "")
        or (soup.title.get_text(strip=True) if soup.title else "")
        or urlparse(current).netloc
        or "网页文章"
    )[:48]
    tz = datetime.timezone(datetime.timedelta(hours=8))
    stamp = datetime.datetime.now(tz).strftime("%Y-%m-%d %H:%M")
    host = urlparse(current).netloc or current
    body_text = f"{detected_title}\n来源：{host} · 收录于 {stamp}\n{'─' * 24}\n\n{extracted.strip()}\n"
    meta = await asyncio.to_thread(convert_book_bytes, store, f"{detected_title}.txt", body_text.encode("utf-8"))
    meta_path = store.data_dir / "books" / meta["id"] / "meta.json"
    if meta_path.is_file():
        meta["source"] = "read_later"
        meta["source_url"] = current[:300]
        meta_path.write_text(json.dumps(meta, ensure_ascii=False, indent=2), encoding="utf-8")
    return meta


def list_books(store) -> List[Dict[str, Any]]:
    books_dir = store.data_dir / "books"
    out = []
    for meta_file in sorted(books_dir.glob("*/meta.json")):
        try:
            out.append(json.loads(meta_file.read_text(encoding="utf-8")))
        except Exception:
            pass
    out.sort(key=lambda x: x.get("updated_ts", 0), reverse=True)
    return out


def rename_book(store, book_id: str, new_title: str) -> Dict[str, Any]:
    p = store.data_dir / "books" / Path(book_id).name / "meta.json"
    if not p.exists():
        raise FileNotFoundError(f"Book not found: {book_id}")
    meta = json.loads(p.read_text(encoding="utf-8"))
    meta["title"] = (new_title or meta.get("title") or book_id).strip()[:64]
    p.write_text(json.dumps(meta, ensure_ascii=False, indent=2), encoding="utf-8")
    return meta


# ============================================================================
# 2. CUSTOM FONTS (.ttf/.otf -> 1-bit .epf bitmap font + preview PNG)
# ============================================================================
# Compact .epf v1 format:
#   Header (16 bytes): b"EPF1", uint16 size_px, uint16 stride_bytes, uint32 glyph_count, uint32 reserved
#   Index table: glyph_count * uint32 (sorted Unicode codepoints)
#   Bitmap data: glyph_count * (size_px * stride_bytes) bytes (MSB-first, 1 = ink black)

def _build_charset() -> List[int]:
    cps = set(range(0x20, 0x7F))  # ASCII
    # Common CJK punctuation & symbols & IPA basics
    for start, end in [(0x00A0, 0x02B0), (0x2000, 0x206F), (0x2190, 0x21FF), (0x3000, 0x303F), (0xFF00, 0xFFEF)]:
        cps.update(range(start, end))
    # GB2312 Level 1 + 2 (~6,763 Chinese characters)
    for b1 in range(0xB0, 0xF8):
        for b2 in range(0xA1, 0xFF):
            try:
                ch = bytes([b1, b2]).decode("gb2312")
                if len(ch) == 1:
                    cps.add(ord(ch))
            except Exception:
                pass
    return sorted(cps)


def build_epf_font(store, filename: str, raw: bytes, sizes: Tuple[int, ...] = (16, 20, 24)) -> Dict[str, Any]:
    name = Path(filename).stem
    slug = _slugify(name)
    fdir = store.data_dir / "fonts" / slug
    fdir.mkdir(parents=True, exist_ok=True)
    ttf_path = fdir / Path(filename).name
    ttf_path.write_bytes(raw)

    charset = _build_charset()
    built_files = []
    for sz in sizes:
        font = ImageFont.truetype(str(ttf_path), sz, layout_engine=ImageFont.Layout.BASIC)
        stride = (sz + 7) // 8
        buf = bytearray()
        buf.extend(struct.pack("<4sHHII", b"EPF1", sz, stride, len(charset), 0))
        for cp in charset:
            buf.extend(struct.pack("<I", cp))
        canvas = Image.new("L", (sz, sz), 255)
        draw = ImageDraw.Draw(canvas)
        lut = [255 if i < 140 else 0 for i in range(256)]
        for cp in charset:
            draw.rectangle((0, 0, sz, sz), fill=255)
            try:
                draw.text((0, 0), chr(cp), font=font, fill=0)
            except Exception:
                pass
            # C-accelerated 1-bit packing (MSB-first, 1 = ink black, zero-padded to stride)
            buf.extend(canvas.point(lut, "1").tobytes())
        out_name = f"{slug}_{sz}.epf"
        (fdir / out_name).write_bytes(bytes(buf))
        built_files.append({"size": sz, "file": out_name, "bytes": len(buf)})

    # Render a 200x200 1-bit preview PNG at 16px
    prev = Image.new("L", (200, 200), 255)
    pdraw = ImageDraw.Draw(prev)
    pfont = ImageFont.truetype(str(ttf_path), 16, layout_engine=ImageFont.Layout.BASIC)
    sample_lines = [
        f"字体预览: {name[:10]}",
        "1234567890 : °C % W",
        "ephemeral /ɪˈfem.ər.əl/",
        "汪淼觉得眼前的一切都",
        "显得那么不真实。宇宙",
        "闪烁的倒计时仍在视网",
        "膜上缓缓跳动，像一串",
        "无法抹去的幽灵数字。",
    ]
    for i, ln in enumerate(sample_lines):
        pdraw.text((6, 8 + i * 22), ln, font=pfont, fill=0)
    prev = prev.point(lambda p: 0 if p < 140 else 255, "1")
    prev.save(fdir / "preview.png")

    meta = {
        "id": slug,
        "name": name,
        "sizes": built_files,
        "updated_ts": int(time.time()),
    }
    (fdir / "meta.json").write_text(json.dumps(meta, ensure_ascii=False, indent=2), encoding="utf-8")
    return meta


def list_fonts(store) -> List[Dict[str, Any]]:
    fdir = store.data_dir / "fonts"
    out = []
    for m in sorted(fdir.glob("*/meta.json")):
        try:
            out.append(json.loads(m.read_text(encoding="utf-8")))
        except Exception:
            pass
    return out


# ============================================================================
# 3. PHOTO FRAME (JPG/PNG/WebP -> 200x200 1-bit Atkinson / Floyd-Steinberg)
# ============================================================================

def _dither_atkinson(img_l: Image.Image) -> Image.Image:
    w, h = img_l.size
    pix = [[float(img_l.getpixel((x, y))) for x in range(w)] for y in range(h)]
    out = Image.new("1", (w, h), 1)
    for y in range(h):
        for x in range(w):
            old = pix[y][x]
            new = 255.0 if old >= 128.0 else 0.0
            out.putpixel((x, y), 1 if new > 0 else 0)
            err = (old - new) / 8.0
            for dx, dy in ((1, 0), (2, 0), (-1, 1), (0, 1), (1, 1), (0, 2)):
                nx, ny = x + dx, y + dy
                if 0 <= nx < w and 0 <= ny < h:
                    pix[ny][nx] += err
    return out


def convert_photo_bytes(store, filename: str, raw: bytes, dither: str = "atkinson", contrast: float = 1.15) -> Dict[str, Any]:
    title = Path(filename).stem
    slug = _slugify(title)
    pdir = store.data_dir / "photos"
    pdir.mkdir(parents=True, exist_ok=True)

    img = Image.open(io.BytesIO(raw))
    img = ImageOps.exif_transpose(img).convert("L")
    # Preserve aspect ratio for both X4 orientations. Keep the grayscale source
    # outside the public preview directory and discard EXIF after transposition.
    full = img.copy()
    full.thumbnail((1280, 1280), Image.Resampling.LANCZOS)
    full = ImageEnhance.Contrast(full).enhance(contrast)
    full.info.clear()
    frame_dir = store.data_dir / "x4-images"
    frame_dir.mkdir(exist_ok=True)
    full.save(frame_dir / f"{slug}.png")
    # Preserve a reader-sized rendition before reducing to the Waveshare panel.
    reader = ImageOps.pad(img, (400, 400), method=Image.Resampling.LANCZOS, color=255)
    reader = ImageEnhance.Contrast(reader).enhance(contrast)
    reader.convert("1", dither=Image.Dither.FLOYDSTEINBERG).save(pdir / f"{slug}.x4.png")
    img = ImageOps.fit(img, (200, 200), method=Image.Resampling.LANCZOS)
    if contrast != 1.0:
        img = ImageEnhance.Contrast(img).enhance(contrast)

    if dither == "floyd":
        bw = img.convert("1", dither=Image.Dither.FLOYDSTEINBERG)
    elif dither == "threshold":
        bw = img.point(lambda p: 255 if p >= 128 else 0, "1")
    else:
        bw = _dither_atkinson(img)

    # Pack into 5000-byte MSB-first EPD buffer (1=white, 0=black matching Waveshare EPD)
    packed = bw.tobytes()

    epimg_path = pdir / f"{slug}.epimg"
    prev_path = pdir / f"{slug}.png"
    epimg_path.write_bytes(packed)
    bw.save(prev_path)

    existing = list_photos(store)
    min_ord = min([int(p.get("order", 0)) for p in existing] or [1]) - 1
    meta = {
        "id": slug,
        "title": title,
        "dither": dither,
        "file": epimg_path.name,
        "preview": prev_path.name,
        "size_bytes": len(packed),
        "order": min_ord,
        "updated_ts": int(time.time()),
    }
    (pdir / f"{slug}.json").write_text(json.dumps(meta, ensure_ascii=False, indent=2), encoding="utf-8")
    return meta


def list_photos(store) -> List[Dict[str, Any]]:
    pdir = store.data_dir / "photos"
    out = []
    for m in sorted(pdir.glob("*.json")):
        try:
            # Calendar and morning brief metadata share this directory.
            item = json.loads(m.read_text(encoding="utf-8"))
            if item.get("id") and item.get("file") and item.get("preview"):
                out.append(item)
        except Exception:
            pass
    out.sort(key=lambda x: (int(x.get("order", 999999)), -int(x.get("updated_ts", 0)), x.get("id", "")))
    return out


def rename_photo(store, photo_id: str, new_title: str) -> Dict[str, Any]:
    p = store.data_dir / "photos" / f"{Path(photo_id).name}.json"
    if not p.exists():
        raise FileNotFoundError(f"Photo not found: {photo_id}")
    meta = json.loads(p.read_text(encoding="utf-8"))
    meta["title"] = (new_title or meta.get("title") or photo_id).strip()[:64]
    p.write_text(json.dumps(meta, ensure_ascii=False, indent=2), encoding="utf-8")
    return meta


def reorder_photos(store, ordered_ids: List[str]) -> List[Dict[str, Any]]:
    pdir = store.data_dir / "photos"
    cur = list_photos(store)
    order_map = {Path(pid).name: i for i, pid in enumerate(ordered_ids)}
    next_idx = len(order_map)
    for item in cur:
        pid = item["id"]
        idx = order_map.get(pid, next_idx)
        if pid not in order_map:
            next_idx += 1
        item["order"] = idx
        p = pdir / f"{pid}.json"
        if p.exists():
            p.write_text(json.dumps(item, ensure_ascii=False, indent=2), encoding="utf-8")
    return list_photos(store)


# ============================================================================
# 4. VOCABULARY (Starter Deck + CSV/JSON Import + SM-2 + Offline TTS Audio)
# ============================================================================

from backend.media.builtin_vocab import BUILTIN_DECKS, REMOTE_DECK_URLS


def ensure_starter_vocab(store) -> None:
    with store._conn() as conn:
        for deck_id, meta in BUILTIN_DECKS.items():
            for w, ph, m, ex, tr in meta["words"]:
                conn.execute(
                    """
                    INSERT OR IGNORE INTO vocab_words
                    (deck, word, phonetic, meaning, example, translation, source)
                    VALUES (?, ?, ?, ?, ?, ?, 'builtin')
                    """,
                    (deck_id, w, ph, m, ex, tr),
                )


def list_vocab_decks(store) -> List[Dict[str, Any]]:
    with store._conn() as conn:
        rows = conn.execute("SELECT deck, COUNT(*) AS cnt FROM vocab_words GROUP BY deck ORDER BY deck").fetchall()
    counts = {r["deck"]: r["cnt"] for r in rows}
    out = []
    for deck_id, meta in BUILTIN_DECKS.items():
        out.append({"id": deck_id, "name": meta["name"], "count": counts.pop(deck_id, 0), "builtin": True})
    for deck_id, cnt in counts.items():
        out.append({"id": deck_id, "name": f"自定义: {deck_id}", "count": cnt, "builtin": False})
    return out


def add_vocab_word(store, word: str, meaning: str, phonetic: str = "", example: str = "", translation: str = "", deck: Optional[str] = None, source: str = "voice") -> Dict[str, Any]:
    target_deck = deck or (store.get_setting("vocab") or {}).get("active_deck", "ielts")
    if target_deck == "starter_ielts":
        target_deck = "ielts"
    with store._conn() as conn:
        conn.execute(
            """
            INSERT INTO vocab_words (deck, word, phonetic, meaning, example, translation, source)
            VALUES (?, ?, ?, ?, ?, ?, ?)
            ON CONFLICT(deck, word) DO UPDATE SET
                phonetic=COALESCE(NULLIF(excluded.phonetic,''), phonetic),
                meaning=excluded.meaning,
                example=COALESCE(NULLIF(excluded.example,''), example),
                translation=COALESCE(NULLIF(excluded.translation,''), translation)
            """,
            (target_deck, word.strip(), phonetic, meaning.strip(), example, translation, source),
        )
    return {"deck": target_deck, "word": word.strip(), "meaning": meaning.strip()}


def import_vocab_bytes(store, deck_name: str, filename: str, raw: bytes) -> int:
    text = raw.decode("utf-8-sig", errors="replace")
    rows = []
    if filename.lower().endswith(".json"):
        items = json.loads(text)
        for it in items:
            if it.get("word") and it.get("meaning"):
                rows.append((
                    deck_name,
                    str(it["word"]).strip(),
                    str(it.get("phonetic", "")),
                    str(it["meaning"]).strip(),
                    str(it.get("example", "")),
                    str(it.get("translation", "")),
                    "import",
                ))
    else:
        reader = csv.DictReader(io.StringIO(text))
        for row in reader:
            w = (row.get("word") or row.get("Word") or "").strip()
            m = (row.get("meaning") or row.get("Meaning") or row.get("translation") or "").strip()
            if w and m:
                rows.append((
                    deck_name,
                    w,
                    str(row.get("phonetic", "")),
                    m,
                    str(row.get("example", "")),
                    str(row.get("zh_example", "")),
                    "import",
                ))
    if rows:
        with store._conn() as conn:
            conn.executemany(
                """
                INSERT INTO vocab_words (deck, word, phonetic, meaning, example, translation, source)
                VALUES (?, ?, ?, ?, ?, ?, ?)
                ON CONFLICT(deck, word) DO UPDATE SET
                    phonetic=COALESCE(NULLIF(excluded.phonetic,''), phonetic),
                    meaning=excluded.meaning,
                    example=COALESCE(NULLIF(excluded.example,''), example),
                    translation=COALESCE(NULLIF(excluded.translation,''), translation)
                """,
                rows,
            )
    return len(rows)


def review_vocab_word(store, word_id: int, known: bool) -> Dict[str, Any]:
    with store._conn() as conn:
        conn.execute("BEGIN IMMEDIATE")
        row = conn.execute("SELECT * FROM vocab_words WHERE id=?", (word_id,)).fetchone()
        if not row:
            return {"ok": False}
        return apply_vocab_review(conn, row, known, int(time.time()))


def apply_vocab_review(conn, row, known: bool, now: int) -> Dict[str, Any]:
    word_id = row["id"]
    reps = int(row["reps"])
    interval = float(row["interval_days"])
    ef = float(row["ease_factor"])
    if known:
        reps += 1
        interval = 1.0 if reps == 1 else (3.0 if reps == 2 else round(interval * ef, 1))
        ef = min(2.8, ef + 0.05)
        next_due = now + int(interval * 86400)
    else:
        reps = 0
        interval = 0.0
        ef = max(1.3, ef - 0.2)
        next_due = now + 300  # reappear in 5 min
    conn.execute(
        "UPDATE vocab_words SET reps=?, interval_days=?, ease_factor=?, next_due_ts=? WHERE id=?",
        (reps, interval, ef, next_due, word_id),
    )
    return {"ok": True, "word_id": word_id, "next_due_ts": next_due}


def list_vocab(store, deck: Optional[str] = None, limit: int = 100) -> List[Dict[str, Any]]:
    with store._conn() as conn:
        if deck:
            rows = conn.execute(
                "SELECT * FROM vocab_words WHERE deck=? ORDER BY next_due_ts ASC, id ASC LIMIT ?",
                (deck, int(limit)),
            ).fetchall()
        else:
            rows = conn.execute("SELECT * FROM vocab_words ORDER BY id DESC LIMIT ?", (int(limit),)).fetchall()
        return [dict(r) for r in rows]


def count_vocab(store, deck: Optional[str] = None) -> int:
    with store._conn() as conn:
        if deck:
            row = conn.execute("SELECT COUNT(*) AS c FROM vocab_words WHERE deck=?", (deck,)).fetchone()
        else:
            row = conn.execute("SELECT COUNT(*) AS c FROM vocab_words").fetchone()
        return int(row["c"]) if row else 0


async def download_online_vocab_deck(store, deck_id: str) -> Dict[str, Any]:
    """Download complete open-source wordlist (CET4/CET6/IELTS/TOEFL/Kaoyan/GRE/Oxford3000) into SQLite."""
    url = REMOTE_DECK_URLS.get(deck_id)
    if not url:
        raise ValueError(f"无在线词库源: {deck_id}")
    import httpx
    async with httpx.AsyncClient(timeout=25.0, follow_redirects=True) as client:
        r = await client.get(url)
        r.raise_for_status()
        items = r.json()

    rows = []
    for it in items:
        word = (it.get("name") or it.get("word") or "").strip()
        if not word or len(word) > 30:
            continue
        trans = it.get("trans")
        if isinstance(trans, list):
            meaning = "；".join(str(x).strip() for x in trans if str(x).strip())[:120]
        else:
            meaning = str(it.get("meaning") or trans or "").strip()[:120]
        if not meaning:
            continue
        ph_raw = (it.get("usphone") or it.get("ukphone") or it.get("phonetic") or "").strip()
        phonetic = f"/{ph_raw.strip('/')}/" if ph_raw else ""
        rows.append((deck_id, word, phonetic, meaning, "", "", "online"))

    with store._conn() as conn:
        conn.executemany(
            """
            INSERT INTO vocab_words (deck, word, phonetic, meaning, example, translation, source)
            VALUES (?, ?, ?, ?, ?, ?, ?)
            ON CONFLICT(deck, word) DO UPDATE SET
                phonetic=COALESCE(NULLIF(excluded.phonetic,''), phonetic),
                meaning=excluded.meaning
            """,
            rows,
        )
    return {"ok": True, "deck": deck_id, "imported": len(rows), "total": count_vocab(store, deck_id)}


ECDICT_FULL_URL = "https://raw.githubusercontent.com/skywind3000/ECDICT/master/ecdict.csv"


async def install_oxford_dictionary(store) -> Dict[str, Any]:
    """Stream ECDICT full English-Chinese dictionary (Oxford 3000 + Collins + Exam core ~50k entries)."""
    import httpx

    dict_rows = []
    oxford_rows = []
    async with httpx.AsyncClient(timeout=180.0, follow_redirects=True) as client:
        async with client.stream("GET", ECDICT_FULL_URL) as resp:
            resp.raise_for_status()
            header = None
            async for line in resp.aiter_lines():
                if not line:
                    continue
                if header is None:
                    header = next(csv.reader([line]))
                    continue
                try:
                    cols = next(csv.reader([line]))
                except Exception:
                    continue
                if len(cols) < 10:
                    continue
                w = cols[0].strip()
                phon = cols[1].strip()
                defn = cols[2].replace("\\n", "; ").strip()
                trans = cols[3].replace("\\n", "；").strip()
                collins_s = cols[5].strip()
                ox_s = cols[6].strip()
                tag = cols[7].strip()
                bnc_s = cols[8].strip()
                frq_s = cols[9].strip()

                if not w or not trans or len(w) > 36:
                    continue
                ox = 1 if ox_s == "1" else 0
                try:
                    col = int(collins_s) if collins_s else 0
                except ValueError:
                    col = 0
                try:
                    bnc = int(bnc_s) if bnc_s else 0
                except ValueError:
                    bnc = 0
                try:
                    frq = int(frq_s) if frq_s else 0
                except ValueError:
                    frq = 0

                # Keep all Oxford 3000, Collins 1-5, exam-tagged words, or top-30k frequency words (~50k total!)
                keep = (ox == 1) or (col >= 1) or bool(tag) or (0 < bnc <= 25000) or (0 < frq <= 25000)
                if not keep:
                    continue
                if phon and not phon.startswith("/"):
                    phon = f"/{phon}/"
                dict_rows.append((w.lower(), phon[:48], defn[:220], trans[:220], ox, col, tag[:48]))
                if ox == 1:
                    oxford_rows.append(("oxford", w, phon[:40], trans[:120], defn[:140], "牛津核心 3000"))

    with store._conn() as conn:
        conn.execute("DELETE FROM dict_entries")
        conn.executemany(
            """
            INSERT OR REPLACE INTO dict_entries
            (word, phonetic, definition, translation, oxford, collins, tag)
            VALUES (?, ?, ?, ?, ?, ?, ?)
            """,
            dict_rows,
        )
        conn.executemany(
            """
            INSERT OR IGNORE INTO vocab_words
            (deck, word, phonetic, meaning, example, translation, source)
            VALUES (?, ?, ?, ?, ?, ?, 'oxford')
            """,
            oxford_rows,
        )
        dict_total = conn.execute("SELECT COUNT(*) FROM dict_entries").fetchone()[0]
        ox_total = conn.execute("SELECT COUNT(*) FROM vocab_words WHERE deck='oxford'").fetchone()[0]
    return {"ok": True, "dict_total": dict_total, "oxford_deck_count": ox_total}


def lookup_dictionary(store, query: str, limit: int = 12) -> List[Dict[str, Any]]:
    q = (query or "").strip()
    if not q:
        return []
    ql = q.lower()
    with store._conn() as conn:
        # Exact match first, then prefix match, then Chinese translation substring match
        rows = conn.execute(
            """
            SELECT word, phonetic, definition, translation, oxford, collins, tag
            FROM dict_entries
            WHERE word = ? OR word LIKE ? OR translation LIKE ?
            ORDER BY (word = ?) DESC, oxford DESC, collins DESC, LENGTH(word) ASC
            LIMIT ?
            """,
            (ql, f"{ql}%", f"%{q}%", ql, max(1, min(30, limit))),
        ).fetchall()
        if rows:
            return [dict(r) for r in rows]
        # Fallback to vocab_words if dict_entries not yet downloaded
        vrows = conn.execute(
            """
            SELECT DISTINCT word, phonetic, example AS definition, meaning AS translation, 0 AS oxford, 0 AS collins, deck AS tag
            FROM vocab_words
            WHERE LOWER(word) LIKE ? OR meaning LIKE ?
            LIMIT ?
            """,
            (f"{ql}%", f"%{q}%", max(1, min(20, limit))),
        ).fetchall()
        return [dict(r) for r in vrows]


def count_dictionary(store) -> int:
    with store._conn() as conn:
        try:
            return int(conn.execute("SELECT COUNT(*) FROM dict_entries").fetchone()[0])
        except Exception:
            return 0


async def download_all_standard_vocab(store) -> Dict[str, Any]:
    """Download all standard decks (CET-4, CET-6, IELTS, TOEFL, Kaoyan, GRE, Oxford Daily 3000)."""
    results = {}
    for did in ("cet4", "cet6", "ielts", "toefl", "kaoyan", "gre", "daily"):
        try:
            res = await download_online_vocab_deck(store, did)
            results[did] = res["total"]
        except Exception as exc:
            results[did] = f"error: {str(exc)[:60]}"
    return {"ok": True, "decks": results, "total_words": count_vocab(store)}


_WORD_AUDIO_LOCKS: Dict[str, asyncio.Lock] = {}


async def synthesize_word_pcm(store, word: str) -> Path:
    """Synthesize a word pronunciation to 16kHz 16-bit mono PCM via edge-tts + ffmpeg."""
    clean = (word or "").strip()[:48]
    safe = re.sub(r"[^a-zA-Z0-9_-]", "_", clean.lower()) or "word"
    audio_dir = store.data_dir / "vocab" / "audio"
    audio_dir.mkdir(parents=True, exist_ok=True)
    out_path = audio_dir / f"{safe}.pcm"
    if out_path.exists() and out_path.stat().st_size > 100:
        return out_path
    lock = _WORD_AUDIO_LOCKS.setdefault(safe, asyncio.Lock())
    async with lock:
        if out_path.exists() and out_path.stat().st_size > 100:
            return out_path
        import edge_tts
        tmp_mp3 = audio_dir / f".{safe}.{os.getpid()}.mp3"
        tmp_pcm = audio_dir / f".{safe}.{os.getpid()}.pcm"
        try:
            comm = edge_tts.Communicate(clean, "en-US-JennyNeural")
            await comm.save(str(tmp_mp3))
            proc = await asyncio.create_subprocess_exec(
                "ffmpeg", "-y", "-i", str(tmp_mp3), "-ar", "16000", "-ac", "1", "-f", "s16le", str(tmp_pcm),
                stdout=asyncio.subprocess.DEVNULL, stderr=asyncio.subprocess.DEVNULL,
            )
            try:
                await asyncio.wait_for(proc.communicate(), timeout=15.0)
            except asyncio.TimeoutError:
                proc.kill()
                await proc.wait()
                raise RuntimeError("单词发音转码超时")
            if tmp_pcm.exists() and tmp_pcm.stat().st_size > 0:
                tmp_pcm.replace(out_path)
        finally:
            tmp_mp3.unlink(missing_ok=True)
            tmp_pcm.unlink(missing_ok=True)
        # Keep at most 200 cached PCM clips to bound SD-card usage.
        pcms = sorted(audio_dir.glob("*.pcm"), key=lambda p: p.stat().st_mtime)
        for stale in pcms[:-200]:
            stale.unlink(missing_ok=True)
        return out_path
