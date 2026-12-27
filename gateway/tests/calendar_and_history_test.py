"""Unit tests for Read-Later extraction, ICS calendar parsing/encryption, and LAN host history/events."""

import asyncio
import datetime
import json
import sys
import tempfile
import unittest
from pathlib import Path

import httpx

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from backend.collectors.calendar_ics import CalendarService, parse_ics_events  # noqa: E402
from backend.collectors.host_monitor import HostMonitorService  # noqa: E402
from backend.config_store import ConfigStore  # noqa: E402
from backend.media.converters import import_book_from_url, list_books  # noqa: E402
from backend.media.daily_calendar import generate_morning_brief  # noqa: E402


SAMPLE_ICS = """BEGIN:VCALENDAR
VERSION:2.0
PRODID:-//Test//Test//EN
BEGIN:VEVENT
UID:ev-today
DTSTART:20261227T093000
DTEND:20261227T103000
SUMMARY:家庭周会\\, 确认预算
LOCATION:客厅
END:VEVENT
BEGIN:VEVENT
UID:ev-allday
DTSTART;VALUE=DATE:20261228
DTEND;VALUE=DATE:20261229
SUMMARY:元旦采购清单
END:VEVENT
BEGIN:VEVENT
UID:ev-daily-rrule
DTSTART:20261225T080000
DTEND:20261225T083000
RRULE:FREQ=DAILY;COUNT=5
EXDATE:20261228T080000
SUMMARY:晨跑打卡
END:VEVENT
BEGIN:VEVENT
UID:ev-cancelled
DTSTART:20261227T140000
STATUS:CANCELLED
SUMMARY:已取消的会议
END:VEVENT
END:VCALENDAR
"""


