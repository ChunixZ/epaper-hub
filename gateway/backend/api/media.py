import asyncio
import hashlib
import re
import shutil
from pathlib import Path
from typing import Any, Dict, Optional

from fastapi import APIRouter, Depends, File, Form, HTTPException, Query, UploadFile
from fastapi.responses import FileResponse, Response
from backend.media import x4_library

from backend.media.converters import (
    add_vocab_word,
    build_epf_font,
    convert_book_bytes,
    convert_photo_bytes,
    count_dictionary,
    count_vocab,
    download_all_standard_vocab,
    download_online_vocab_deck,
    import_book_from_url,
    import_vocab_bytes,
    install_oxford_dictionary,
    list_books,
    list_fonts,
    list_photos,
    list_vocab,
    list_vocab_decks,
    lookup_dictionary,
    rename_book,
    rename_photo,
    reorder_photos,
    review_vocab_word,
    synthesize_word_pcm,
)
from backend.media.daily_calendar import ensure_daily_calendar, generate_morning_brief
from backend.media.rss_digest import generate_rss_digest, get_rss_config, save_rss_config
from backend.media.starter_pack import install_starter_books, install_starter_fonts
from backend.media.starter_photos import install_starter_photos
from backend.runtime import (
    calendar_svc,
    host_monitor,
    store,
    verify_admin,
    verify_device,
    weather_svc,
)

router = APIRouter()

_SAFE_SEGMENT_RE = re.compile(r"^[A-Za-z0-9._-]{1,120}$")
MAX_BOOK_BYTES = 20 * 1024 * 1024
MAX_FONT_BYTES = 25 * 1024 * 1024
MAX_PHOTO_BYTES = 15 * 1024 * 1024
MAX_VOCAB_BYTES = 10 * 1024 * 1024


def _safe_segment(value: str) -> str:
    s = (value or "").strip()
    if not s or s in (".", "..") or "/" in s or "\\" in s or not _SAFE_SEGMENT_RE.fullmatch(s):
        raise HTTPException(status_code=400, detail="Invalid identifier")
    return s


def _safe_child(root: Path, *parts: str) -> Path:
    base = root.resolve()
    candidate = base
    for part in parts:
        candidate = candidate / _safe_segment(part)
    resolved = candidate.resolve()
    if not resolved.is_relative_to(base) or resolved == base:
        raise HTTPException(status_code=400, detail="Invalid path")
    return resolved


async def _read_upload_limited(file: UploadFile, max_bytes: int) -> bytes:
    buf = bytearray()
    while True:
        chunk = await file.read(65536)
        if not chunk:
            break
        buf.extend(chunk)
        if len(buf) > max_bytes:
            raise HTTPException(status_code=413, detail="Uploaded file too large")
    return bytes(buf)


@router.get("/api/v1/sync/manifest", dependencies=[Depends(verify_device)])
async def device_sync_manifest():
    deck = (store.get_setting("vocab") or {}).get("active_deck", "ielts")
    if deck == "starter_ielts":
        deck = "ielts"
    modes_cfg = store.get_setting("modes") or []
    enabled_modes = [m["id"] for m in modes_cfg if m.get("enabled", True) or m.get("locked")]
    if "settings" not in enabled_modes:
        enabled_modes.append("settings")
    disp = store.get_setting("display") or {}
    sb_list = [str(x) for x in (disp.get("standby_photos") or []) if x]
    if not sb_list and disp.get("standby_photo"):
        sb_list = [str(disp["standby_photo"])]
    # Hash the actual panel bytes, including old uploads and built-in covers
    # that have no digest in their stored metadata.
    photos = list_photos(store)
    for photo in photos:
        path = store.data_dir / "photos" / Path(photo["file"]).name
        try:
            photo["sha256"] = hashlib.sha256(path.read_bytes()).hexdigest()[:16]
        except OSError:
            photo.pop("sha256", None)
    return {
        "books": list_books(store),
        "fonts": list_fonts(store),
        "active_font": disp.get("active_font", ""),
        "system_font_px": int(disp.get("book_font_size", 20) or 20),
        "photos": photos,
        "standby_photo": sb_list[0] if sb_list else "",
        "standby_photos": sb_list,
        "daily_calendar_enabled": bool(disp.get("daily_calendar_enabled", True)),
        "daily_calendar_date": ensure_daily_calendar(store, force=False).get("date", ""),
        "photo_interval_min": int(disp.get("photo_interval_min", 0) or 0),
        "modes": enabled_modes,
        "vocab_deck": deck,
        "vocab_count": count_vocab(store, deck=deck),
    }


