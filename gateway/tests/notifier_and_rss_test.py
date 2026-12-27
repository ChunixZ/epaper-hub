"""Tests for proactive alert notifier (Bark/Telegram/Webhook) and RSS daily auto-digest."""

import asyncio
import json
import tempfile
import time
import unittest
import zipfile
from pathlib import Path

import httpx

from backend.collectors.notifier import NotifierService, validate_webhook_url
from backend.config_store import ConfigStore
from backend.media import x4_library
from backend.media.converters import convert_book_bytes, list_books
from backend.media.rss_digest import generate_rss_digest, parse_feed_xml, save_rss_config


class NotifierTest(unittest.TestCase):
    def test_url_validation_allows_public_and_lan_blocks_loopback_and_metadata(self):
        self.assertEqual(validate_webhook_url("https://api.day.app/abc"), "https://api.day.app/abc")
        self.assertEqual(validate_webhook_url("http://192.168.2.10:8088/hook"), "http://192.168.2.10:8088/hook")
        for bad in (
            "ftp://example.com/x",
            "http://localhost:8080/x",
            "http://127.0.0.1/x",
            "http://169.254.169.254/latest/meta-data/",
            "http://[::1]/x",
            "http://0.0.0.0/x",
        ):
            with self.assertRaises(ValueError, msg=bad):
                validate_webhook_url(bad)

    def test_host_dedup_recovery_low_battery_and_secret_masking(self):
        sent = []

        def handler(req: httpx.Request) -> httpx.Response:
            sent.append((str(req.url), json.loads(req.content.decode("utf-8"))))
            return httpx.Response(200, json={"ok": True})

        transport = httpx.MockTransport(handler)
        with tempfile.TemporaryDirectory() as tmp:
            store = ConfigStore(data_dir=tmp)
            svc = NotifierService(store, transport=transport)
            cfg = svc.update_config({
                "enabled": True,
                "notify_recovery": True,
                "cooldown_min": 30,
                "low_battery_pct": 20,
                "bark_url": "https://api.day.app/secret-bark-key",
                "telegram_bot_token": "12345:secret-tg",
                "telegram_chat_id": "998877",
                "webhook_url": "https://hooks.example.com/epaper",
            })
            # Secrets must never leak in config output
            raw_cfg = json.dumps(cfg)
            self.assertNotIn("secret-bark-key", raw_cfg)
            self.assertNotIn("secret-tg", raw_cfg)
            self.assertTrue(cfg["has_bark_url"] and cfg["has_telegram_token"] and cfg["has_webhook_url"])

            async def run():
                # First alert sends once to all 3 channels
                await svc.evaluate_hosts([{"id": 1, "name": "NAS", "alerts": ["offline"]}])
                self.assertEqual(len(sent), 3)
                self.assertTrue(any("api.day.app/secret-bark-key" in u for u, _ in sent))
                self.assertTrue(any("api.telegram.org/bot12345:secret-tg/sendMessage" in u for u, _ in sent))
                self.assertTrue(any("hooks.example.com/epaper" in u for u, _ in sent))

                # Repeated same alert does NOT spam
                await svc.evaluate_hosts([{"id": 1, "name": "NAS", "alerts": ["offline"]}])
                self.assertEqual(len(sent), 3)

                # Recovery fires once
                await svc.evaluate_hosts([{"id": 1, "name": "NAS", "alerts": []}])
                self.assertEqual(len(sent), 6)
                self.assertIn("已恢复", sent[-1][1]["body"])

                # Rapid re-alert inside cooldown window is suppressed
                await svc.evaluate_hosts([{"id": 1, "name": "NAS", "alerts": ["offline"]}])
                self.assertEqual(len(sent), 6)

                # Low battery device check: USB powered device ignored, battery <= 20% triggers alert
                now = int(time.time())
                store.set_setting("devices", [
                    {"id": "esp32-s3-epaper-154", "name": "微雪 1.54", "kind": "epaper", "bat_pct": 15, "usb_powered": True, "last_seen": now},
                    {"id": "xteink-x4", "name": "X4", "kind": "epaper", "bat_pct": 12, "usb_powered": False, "last_seen": now},
                ])
                await svc.evaluate_devices()
                self.assertEqual(len(sent), 9)
                self.assertIn("X4", sent[-1][1]["body"])
                self.assertNotIn("微雪", sent[-1][1]["body"])

            asyncio.run(run())