class CalendarReadLaterAndHistoryTest(unittest.TestCase):
    def test_ics_parsing_rrule_exdate_and_cancelled(self):
        tz = datetime.timezone(datetime.timedelta(hours=8))
        now = datetime.datetime(2026, 12, 27, 8, 0, tzinfo=tz)
        events = parse_ics_events(SAMPLE_ICS, calendar_name="家庭", now=now, days=5, tz=tz)
        titles_by_date = [(e["date"], e["title"], e["all_day"], e["start_time"]) for e in events]
        # Cancelled must not appear
        self.assertFalse(any("已取消" in e["title"] for e in events))
        # Today has both 08:00 daily rrule & 09:30 meeting
        self.assertIn(("2026-12-27", "晨跑打卡", False, "08:00"), titles_by_date)
        self.assertIn(("2026-12-27", "家庭周会, 确认预算", False, "09:30"), titles_by_date)
        # 12-28 has all-day event, but 晨跑打卡 was excluded by EXDATE
        self.assertIn(("2026-12-28", "元旦采购清单", True, ""), titles_by_date)
        self.assertNotIn(("2026-12-28", "晨跑打卡", False, "08:00"), titles_by_date)
        # 12-29 is the 5th day of COUNT=5 (25,26,27,28,29)
        self.assertIn(("2026-12-29", "晨跑打卡", False, "08:00"), titles_by_date)
        self.assertNotIn(("2026-12-30", "晨跑打卡", False, "08:00"), titles_by_date)

    def test_calendar_service_encrypts_url_and_refreshes(self):
        with tempfile.TemporaryDirectory() as td:
            store = ConfigStore(Path(td))
            svc = CalendarService(store)
            # SSRF check rejects private address
            with self.assertRaises(ValueError):
                svc.update_config({"enabled": True, "feeds": [{"name": "bad", "url": "http://127.0.0.1/a.ics"}]})

            # Save webcal:// URL (bypassing DNS in unit test)
            secret_url = "webcal://cal.example.test/private-secret-token-xyz/basic.ics"
            cfg = svc.update_config(
                {"enabled": True, "feeds": [{"name": "我的日历", "url": secret_url}]},
                validate_urls=False,
            )
            self.assertTrue(cfg["enabled"])
            self.assertEqual(len(cfg["feeds"]), 1)
            # Secret token must never leak in public config or plaintext SQLite setting
            self.assertNotIn("private-secret-token-xyz", json.dumps(cfg))
            raw_db = json.dumps(store.get_setting("calendar_ics"))
            self.assertNotIn("private-secret-token-xyz", raw_db)

            def handler(req: httpx.Request) -> httpx.Response:
                self.assertEqual(str(req.url), "https://cal.example.test/private-secret-token-xyz/basic.ics")
                return httpx.Response(200, text=SAMPLE_ICS)

            tz = datetime.timezone(datetime.timedelta(hours=8))
            now = datetime.datetime(2026, 12, 27, 8, 0, tzinfo=tz)
            res = asyncio.run(svc.refresh(force=True, transport=httpx.MockTransport(handler), validate_urls=False, now=now))
            self.assertTrue(res["ok"])
            self.assertGreaterEqual(len(res["events"]), 3)

            # Morning brief renders cleanly with calendar event
            brief = generate_morning_brief(store, {"city": "上海", "temp_c": 10, "weather_text": "晴"}, [], res["events"])
            self.assertTrue(brief["ok"])
            self.assertTrue((Path(td) / "photos" / "morning_brief.epimg").is_file())

    def test_read_later_extracts_article_and_tags_metadata(self):
        html = """<!doctype html><html><head>
        <meta property="og:title" content="深入理解墨水屏低功耗设计">
        <title>Site Suffix - 深入理解墨水屏低功耗设计</title>
        </head><body>
        <nav>导航菜单 忽略我</nav>
        <article><h1>深入理解墨水屏低功耗设计</h1>
        <p>第一段正文：深度休眠与夜间静默可显著降低 Wi-Fi 功耗。</p>
        <p>第二段正文：当电量低于百分之二十五时自动倍增上报周期。</p></article>
        <footer>版权声明</footer>
        </body></html>"""

        with tempfile.TemporaryDirectory() as td:
            store = ConfigStore(Path(td))
            transport = httpx.MockTransport(lambda req: httpx.Response(200, text=html))
            meta = asyncio.run(
                import_book_from_url(
                    store,
                    "https://blog.example.test/epaper-power",
                    custom_title="",
                    transport=transport,
                    validate_url=False,
                )
            )
            self.assertEqual(meta["title"], "深入理解墨水屏低功耗设计")
            self.assertEqual(meta["source"], "read_later")
            self.assertEqual(meta["source_url"], "https://blog.example.test/epaper-power")
            content = (Path(td) / "books" / meta["id"] / "content.txt").read_text(encoding="utf-8")
            self.assertIn("深度休眠与夜间静默", content)
            self.assertEqual(len(list_books(store)), 1)

    def test_host_history_and_event_transitions(self):
        with tempfile.TemporaryDirectory() as td:
            store = ConfigStore(Path(td))
            mon = HostMonitorService(store)
            # First observation establishes baseline (records 1 history sample, 0 transition events)
            mon._record_history_and_events([
                {"id": 1, "name": "DietPi", "online": True, "cpu_pct": 12.5, "mem_pct": 25.0, "disk_pct": 55.0, "temp_c": 44.2, "ping_ms": 0.3, "alerts": []}
            ])
            self.assertEqual(len(store.get_host_history(1, hours=24)), 1)
            self.assertEqual(len(store.list_host_events()), 0)

            # Second observation: offline transition
            mon._record_history_and_events([
                {"id": 1, "name": "DietPi", "online": False, "error": "timeout", "alerts": ["offline"]}
            ])
            # Third observation: recovery + high temp alert
            mon._record_history_and_events([
                {"id": 1, "name": "DietPi", "online": True, "cpu_pct": 88.0, "temp_c": 80.5, "alerts": ["temp"]}
            ])
            events = store.list_host_events()
            kinds = [e["kind"] for e in events]
            self.assertIn("offline", kinds)
            self.assertIn("online", kinds)

            # Force second history sample with min_interval_sec=0
            added = store.record_host_samples(
                [{"id": 1, "online": True, "cpu_pct": 33.0, "temp_c": 46.0}],
                min_interval_sec=0,
            )
            self.assertEqual(added, 1)
            self.assertEqual(len(store.get_host_history(1, hours=24)), 2)


if __name__ == "__main__":
    unittest.main()
