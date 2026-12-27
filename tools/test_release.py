#!/usr/bin/env python3
"""Unit tests for tools/release.py validation, publish readback, and dry-run CLI."""

import hashlib
import http.server
import json
import pathlib
import sqlite3
import subprocess
import sys
import tarfile
import tempfile
import threading
import unittest

TOOLS_DIR = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_DIR))
import release  # noqa: E402


def make_fake_waveshare(version="v0.9.99", chip=9):
    img = bytearray(65536)
    img[0] = 0xE9
    img[12] = chip
    img[23] = 1
    img[32:36] = bytes.fromhex("3254cdab")
    img[48 : 48 + len(version)] = version.encode("ascii")
    img[80:93] = b"epaper_hub_v1"
    img[-32:] = hashlib.sha256(img[:-32]).digest()
    return bytes(img)


class _MockGatewayHandler(http.server.BaseHTTPRequestHandler):
    state = {}

    def log_message(self, fmt, *args):
        return

    def _send(self, code, body, ctype="application/json"):
        raw = body if isinstance(body, bytes) else json.dumps(body).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        _ = self.rfile.read(length)
        if self.headers.get("X-Admin-Password") != "pw123":
            self._send(401, {"detail": "unauthorized"})
            return
        if self.path == "/api/admin/ota/upload":
            self._send(200, {"ok": True, "version": self.state["wave_ver"]})
        elif self.path == "/api/admin/ota/xteink-x4":
            self._send(200, self.state["x4_manifest"])
        else:
            self._send(404, {"detail": "not found"})

    def do_GET(self):
        if self.path == "/api/v1/health":
            self._send(200, {"ok": True, "ota_ver": self.state["wave_ver"]})
        elif self.path == "/api/v1/ota/latest":
            self._send(200, {
                "available": True,
                "version": self.state["wave_ver"],
                "sha256": self.state["wave_sha"],
                "size": len(self.state["wave_bin"]),
            })
        elif self.path == "/api/v1/ota/firmware.bin":
            self._send(200, self.state["wave_bin_served"], "application/octet-stream")
        elif self.path in ("/api/v1/ota/xteink-x4/beta", "/api/v1/ota/xteink-x4/latest"):
            self._send(200, self.state["x4_manifest"])
        elif self.path == f"/api/v1/ota/xteink-x4/{self.state['x4_sha']}.bin":
            self._send(200, self.state["x4_bin_served"], "application/octet-stream")
        else:
            self._send(404, {"detail": "not found"})