@router.get("/api/v1/sync/book/{book_id}/{filename}", dependencies=[Depends(verify_device)])
async def device_sync_book_file(book_id: str, filename: str):
    if filename not in ("content.txt", "toc.json", "meta.json"):
        raise HTTPException(status_code=400, detail="Invalid filename")
    path = _safe_child(store.data_dir / "books", book_id, filename)
    if not path.is_file():
        raise HTTPException(status_code=404, detail="Not found")
    return FileResponse(path)


@router.get("/api/v1/sync/font/{font_id}/{filename}", dependencies=[Depends(verify_device)])
async def device_sync_font_file(font_id: str, filename: str):
    path = _safe_child(store.data_dir / "fonts", font_id, filename)
    if not path.is_file():
        raise HTTPException(status_code=404, detail="Not found")
    return FileResponse(path)


@router.get("/api/v1/sync/photo/{filename}", dependencies=[Depends(verify_device)])
async def device_sync_photo_file(filename: str):
    path = _safe_child(store.data_dir / "photos", filename)
    if not path.is_file():
        raise HTTPException(status_code=404, detail="Not found")
    return FileResponse(path)


@router.get("/api/v1/vocab/deck", dependencies=[Depends(verify_device)])
async def device_vocab_deck(limit: int = 60, deck: Optional[str] = None):
    if deck and deck.strip():
        chosen = deck.strip()
    else:
        chosen = (store.get_setting("vocab") or {}).get("active_deck", "ielts")
    if chosen == "starter_ielts":
        chosen = "ielts"
    # Return a compact batch (<= 60 due words, ~8-10 KB) so ESP32-S3 loads instantly from TF card!
    lim = max(10, min(80, int(limit)))
    return {
        "deck": chosen,
        "total": count_vocab(store, deck=chosen),
        "words": list_vocab(store, deck=chosen, limit=lim),
    }


@router.get("/api/v1/dict/lookup", dependencies=[Depends(verify_device)])
async def device_dict_lookup(q: str, limit: int = 8):
    return {"query": q, "results": lookup_dictionary(store, q, limit=limit)}


@router.get("/api/v1/vocab/audio/{word}", dependencies=[Depends(verify_device)])
async def device_vocab_audio(word: str):
    path = await synthesize_word_pcm(store, word)
    return FileResponse(path, media_type="application/octet-stream")


@router.get("/api/v1/x4/opds", dependencies=[Depends(verify_device)])
def reader_catalog(page: int = Query(1, ge=1, le=100000)):
    return Response(x4_library.catalog(list_books(store), page), media_type=x4_library.FEED,
                    headers={"Cache-Control": "private, no-store"})


@router.get("/api/v1/x4/opds/{book_id}.epub", dependencies=[Depends(verify_device)])
def reader_epub(book_id: str):
    try:
        path = x4_library.download_path(store, book_id)
    except FileNotFoundError:
        raise HTTPException(status_code=404, detail="Book not found")
    except ValueError:
        raise HTTPException(status_code=422, detail="Cannot convert book")
    return FileResponse(path, media_type=x4_library.EPUB, filename=book_id + ".epub",
                        headers={"Cache-Control": "private, no-store"})


@router.get("/api/admin/books", dependencies=[Depends(verify_admin)])
async def admin_list_books():
    return {"books": list_books(store)}


@router.post("/api/admin/books/upload", dependencies=[Depends(verify_admin)])
async def admin_upload_book(file: UploadFile = File(...)):
    raw = await _read_upload_limited(file, MAX_BOOK_BYTES)
    try:
        meta = await asyncio.to_thread(convert_book_bytes, store, file.filename or "book.txt", raw)
        return {"ok": True, "book": meta}
    except Exception as exc:
        raise HTTPException(status_code=400, detail=str(exc))


@router.post("/api/admin/books/url", dependencies=[Depends(verify_admin)])
async def admin_import_url(body: Dict[str, Any]):
    url = (body.get("url") or "").strip()
    title = (body.get("title") or "").strip()
    if not url:
        raise HTTPException(status_code=400, detail="URL required")
    try:
        meta = await import_book_from_url(store, url, custom_title=title)
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc))
    return {"ok": True, "book": meta}


