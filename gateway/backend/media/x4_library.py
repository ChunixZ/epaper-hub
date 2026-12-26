"""Small OPDS 1.x feeds and SD-ready EPUBs for the X4."""
import hashlib
import json
import re
import tempfile
import zipfile
from datetime import datetime, timezone
from pathlib import Path
from xml.etree import ElementTree as ET
from xml.sax.saxutils import escape

from .converters import CHAPTER_RE

ROOT = "/api/v1/x4/opds"
FEED = "application/atom+xml;profile=opds-catalog;kind=acquisition"
EPUB = "application/epub+zip"
BOOK_ID = re.compile(r"[a-zA-Z0-9_-]{1,80}")
PAGE_SIZE = 10
INVALID = re.compile(r"[^\t\n\r\x20-\ud7ff\ue000-\ufffd\U00010000-\U0010ffff]")


def stamp(ts):
    return datetime.fromtimestamp(ts, timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def catalog(books, page):
    books = [b for b in books if BOOK_ID.fullmatch(b["id"])]
    start = (page - 1) * PAGE_SIZE
    feed = ET.Element("feed", xmlns="http://www.w3.org/2005/Atom",
                      attrib={"xmlns:opensearch": "http://a9.com/-/spec/opensearch/1.1/"})
    ET.SubElement(feed, "id").text = "urn:epaper-hub:books"
    ET.SubElement(feed, "title").text = "ePaper Hub"
    ET.SubElement(feed, "updated").text = stamp(max((b["updated_ts"] for b in books), default=0))
    ET.SubElement(ET.SubElement(feed, "author"), "name").text = "ePaper Hub"
    for key, value in (("totalResults", len(books)), ("startIndex", start + 1), ("itemsPerPage", PAGE_SIZE)):
        ET.SubElement(feed, "opensearch:" + key).text = str(value)
    links = {"self": page, "start": 1}
    if page > 1:
        links["previous"] = page - 1
    if start + PAGE_SIZE < len(books):
        links["next"] = page + 1
    for rel, number in links.items():
        ET.SubElement(feed, "link", rel=rel, href=f"{ROOT}?page={number}", type=FEED)
    for b in books[start:start + PAGE_SIZE]:
        entry = ET.SubElement(feed, "entry")
        ET.SubElement(entry, "id").text = "urn:epaper-hub:" + b["id"]
        ET.SubElement(entry, "title").text = INVALID.sub("", b["title"]).strip()[:80] or b["id"]
        ET.SubElement(entry, "updated").text = stamp(b["updated_ts"])
        ET.SubElement(entry, "summary").text = "Original EPUB" if b.get("epub_original") else "Text edition"
        ET.SubElement(entry, "link", rel="http://opds-spec.org/acquisition",
                      href=f"{ROOT}/{b['id']}.epub", type=EPUB)
    return ET.tostring(feed, encoding="utf-8", xml_declaration=True)


def sections(text):
    # Limit the size of each chapter on low-memory readers, even for one long line.
    current = []
    size = 0
    for line in text.splitlines():
        line = line.strip()
        if not line:
            continue
        for at in range(0, len(line), 10000):
            part = line[at:at + 10000]
            if current and (size + len(part) > 12000 or CHAPTER_RE.fullmatch(part)):
                yield current
                current, size = [], 0
            current.append(part)
            size += len(part)
    if current:
        yield current


def write_epub(out, title, uid, text):
    from ebooklib import epub
    book = epub.EpubBook()
    book.set_identifier("urn:epaper-hub:" + uid)
    book.set_title(INVALID.sub("", title))
    book.set_language("zh")
    for number, lines in enumerate(sections(INVALID.sub("", text)), 1):
        chapter = epub.EpubHtml(title=lines[0][:40], file_name=f"c{number}.xhtml", lang="zh")
        chapter.content = "<html><body>" + "".join("<p>" + escape(line) + "</p>" for line in lines) + "</body></html>"
        book.add_item(chapter)
        book.spine.append(chapter)
        book.toc.append(chapter)
    if not book.spine:
        raise ValueError("No readable text")
    book.add_item(epub.EpubNcx())
    book.add_item(epub.EpubNav())
    epub.write_epub(out, book, {"raise_exceptions": True})


def download_path(store, book_id):
    if not BOOK_ID.fullmatch(book_id):
        raise FileNotFoundError
    folder = store.data_dir / "books" / book_id
    meta = json.loads((folder / "meta.json").read_text(encoding="utf-8"))
    if meta["id"] != book_id:
        raise FileNotFoundError
    if meta.get("epub_original"):
        path = folder / "original.epub"
        if path.is_file():
            return path
        raise FileNotFoundError
    # Cache by both text and title. A rename must also change the EPUB metadata.
    key = hashlib.sha256((meta["sha256"] + meta["title"]).encode()).hexdigest()[:24]
    target = folder / f"x4-{key}.epub"
    if target.is_file():
        return target
    raw = (folder / "content.txt").read_bytes()
    if hashlib.sha256(raw).hexdigest()[:16] != meta["sha256"]:
        raise ValueError("Book changed during conversion")
    with tempfile.NamedTemporaryFile(dir=folder, delete=False) as temp:
        pending = Path(temp.name)
    try:
        write_epub(str(pending), meta["title"], book_id, raw.decode("utf-8"))
        if not zipfile.is_zipfile(pending):
            raise ValueError("Conversion failed")
        pending.replace(target)
        for stale in folder.glob("x4-*.epub"):
            if stale != target:
                stale.unlink(missing_ok=True)
    finally:
        pending.unlink(missing_ok=True)
    return target
