"""The manifest must identify actual device bytes, even for older photos."""
import asyncio
import hashlib
import io
import os
import tempfile
from unittest.mock import patch

from PIL import Image


def main():
    with tempfile.TemporaryDirectory() as data:
        os.environ["EPAPER_DATA_DIR"] = data
        from backend.api import media

        store = media.store
        previous = None
        for text, color in [(b"old", "white"), (b"new", "black")]:
            media.convert_book_bytes(store, "same.txt", text)
            photo = io.BytesIO()
            Image.new("RGB", (200, 200), color).save(photo, "PNG")
            meta = media.convert_photo_bytes(store, "same.png", photo.getvalue())
            store.set_setting("display", {"standby_photos": [meta["file"]]})
            with patch.object(media, "ensure_daily_calendar", return_value={}):
                manifest = asyncio.run(media.device_sync_manifest())
            book, picture = manifest["books"][0], manifest["photos"][0]
            assert manifest["standby_photos"] == [picture["file"]]
            for item, path in [
                (picture, store.data_dir / "photos" / picture["file"]),
                (book, store.data_dir / "books" / book["id"] / "content.txt"),
            ]:
                assert item["sha256"] == hashlib.sha256(path.read_bytes()).hexdigest()[:16]
            if previous:
                for old, new in zip(previous, (book, picture)):
                    assert old["id"] == new["id"] and old["size_bytes"] == new["size_bytes"]
                    assert old["sha256"] != new["sha256"]
            previous = book, picture
        print("PASS: same-name book and photo revisions in device manifest")


if __name__ == "__main__":
    main()