@router.post("/api/v1/books/url", dependencies=[Depends(verify_device)])
async def device_import_url(body: Dict[str, Any]):
    """Read-Later endpoint callable from iOS Shortcuts / companion tools via device token."""
    url = (body.get("url") or "").strip()
    title = (body.get("title") or "").strip()
    if not url:
        raise HTTPException(status_code=400, detail="URL required")
    try:
        meta = await import_book_from_url(store, url, custom_title=title)
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc))
    return {"ok": True, "book": meta}


@router.post("/api/admin/books/starter", dependencies=[Depends(verify_admin)])
async def admin_install_starter_books():
    return await install_starter_books(store)


@router.put("/api/admin/books/{book_id}", dependencies=[Depends(verify_admin)])
async def admin_rename_book(book_id: str, body: Dict[str, Any]):
    safe_id = _safe_segment(book_id)
    try:
        meta = rename_book(store, safe_id, str(body.get("title") or ""))
        return {"ok": True, "book": meta}
    except FileNotFoundError:
        raise HTTPException(status_code=404, detail="Book not found")


@router.delete("/api/admin/books/{book_id}", dependencies=[Depends(verify_admin)])
async def admin_delete_book(book_id: str):
    target = _safe_child(store.data_dir / "books", book_id)
    if target.is_dir():
        shutil.rmtree(target)
    return {"ok": True}


@router.get("/api/admin/rss", dependencies=[Depends(verify_admin)])
async def admin_get_rss():
    return get_rss_config(store)


@router.put("/api/admin/rss", dependencies=[Depends(verify_admin)])
async def admin_update_rss(body: Dict[str, Any]):
    try:
        cfg = await asyncio.to_thread(save_rss_config, store, body)
        return {"ok": True, **cfg}
    except ValueError as exc:
        raise HTTPException(status_code=422, detail=str(exc))


@router.post("/api/admin/rss/run", dependencies=[Depends(verify_admin)])
async def admin_run_rss():
    res = await generate_rss_digest(store, force=True)
    if not res.get("ok"):
        raise HTTPException(status_code=400, detail=res.get("error") or "RSS 抓取失败")
    return res


# --- Fonts ---


@router.get("/api/admin/fonts", dependencies=[Depends(verify_admin)])
async def admin_list_fonts():
    return {
        "fonts": list_fonts(store),
        "active": (store.get_setting("display") or {}).get("active_font", "default"),
    }


@router.post("/api/admin/fonts/upload", dependencies=[Depends(verify_admin)])
async def admin_upload_font(file: UploadFile = File(...)):
    raw = await _read_upload_limited(file, MAX_FONT_BYTES)
    meta = await asyncio.to_thread(build_epf_font, store, file.filename or "font.ttf", raw)
    return {"ok": True, "font": meta}


@router.get("/api/admin/fonts/{font_id}/preview.png")
async def admin_font_preview(font_id: str):
    p = _safe_child(store.data_dir / "fonts", font_id, "preview.png")
    if not p.is_file():
        raise HTTPException(status_code=404, detail="Not found")
    return FileResponse(p, media_type="image/png")


@router.post("/api/admin/fonts/starter", dependencies=[Depends(verify_admin)])
async def admin_install_starter_fonts():
    return await install_starter_fonts(store)


@router.put("/api/admin/fonts/active", dependencies=[Depends(verify_admin)])
async def admin_set_active_font(body: Dict[str, Any]):
    d = store.get_setting("display") or {}
    d["active_font"] = (body.get("font_id") or "default").strip()
    store.set_setting("display", d)
    return {"ok": True, "active_font": d["active_font"]}


@router.delete("/api/admin/fonts/{font_id}", dependencies=[Depends(verify_admin)])
async def admin_delete_font(font_id: str):
    target = _safe_child(store.data_dir / "fonts", font_id)
    if target.is_dir():
        shutil.rmtree(target)
    return {"ok": True}


# --- Photos ---


@router.get("/api/admin/photos", dependencies=[Depends(verify_admin)])
async def admin_list_photos():
    disp = store.get_setting("display") or {}
    sb_list = [str(x) for x in (disp.get("standby_photos") or []) if x]
    if not sb_list and disp.get("standby_photo"):
        sb_list = [str(disp["standby_photo"])]
    return {
        "photos": list_photos(store),
        "standby_photo": sb_list[0] if sb_list else "",
        "standby_photos": sb_list,
        "daily_calendar_enabled": bool(disp.get("daily_calendar_enabled", True)),
        "daily_calendar_date": ensure_daily_calendar(store, force=False).get("date", ""),
        "photo_interval_min": int(disp.get("photo_interval_min", 0) or 0),
    }