class RssDigestTest(unittest.TestCase):
    RSS_SAMPLE = b"""<?xml version="1.0" encoding="UTF-8"?>
    <rss version="2.0"><channel>
      <title>Tech Daily</title>
      <item>
        <title>First Post</title>
        <link>https://example.com/1</link>
        <pubDate>Sat, 27 Dec 2026 07:00:00 GMT</pubDate>
        <description><![CDATA[<p>Hello <b>ePaper</b> reader!</p>]]></description>
      </item>
      <item>
        <title>Second Post</title>
        <link>https://example.com/2</link>
        <description>Plain summary text.</description>
      </item>
    </channel></rss>"""

    ATOM_SAMPLE = b"""<?xml version="1.0" encoding="utf-8"?>
    <feed xmlns="http://www.w3.org/2005/Atom">
      <title>Atom Blog</title>
      <entry>
        <title>Atom Entry</title>
        <link href="https://atom.example.com/a1" rel="alternate"/>
        <updated>2026-12-27T01:00:00Z</updated>
        <summary type="html">&lt;div&gt;Clean &lt;script&gt;alert(1)&lt;/script&gt;content&lt;/div&gt;</summary>
      </entry>
    </feed>"""

    def test_parse_rss_and_atom(self):
        title, items = parse_feed_xml(self.RSS_SAMPLE, max_items=5)
        self.assertEqual(title, "Tech Daily")
        self.assertEqual(len(items), 2)
        self.assertEqual(items[0]["summary"], "Hello ePaper reader!")

        atitle, aitems = parse_feed_xml(self.ATOM_SAMPLE, max_items=5)
        self.assertEqual(atitle, "Atom Blog")
        self.assertEqual(len(aitems), 1)
        self.assertEqual(aitems[0]["link"], "https://atom.example.com/a1")
        self.assertNotIn("alert(1)", aitems[0]["summary"])
        self.assertIn("Clean", aitems[0]["summary"])

    def test_generate_digest_epub_and_pruning(self):
        def handler(req: httpx.Request) -> httpx.Response:
            if "rss.xml" in str(req.url):
                return httpx.Response(200, content=self.RSS_SAMPLE)
            return httpx.Response(200, content=self.ATOM_SAMPLE)

        transport = httpx.MockTransport(handler)
        with tempfile.TemporaryDirectory() as tmp:
            store = ConfigStore(data_dir=tmp)
            # SSRF check on save_rss_config with validate_urls=True
            with self.assertRaises(ValueError):
                save_rss_config(store, {"feeds": [{"name": "bad", "url": "http://127.0.0.1/feed.xml"}]})

            # Seed one user book + 3 older RSS digests to verify pruning preserves user book
            user_book = convert_book_bytes(store, "MyNovel.txt", "第一章 正文内容".encode("utf-8"))
            for old_date in ("20261220", "20261221", "20261222"):
                d = Path(tmp) / "books" / f"rss-digest-{old_date}"
                d.mkdir(parents=True)
                (d / "content.txt").write_text("old", encoding="utf-8")
                (d / "meta.json").write_text(
                    json.dumps({"id": f"rss-digest-{old_date}", "title": f"每日精选 {old_date}", "source": "rss_digest", "size_bytes": 3, "sha256": "0" * 16, "updated_ts": 1}),
                    encoding="utf-8",
                )

            save_rss_config(
                store,
                {
                    "enabled": True,
                    "keep_days": 2,
                    "feeds": [
                        {"name": "Tech Daily", "url": "https://example.com/rss.xml", "max_items": 5, "enabled": True},
                        {"name": "Atom Blog", "url": "https://atom.example.com/atom.xml", "max_items": 5, "enabled": True},
                    ],
                },
                validate_urls=False,
            )

            res = asyncio.run(generate_rss_digest(store, force=True, transport=transport, validate_urls=False))
            self.assertTrue(res["ok"])
            self.assertEqual(res["feeds_ok"], 2)
            self.assertEqual(res["articles"], 3)
            self.assertEqual(res["pruned"], 2)

            books = list_books(store)
            ids = [b["id"] for b in books]
            self.assertIn(user_book["id"], ids)
            self.assertIn(res["book_id"], ids)
            self.assertEqual(sum(1 for i in ids if i.startswith("rss-digest-")), 2)

            # Verify X4 OPDS EPUB conversion works out of the box on the generated RSS digest
            epub_path = x4_library.download_path(store, res["book_id"])
            self.assertTrue(epub_path.is_file())
            with zipfile.ZipFile(epub_path) as zf:
                self.assertEqual(zf.namelist()[0], "mimetype")
                self.assertIsNone(zf.testzip())


if __name__ == "__main__":
    unittest.main()