class ReleaseToolTest(unittest.TestCase):
    def test_validate_waveshare_image(self):
        good = make_fake_waveshare("v0.9.99")
        sha = release.validate_waveshare_image(good, "v0.9.99")
        self.assertEqual(sha, hashlib.sha256(good).hexdigest())

        with self.assertRaises(ValueError):
            release.validate_waveshare_image(good, "v0.9.98")
        with self.assertRaises(ValueError):
            release.validate_waveshare_image(make_fake_waveshare("v0.9.99", chip=5), "v0.9.99")
        bad_sha = bytearray(good)
        bad_sha[500] ^= 0xFF
        with self.assertRaises(ValueError):
            release.validate_waveshare_image(bytes(bad_sha), "v0.9.99")

    def test_publish_and_readback_verification(self):
        wave_bin = make_fake_waveshare("v0.9.99")
        wave_sha = hashlib.sha256(wave_bin).hexdigest()
        x4_bin = b"\xe9" + b"X" * 70000
        x4_sha = hashlib.sha256(x4_bin).hexdigest()
        x4_manifest = {
            "channel": "epaper-hub/xteink-x4/v1",
            "version": "v0.9.100",
            "release": 25,
            "size": len(x4_bin),
            "sha256": x4_sha,
            "signature": "00" * 32,
        }
        _MockGatewayHandler.state = {
            "wave_ver": "v0.9.99",
            "wave_sha": wave_sha,
            "wave_bin": wave_bin,
            "wave_bin_served": wave_bin,
            "x4_sha": x4_sha,
            "x4_manifest": x4_manifest,
            "x4_bin_served": x4_bin,
        }
        srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), _MockGatewayHandler)
        port = srv.server_address[1]
        t = threading.Thread(target=srv.serve_forever, daemon=True)
        t.start()
        try:
            with tempfile.TemporaryDirectory() as tmp:
                tmp_path = pathlib.Path(tmp)
                w_file = tmp_path / "epaper_hub_v1.bin"
                w_file.write_bytes(wave_bin)

                pkg_dir = tmp_path / "ota-x4"
                pkg_dir.mkdir()
                (pkg_dir / "latest.json").write_text(json.dumps(x4_manifest), encoding="utf-8")
                (pkg_dir / f"{x4_sha}.bin").write_bytes(x4_bin)

                client = release.GatewayClient(f"http://127.0.0.1:{port}", admin_password="pw123")
                w_res = release.publish_waveshare(client, w_file, "v0.9.99", notes="test")
                self.assertEqual(w_res["sha256"], wave_sha)

                x_res = release.publish_x4(client, pkg_dir, "v0.9.100", 25, channels=("beta", "latest"))
                self.assertEqual(x_res["sha256"], x4_sha)

                # Tampered readback must fail hard
                _MockGatewayHandler.state["wave_bin_served"] = wave_bin[:-1] + b"\x00"
                with self.assertRaises(RuntimeError):
                    release.publish_waveshare(client, w_file, "v0.9.99")

                _MockGatewayHandler.state["x4_bin_served"] = x4_bin[:-1] + b"\x00"
                with self.assertRaises(RuntimeError):
                    release.publish_x4(client, pkg_dir, "v0.9.100", 25)
        finally:
            srv.shutdown()
            srv.server_close()

    def test_verify_backup_archive_and_restore_dry_run(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            db_path = root / "gateway.db"
            conn = sqlite3.connect(db_path)
            conn.execute("CREATE TABLE kv_settings (k TEXT PRIMARY KEY, v TEXT)")
            conn.execute("CREATE TABLE lan_hosts (id INTEGER PRIMARY KEY)")
            conn.execute("CREATE TABLE telemetry (id INTEGER PRIMARY KEY)")
            conn.execute("INSERT INTO kv_settings VALUES ('a', '1')")
            conn.commit()
            conn.close()
            key_path = root / ".secret.key"
            key_path.write_text("dummy-fernet-key", encoding="utf-8")

            good_tar = root / "epaper-backup-test.tar.gz"
            with tarfile.open(good_tar, "w:gz") as tf:
                tf.add(db_path, arcname="gateway.db")
                tf.add(key_path, arcname=".secret.key")

            info = release.verify_backup_archive(good_tar)
            self.assertTrue(info["ok"])
            self.assertTrue(info["has_secret_key"])
            self.assertEqual(info["quick_check"], "ok")
            self.assertEqual(info["tables"]["kv_settings"], 1)

            # Unsafe traversal member must be rejected
            bad_tar = root / "bad.tar.gz"
            with tarfile.open(bad_tar, "w:gz") as tf:
                tf.add(db_path, arcname="../evil.db")
            with self.assertRaises(ValueError):
                release.verify_backup_archive(bad_tar)

            proc = subprocess.run(
                [sys.executable, str(TOOLS_DIR / "release.py"), "restore", str(good_tar)],
                capture_output=True,
                text=True,
                check=True,
            )
            self.assertIn("quick_check=ok", proc.stdout)

    def test_dry_run_cli_commands(self):
        for args in (
            ["waveshare", "--build-host", "pi", "--publish", "--dry-run"],
            ["x4", "--publish", "--dry-run"],
            ["gateway", "--host", "pi", "--dry-run"],
        ):
            proc = subprocess.run(
                [sys.executable, str(TOOLS_DIR / "release.py"), *args],
                capture_output=True,
                text=True,
                check=True,
            )
            self.assertIn("+", proc.stdout)


if __name__ == "__main__":
    unittest.main()