@router.post("/api/admin/photos/upload", dependencies=[Depends(verify_admin)])
async def admin_upload_photo(
    file: UploadFile = File(...),
    dither: str = Form(default="atkinson"),
    contrast: float = Form(default=1.15),
):
    raw = await _read_upload_limited(file, MAX_PHOTO_BYTES)
    meta = await asyncio.to_thread(
        convert_photo_bytes, store, file.filename or "photo.png", raw, dither=dither, contrast=contrast
    )
    return {"ok": True, "photo": meta}


@router.post("/api/admin/photos/starter", dependencies=[Depends(verify_admin)])
async def admin_install_starter_photos():
    return await asyncio.to_thread(install_starter_photos, store)


@router.put("/api/admin/photos/reorder", dependencies=[Depends(verify_admin)])
async def admin_reorder_photos(body: Dict[str, Any]):
    ids = body.get("ids") or []
    return {"ok": True, "photos": reorder_photos(store, [str(x) for x in ids])}


@router.put("/api/admin/photos/{photo_id}", dependencies=[Depends(verify_admin)])
async def admin_rename_photo(photo_id: str, body: Dict[str, Any]):
    safe_id = _safe_segment(photo_id)
    try:
        meta = rename_photo(store, safe_id, str(body.get("title") or ""))
        return {"ok": True, "photo": meta}
    except FileNotFoundError:
        raise HTTPException(status_code=404, detail="Photo not found")


@router.get("/api/admin/photos/{filename}")
async def admin_photo_preview(filename: str):
    if not filename.lower().endswith(".png"):
        raise HTTPException(status_code=404, detail="Not found")
    p = _safe_child(store.data_dir / "photos", filename)
    if not p.is_file():
        raise HTTPException(status_code=404, detail="Not found")
    return FileResponse(p, media_type="image/png")


@router.delete("/api/admin/photos/{photo_id}", dependencies=[Depends(verify_admin)])
async def admin_delete_photo(photo_id: str):
    safe_id = _safe_segment(photo_id)
    pdir = store.data_dir / "photos"
    (store.data_dir / "x4-images" / f"{safe_id}.png").unlink(missing_ok=True)
    frame = store.get_setting("x4_frame") or {}
    if frame.get("wallpaper") == safe_id:
        store.set_setting("x4_frame", {**frame, "wallpaper": ""})
    for ext in (".json", ".epimg", ".png", ".x4.png"):
        (pdir / f"{safe_id}{ext}").unlink(missing_ok=True)
    return {"ok": True}


# --- Vocab ---


@router.get("/api/admin/vocab", dependencies=[Depends(verify_admin)])
async def admin_list_vocab(deck: Optional[str] = None, limit: int = 80):
    cfg = store.get_setting("vocab") or {}
    active = deck or cfg.get("active_deck", "ielts")
    if active == "starter_ielts":
        active = "ielts"
    return {
        "config": {**cfg, "active_deck": active},
        "decks": list_vocab_decks(store),
        "total": count_vocab(store, deck=active),
        "words": list_vocab(store, deck=active, limit=min(200, max(20, limit))),
        "dict_count": count_dictionary(store),
    }


@router.post("/api/admin/dict/install", dependencies=[Depends(verify_admin)])
async def admin_install_oxford_dict():
    return await install_oxford_dictionary(store)


@router.get("/api/admin/dict/lookup", dependencies=[Depends(verify_admin)])
async def admin_dict_lookup(q: str, limit: int = 12):
    return {
        "query": q,
        "results": lookup_dictionary(store, q, limit=limit),
        "dict_count": count_dictionary(store),
    }


@router.post("/api/admin/vocab/download", dependencies=[Depends(verify_admin)])
async def admin_download_vocab(body: Dict[str, Any]):
    deck = (body.get("deck") or "all").strip()
    if deck == "all":
        return await download_all_standard_vocab(store)
    return await download_online_vocab_deck(store, deck)


