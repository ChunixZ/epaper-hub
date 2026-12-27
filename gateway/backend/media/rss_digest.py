"""RSS / Atom daily digest generator writing directly to the shared book shelf (X4 OPDS + Waveshare)."""

import asyncio
import datetime
import hashlib
import json
import re
import shutil
import time
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple
from urllib.parse import urljoin
from xml.etree import ElementTree as ET

import httpx
from bs4 import BeautifulSoup

from backend.media.converters import _validate_public_http_url

MAX_FEEDS = 20
MAX_FEED_BYTES = 1500 * 1024
MAX_ARTICLE_CHARS = 2400

DEFAULT_RSS_CFG: Dict[str, Any] = {
    "enabled": False,
    "hour": 7,
    "keep_days": 7,
    "feeds": [],
    "last_run_ts": 0,
    "last_result": None,
}


def _strip_html(text: str) -> str:
    if not text:
        return ""
    if "<" in text and ">" in text:
        soup = BeautifulSoup(text, "html.parser")
        for tag in soup(["script", "style"]):
            tag.decompose()
        for br in soup.find_all("br"):
            br.replace_with("\n")
        for blk in soup.find_all(["p", "div", "li", "blockquote", "h1", "h2", "h3", "h4", "h5", "h6", "tr"]):
            blk.append("\n")
        cleaned = soup.get_text()
    else:
        cleaned = text.strip()
    lines = [re.sub(r"[ \t]{2,}", " ", ln).strip() for ln in cleaned.splitlines()]
    cleaned = "\n".join(lines)
    cleaned = re.sub(r"\n{3,}", "\n\n", cleaned)
    return cleaned.strip()


def _local_tag(tag: str) -> str:
    return tag.rsplit("}", 1)[-1].lower() if "}" in tag else tag.lower()


def _child_text(elem: ET.Element, *names: str) -> str:
    wanted = {n.lower() for n in names}
    for child in elem:
        if _local_tag(child.tag) in wanted:
            txt = "".join(child.itertext()).strip()
            if txt:
                return txt
    return ""


def _atom_link(entry: ET.Element) -> str:
    for child in entry:
        if _local_tag(child.tag) == "link":
            href = (child.attrib.get("href") or "").strip()
            rel = (child.attrib.get("rel") or "alternate").strip().lower()
            if href and rel in ("alternate", ""):
                return href
            if not href and child.text and child.text.strip():
                return child.text.strip()
    return ""


def parse_feed_xml(raw: bytes, default_name: str = "RSS", max_items: int = 5) -> Tuple[str, List[Dict[str, str]]]:
    """Parse RSS 2.0 or Atom 1.0 XML bytes into normalized article dicts."""
    max_items = max(1, min(int(max_items), 20))
    root = ET.fromstring(raw)
    root_name = _local_tag(root.tag)

    feed_title = default_name
    entries: List[Dict[str, str]] = []

    if root_name == "rss" or root_name == "rdf":
        channel = next((c for c in root if _local_tag(c.tag) == "channel"), root)
        feed_title = _strip_html(_child_text(channel, "title")) or default_name
        items = [c for c in channel if _local_tag(c.tag) == "item"]
        if not items:
            items = [c for c in root if _local_tag(c.tag) == "item"]
        for item in items[:max_items]:
            title = _strip_html(_child_text(item, "title"))
            if not title:
                continue
            body = _child_text(item, "encoded", "content", "description")
            summary = _strip_html(body)[:MAX_ARTICLE_CHARS]
            entries.append({
                "title": title[:120],
                "link": _child_text(item, "link")[:300],
                "date": _child_text(item, "pubdate", "date")[:48],
                "summary": summary,
            })
    elif root_name == "feed":
        feed_title = _strip_html(_child_text(root, "title")) or default_name
        for entry in [c for c in root if _local_tag(c.tag) == "entry"][:max_items]:
            title = _strip_html(_child_text(entry, "title"))
            if not title:
                continue
            body = _child_text(entry, "content", "summary")
            summary = _strip_html(body)[:MAX_ARTICLE_CHARS]
            entries.append({
                "title": title[:120],
                "link": _atom_link(entry)[:300],
                "date": _child_text(entry, "published", "updated")[:48],
                "summary": summary,
            })
    else:
        raise ValueError(f"不支持的订阅源根元素: {root_name}")

    return feed_title[:48], entries


