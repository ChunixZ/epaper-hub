"""Tests for automated online SQLite + OTA metadata backup and retention."""

import os
import sqlite3
import stat
import tarfile
import tempfile
import unittest
from pathlib import Path

from backend.backup_svc import create_backup, list_backups
from backend.config_store import ConfigStore


class BackupServiceTest(unittest.TestCase):
    def test_online_backup_contents_permissions_and_rotation(self):
        with tempfile.TemporaryDirectory() as tmp:
            data = Path(tmp)
            store = ConfigStore(data_dir=tmp)
            store.set_setting("weather", {"city": "上海", "lat": 31.23, "lon": 121.47})
            store.set_secret("device_token", "tok-backup-test")

            # Seed OTA metadata + large binary blob that must be excluded
            (data / "ota" / "versions").mkdir(parents=True)
            (data / "ota" / "xteink-x4" / "history").mkdir(parents=True)
            (data / "ota" / "meta.json").write_text('{"version":"v0.9.27"}', encoding="utf-8")
            (data / "ota" / "firmware.bin").write_bytes(b"\x00" * 1024 * 64)
            (data / "ota" / "versions" / "v0.9.27.json").write_text('{"Model":"waveshare"}', encoding="utf-8")
            (data / "ota" / "xteink-x4" / "latest.json").write_text('{"release":18}', encoding="utf-8")
            (data / "ota" / "xteink-x4" / "history" / "18.json").write_text('{"release":18}', encoding="utf-8")
            (data / "ota" / "xteink-x4" / "deadbeef.bin").write_bytes(b"\xff" * 1024 * 64)
            (data / "mijia_auth.json").write_text('{"userId":"test"}', encoding="utf-8")

            # Keep a live WAL connection open while backing up
            live = sqlite3.connect(str(store.db_path))
            live.execute("INSERT INTO telemetry(ts,temp_c,hum_pct,bat_v,bat_pct,mode) VALUES(1000,23.5,45,4.1,90,'clock')")
            live.commit()
            try:
                res = create_backup(store, keep=3)
            finally:
                live.close()

            self.assertTrue(res["ok"])
            self.assertIn("gateway.db", res["entries"])
            self.assertIn("ota/meta.json", res["entries"])
            self.assertIn("ota/versions/v0.9.27.json", res["entries"])
            self.assertIn("ota/xteink-x4/latest.json", res["entries"])
            self.assertIn("ota/xteink-x4/history/18.json", res["entries"])
            self.assertIn("mijia_auth.json", res["entries"])
            self.assertFalse(any(e.endswith(".bin") for e in res["entries"]))

            archive = data / "backups" / res["filename"]
            self.assertTrue(archive.is_file())
            self.assertEqual(stat.S_IMODE(archive.stat().st_mode), 0o600)
            self.assertEqual(stat.S_IMODE((data / "backups").stat().st_mode), 0o700)

            # Extract and verify SQLite snapshot integrity & content
            extract_dir = data / "extracted"
            extract_dir.mkdir()
            with tarfile.open(archive, "r:gz") as tf:
                tf.extractall(extract_dir, filter="data")
            conn = sqlite3.connect(str(extract_dir / "gateway.db"))
            try:
                self.assertEqual(conn.execute("PRAGMA integrity_check").fetchone()[0], "ok")
                cnt = conn.execute("SELECT COUNT(*) FROM telemetry").fetchone()[0]
                self.assertEqual(cnt, 1)
            finally:
                conn.close()

            # Verify rolling retention (keep=3)
            for _ in range(4):
                create_backup(store, keep=3)
            items = list_backups(store)
            self.assertEqual(len(items), 3)
            self.assertEqual(os.listdir(data / "backups").__len__(), 3)


if __name__ == "__main__":
    unittest.main()