@router.put("/api/admin/vocab/active", dependencies=[Depends(verify_admin)])
async def admin_set_vocab_deck(body: Dict[str, Any]):
    cfg = store.get_setting("vocab") or {}
    cfg["active_deck"] = body.get("deck", "ielts")
    if "daily_goal" in body:
        cfg["daily_goal"] = int(body["daily_goal"])
    store.set_setting("vocab", cfg)
    return {"ok": True, "config": cfg}


@router.post("/api/admin/vocab/add", dependencies=[Depends(verify_admin)])
async def admin_add_vocab(body: Dict[str, Any]):
    return add_vocab_word(
        store,
        body["word"],
        body["meaning"],
        body.get("phonetic", ""),
        body.get("example", ""),
        body.get("translation", ""),
        deck=body.get("deck"),
        source="manual",
    )


@router.post("/api/admin/vocab/import", dependencies=[Depends(verify_admin)])
async def admin_import_vocab(file: UploadFile = File(...), deck: str = Form(default="custom")):
    raw = await _read_upload_limited(file, MAX_VOCAB_BYTES)
    cnt = await asyncio.to_thread(import_vocab_bytes, store, deck, file.filename or "vocab.csv", raw)
    return {"ok": True, "imported": cnt, "deck": deck}


@router.post("/api/admin/vocab/review/{word_id}", dependencies=[Depends(verify_admin)])
async def admin_review_vocab(word_id: int, body: Dict[str, Any]):
    return review_vocab_word(store, word_id, bool(body.get("known", True)))


@router.get("/api/v1/daily/calendar.epimg", dependencies=[Depends(verify_device)])
async def device_daily_calendar_epimg():
    ensure_daily_calendar(store, force=False)
    p = store.data_dir / "photos" / "daily_calendar.epimg"
    if not p.exists():
        raise HTTPException(status_code=404, detail="Daily calendar not generated")
    return FileResponse(p, media_type="application/octet-stream", filename="daily_calendar.epimg")


@router.get("/api/admin/daily/calendar", dependencies=[Depends(verify_admin)])
async def admin_daily_calendar_info():
    meta = ensure_daily_calendar(store, force=False)
    disp = store.get_setting("display") or {}
    return {
        "enabled": bool(disp.get("daily_calendar_enabled", True)),
        "preview_url": "/api/admin/daily/calendar.png",
        **meta,
    }


@router.get("/api/admin/daily/calendar.png")
async def admin_daily_calendar_png():
    ensure_daily_calendar(store, force=False)
    p = store.data_dir / "photos" / "daily_calendar.png"
    if not p.exists():
        raise HTTPException(status_code=404, detail="Daily calendar preview not found")
    return FileResponse(p, media_type="image/png")


@router.post("/api/admin/daily/calendar/generate", dependencies=[Depends(verify_admin)])
async def admin_daily_calendar_generate():
    meta = ensure_daily_calendar(store, force=True)
    disp = store.get_setting("display") or {}
    return {"ok": True, "enabled": bool(disp.get("daily_calendar_enabled", True)), **meta}


@router.put("/api/admin/daily/calendar/toggle", dependencies=[Depends(verify_admin)])
async def admin_daily_calendar_toggle(body: Dict[str, Any]):
    disp = store.get_setting("display") or {}
    disp["daily_calendar_enabled"] = bool(body.get("enabled", True))
    store.set_setting("display", disp)
    return {"ok": True, "enabled": disp["daily_calendar_enabled"]}


@router.get("/api/v1/daily/brief.epimg", dependencies=[Depends(verify_device)])
async def device_morning_brief_epimg():
    p = store.data_dir / "photos" / "morning_brief.epimg"
    if not p.exists():
        generate_morning_brief(store, weather_svc.get_cached(), host_monitor.get_cached(), calendar_svc.get_upcoming(days=2))
    return FileResponse(p, media_type="application/octet-stream", filename="morning_brief.epimg")


@router.get("/api/admin/daily/brief", dependencies=[Depends(verify_admin)])
async def admin_morning_brief_generate():
    return generate_morning_brief(store, weather_svc.get_cached(), host_monitor.get_cached(), calendar_svc.get_upcoming(days=2))


@router.get("/api/admin/daily/brief.png")
async def admin_morning_brief_png():
    p = store.data_dir / "photos" / "morning_brief.png"
    if not p.exists():
        generate_morning_brief(store, weather_svc.get_cached(), host_monitor.get_cached(), calendar_svc.get_upcoming(days=2))
    return FileResponse(p, media_type="image/png")
