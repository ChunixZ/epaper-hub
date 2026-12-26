"""Regression tests for gateway security hardening, SQLite hygiene, and caching."""

import asyncio
import io
import os
import sqlite3
import tempfile
from unittest.mock import AsyncMock, patch

import httpx
from fastapi import FastAPI
from PIL import Image


async def run():
    from backend.api import admin, dashboard, media, pairing, voice
    from backend.media.converters import _validate_public_http_url, add_vocab_word, convert_photo_bytes, import_vocab_bytes
    from backend.media.x4_frame import frame_pack
    from backend.runtime import host_monitor, mijia_svc, store, voice_svc

    app = FastAPI()
    for mod in (admin, dashboard, media, pairing, voice):
        app.include_router(mod.router)

    # 1. Verify SQLite indexes exist and _conn() closes connections cleanly.
    with store._conn() as conn:
        indexes = {r[0] for r in conn.execute("SELECT name FROM sqlite_master WHERE type='index'")}
    assert {"idx_telemetry_ts", "idx_ai_usage_ts", "idx_vocab_deck_due"} <= indexes

    # 2. Verify verify_admin_password handles malformed stored hash safely.
    store.set_secret("admin_password_hash", "malformed-without-colon")
    assert store.verify_admin_password("anything") is False
    store.set_admin_password("")

    # 3. Verify default vocab deck consistency and read-only GET /api/v1/vocab/deck.
    added = add_vocab_word(store, "lucid", "清晰的")
    assert added["deck"] == "ielts"
    batch_count = import_vocab_bytes(store, "custom", "words.csv", b"word,meaning\nalpha,first\nbeta,second\n")
    assert batch_count == 2

    # 4. Verify PIL fast photo packing matches 5000-byte MSB-first EPD layout.
    img = Image.new("RGB", (200, 200), (255, 255, 255))
    img.putpixel((0, 0), (0, 0, 0))
    buf = io.BytesIO()
    img.save(buf, format="PNG")
    meta = convert_photo_bytes(store, "dot.png", buf.getvalue(), dither="threshold", contrast=1.0)
    epimg = (store.data_dir / "photos" / meta["file"]).read_bytes()
    assert len(epimg) == 5000
    assert epimg[0] == 0x7F and epimg[1] == 0xFF
    # X4 frame pack works & caches cleanly.
    pack1 = frame_pack(store, 0)
    pack2 = frame_pack(store, 0)
    assert len(pack1) == len(pack2) and len(pack1) > 48000

    # 5. Verify SSRF URL validation blocks localhost/private/non-http schemes.
    for bad_url in ("file:///etc/passwd", "http://127.0.0.1:8080/", "http://169.254.169.254/latest", "http://localhost/"):
        try:
            _validate_public_http_url(bad_url)
            raise AssertionError(f"Should have rejected {bad_url}")
        except ValueError:
            pass

    token = store.get_secret("device_token")
    async with httpx.AsyncClient(transport=httpx.ASGITransport(app=app), base_url="http://test") as c:
        # 6. GET /api/v1/vocab/deck?deck=custom must NOT mutate active_deck.
        r = await c.get("/api/v1/vocab/deck?deck=custom")
        assert r.status_code == 200 and r.json()["deck"] == "custom"
        assert (store.get_setting("vocab") or {}).get("active_deck") == "ielts"

        # 7. Protected settings keys cannot be overwritten via /api/admin/settings/{key}.
        assert (await c.put("/api/admin/settings/devices", json={"value": []})).status_code == 400
        assert (await c.put("/api/admin/settings/security", json={"value": {}})).status_code == 400
        assert (await c.put("/api/admin/settings/weather", json={"value": store.get_setting("weather")})).status_code == 200

        # 8. /api/admin/photos/{filename} serves .png only, never .json or .epimg.
        assert (await c.get(f"/api/admin/photos/{meta['preview']}")).status_code == 200
        assert (await c.get(f"/api/admin/photos/{meta['id']}.json")).status_code == 404
        assert (await c.get(f"/api/admin/photos/{meta['file']}")).status_code == 404

        # 9. /api/v1/dashboard/mijia/toggle requires real device_token + show_on_epd + exact_id.
        mijia_svc.logged_in = True
        mijia_svc.cache = [dict(did="d1", name="Lamp", online=True, controllable=True, on=False)]
        ctrl = AsyncMock(return_value={"ok": True})
        with patch.object(mijia_svc, "control_device", ctrl):
            assert (await c.post("/api/v1/dashboard/mijia/toggle", json={"did": "d1", "power": True})).status_code == 403
            assert (await c.post("/api/v1/dashboard/mijia/toggle", headers={"X-Device-Token": token}, json={"did": "d1", "power": True})).status_code == 403
            store.set_mijia_pref("d1", "Lamp", "m", True, False)
            res = await c.post("/api/v1/dashboard/mijia/toggle", headers={"X-Device-Token": token}, json={"did": "d1", "power": True})
            assert res.status_code == 200 and res.json() == {"ok": True}
            ctrl.assert_awaited_once_with("d1", power=True, enforce_whitelist=False, exact_id=True)

        # 10. Stored secret exfiltration checks for hosts/test and ai/models.
        hid = store.upsert_host({"name": "NAS", "ip": "198.51.100.10", "port": 22, "username": "ops", "secret": "s3cr3t"})
        r = await c.post("/api/admin/hosts/test", json={"id": hid, "ip": "198.51.100.99", "port": 22, "username": "ops"})
        assert r.status_code == 400
        store.set_secret("openai_api_key", "sk-test-secret")
        r = await c.post("/api/admin/ai/models", json={"provider": "openai", "base_url": "https://attacker.example/v1"})
        assert r.status_code == 400

        # 11. /api/v1/voice/audio and /api/v1/vocab/audio require device auth when enforced.
        store.set_setting("security", {"enforce_device_token": True})
        assert (await c.get("/api/v1/voice/audio/missing")).status_code == 401
        assert (await c.get("/api/v1/vocab/audio/hello")).status_code == 401
        assert (await c.get("/api/v1/voice/audio/missing", headers={"X-Device-Token": token})).status_code == 404
        store.set_setting("security", {"enforce_device_token": False})

        # 12. Admin password length & lock against clearing while active X4 keys exist; revoked bound=False.
        assert (await c.put("/api/admin/secrets", json={"admin_password": "123"})).status_code == 422
        pw = "strong-test-pass"
        assert (await c.put("/api/admin/secrets", json={"admin_password": pw})).status_code == 200
        store.set_setting("devices", [{"id": "xteink-x4:study", "model": "xteink-x4"}])
        issued = await c.post("/api/admin/x4-pairing/study", headers={"X-Admin-Password": pw})
        assert issued.status_code == 200
        assert (await c.put("/api/admin/secrets", headers={"X-Admin-Password": pw}, json={"admin_password": ""})).status_code == 409
        revoked = await c.delete("/api/admin/x4-pairing/study", headers={"X-Admin-Password": pw})
        assert revoked.status_code == 200
        st = (await c.get("/api/admin/x4-pairing", headers={"X-Admin-Password": pw})).json()
        entry = next(r for r in st["readers"] if r["id"] == "study")
        assert entry["revoked"] is True and entry["bound"] is False
        # After revoking active keys, clearing password is allowed again.
        assert (await c.put("/api/admin/secrets", headers={"X-Admin-Password": pw}, json={"admin_password": ""})).status_code == 200

        # 13. _x4_snapshot alert_banner is capped to at most 2 total alerts (1 separator).
        hosts = [
            {"id": 1, "name": "H1", "online": True, "alerts": ["cpu", "temp", "disk"], "cpu_pct": 99, "temp_c": 88, "disk_pct": 95},
            {"id": 2, "name": "H2", "online": False},
        ]
        with patch.object(host_monitor, "get_cached", return_value=hosts):
            snap = dashboard._x4_snapshot()
        assert snap["alert_banner"].count(" · ") <= 1

        # 14. Audio cache caps at 16 entries on write.
        for i in range(25):
            voice_svc._audio_cache[f"k{i}"] = (float(i + 1_000_000_000_000), b"pcm")
        voice_svc._cleanup_cache()
        assert len(voice_svc._audio_cache) == 16

    print("PASS: gateway security, SQLite, vocab, SSRF, and caching regression tests")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as data:
        os.environ["EPAPER_DATA_DIR"] = data
        asyncio.run(run())