def get_rss_config(store) -> Dict[str, Any]:
    saved = store.get_setting("rss_feeds") or {}
    cfg = dict(DEFAULT_RSS_CFG)
    cfg.update(saved)
    cfg["enabled"] = bool(cfg.get("enabled", False))
    cfg["hour"] = max(0, min(23, int(cfg.get("hour", 7) or 7)))
    cfg["keep_days"] = max(1, min(30, int(cfg.get("keep_days", 7) or 7)))
    cfg["feeds"] = list(cfg.get("feeds") or [])
    return cfg


def save_rss_config(store, body: Dict[str, Any], *, validate_urls: bool = True) -> Dict[str, Any]:
    cfg = get_rss_config(store)
    if "enabled" in body:
        cfg["enabled"] = bool(body["enabled"])
    if "hour" in body:
        cfg["hour"] = max(0, min(23, int(body["hour"])))
    if "keep_days" in body:
        cfg["keep_days"] = max(1, min(30, int(body["keep_days"])))
    if "feeds" in body:
        raw_feeds = body["feeds"]
        if not isinstance(raw_feeds, list) or len(raw_feeds) > MAX_FEEDS:
            raise ValueError(f"订阅源数量不能超过 {MAX_FEEDS} 个")
        cleaned = []
        seen_urls = set()
        for item in raw_feeds:
            if not isinstance(item, dict):
                continue
            url = str(item.get("url") or "").strip()
            if not url:
                continue
            if validate_urls:
                url = _validate_public_http_url(url)
            if url in seen_urls:
                continue
            seen_urls.add(url)
            name = str(item.get("name") or "").strip()[:48] or url
            fid = hashlib.sha256(url.encode("utf-8")).hexdigest()[:12]
            cleaned.append({
                "id": fid,
                "name": name,
                "url": url,
                "max_items": max(1, min(20, int(item.get("max_items", 5) or 5))),
                "enabled": bool(item.get("enabled", True)),
            })
        cfg["feeds"] = cleaned
    store.set_setting("rss_feeds", cfg)
    return cfg


async def _fetch_feed_bytes(
    url: str, *, transport: Optional[httpx.AsyncBaseTransport] = None, validate_url: bool = True
) -> bytes:
    current = await asyncio.to_thread(_validate_public_http_url, url) if validate_url else url
    kwargs: Dict[str, Any] = {"timeout": 15.0, "follow_redirects": False}
    if transport is not None:
        kwargs["transport"] = transport
    async with httpx.AsyncClient(**kwargs) as client:
        for _ in range(4):
            async with client.stream("GET", current, headers={"User-Agent": "ePaperHub-RSS/1.0"}) as r:
                if r.status_code in (301, 302, 303, 307, 308) and r.headers.get("location"):
                    nxt = urljoin(current, r.headers["location"])
                    current = await asyncio.to_thread(_validate_public_http_url, nxt) if validate_url else nxt
                    continue
                r.raise_for_status()
                buf = bytearray()
                async for chunk in r.aiter_bytes():
                    buf.extend(chunk)
                    if len(buf) > MAX_FEED_BYTES:
                        raise ValueError("RSS 源体积超过 1.5 MB 限制")
                return bytes(buf)
        raise ValueError("RSS 重定向次数过多")


def _prune_old_digests(store, keep_days: int) -> int:
    books_dir = store.data_dir / "books"
    if not books_dir.is_dir():
        return 0
    digests = []
    for folder in sorted(books_dir.glob("rss-digest-*"), reverse=True):
        meta_path = folder / "meta.json"
        if not folder.is_dir() or not meta_path.is_file():
            continue
        try:
            meta = json.loads(meta_path.read_text(encoding="utf-8"))
        except Exception:
            continue
        if meta.get("source") == "rss_digest":
            digests.append(folder)
    removed = 0
    for stale in digests[keep_days:]:
        shutil.rmtree(stale, ignore_errors=True)
        removed += 1
    return removed


async def generate_rss_digest(
    store,
    *,
    force: bool = False,
    transport: Optional[httpx.AsyncBaseTransport] = None,
    validate_urls: bool = True,
) -> Dict[str, Any]:
    """Fetch all enabled RSS/Atom feeds and publish today's digest book to data/books/."""
    cfg = get_rss_config(store)
    if not force and not cfg["enabled"]:
        return {"ok": True, "skipped": True, "reason": "disabled"}

    active_feeds = [f for f in cfg["feeds"] if f.get("enabled", True)]
    if not active_feeds:
        return {"ok": False, "error": "尚未配置已启用的 RSS 订阅源"}

    tz = datetime.timezone(datetime.timedelta(hours=8))
    today = datetime.datetime.now(tz).date()
    date_compact = today.strftime("%Y%m%d")
    date_label = today.isoformat()

    sections: List[str] = []
    seen_titles = set()
    total_articles = 0
    errors: List[str] = []

    async def _load_one(feed: Dict[str, Any]):
        raw = await _fetch_feed_bytes(feed["url"], transport=transport, validate_url=validate_urls)
        return feed, parse_feed_xml(raw, default_name=feed.get("name") or feed["url"], max_items=feed.get("max_items", 5))

    results = await asyncio.gather(*(_load_one(f) for f in active_feeds), return_exceptions=True)
    chapter_no = 0
    for feed, outcome in zip(active_feeds, results):
        if isinstance(outcome, Exception):
            errors.append(f"{feed.get('name', feed['url'])}: {outcome}")
            continue
        _, (feed_title, items) = outcome
        chosen = []
        for art in items:
            key = (art.get("link") or art["title"]).strip().lower()
            if key in seen_titles:
                continue
            seen_titles.add(key)
            chosen.append(art)
        if not chosen:
            continue
        chapter_no += 1
        lines = [f"第{chapter_no}章 {feed.get('name') or feed_title}", ""]
        for idx, art in enumerate(chosen, 1):
            lines.append(f"{idx}. {art['title']}")
            if art.get("date"):
                lines.append(f"时间：{art['date']}")
            if art.get("summary"):
                lines.append(art["summary"])
            lines.append("")
            total_articles += 1
        sections.append("\n".join(lines).strip())

    if total_articles == 0:
        res = {"ok": False, "error": "未能抓取到任何有效文章", "errors": errors}
        cfg["last_run_ts"] = int(time.time())
        cfg["last_result"] = res
        store.set_setting("rss_feeds", cfg)
        return res

    header = f"每日精选 {date_label}\n共收录 {chapter_no} 个订阅源、{total_articles} 篇文章。\n\n"
    full_text = header + "\n\n".join(sections) + "\n"
    encoded = full_text.encode("utf-8")

    book_id = f"rss-digest-{date_compact}"
    bdir = store.data_dir / "books" / book_id
    bdir.mkdir(parents=True, exist_ok=True)
    tmp_txt = bdir / "content.txt.tmp"
    tmp_txt.write_bytes(encoded)
    tmp_txt.replace(bdir / "content.txt")
    for cached in bdir.glob("x4-*.epub"):
        cached.unlink(missing_ok=True)

    meta = {
        "id": book_id,
        "title": f"每日精选 {date_label}",
        "orig_ext": "RSS",
        "source": "rss_digest",
        "size_bytes": len(encoded),
        "char_count": len(full_text),
        "sha256": hashlib.sha256(encoded).hexdigest()[:16],
        "updated_ts": int(time.time()),
        "chapters": [],
    }
    tmp_meta = bdir / "meta.json.tmp"
    tmp_meta.write_text(json.dumps(meta, ensure_ascii=False, indent=2), encoding="utf-8")
    tmp_meta.replace(bdir / "meta.json")

    pruned = _prune_old_digests(store, cfg["keep_days"])
    res = {
        "ok": True,
        "book_id": book_id,
        "title": meta["title"],
        "feeds_ok": chapter_no,
        "articles": total_articles,
        "size_bytes": len(encoded),
        "pruned": pruned,
        "errors": errors,
    }
    cfg["last_run_ts"] = int(time.time())
    cfg["last_result"] = res
    store.set_setting("rss_feeds", cfg)
    return res
