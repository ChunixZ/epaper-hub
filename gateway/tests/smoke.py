"""Exercise Go + worker with a disposable SQLite file. Run from gateway/."""

import base64
import hashlib
import io
import json
import os
import pathlib
import subprocess
import tempfile
import time
import unittest

import httpx
from PIL import Image


class Gateway(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        binary = pathlib.Path(tmp.name) / "hub"
        subprocess.run(["go", "build", "-o", binary, "./cmd/hub"], check=True)
        listen = "127.0.0.1:18732"
        proc = subprocess.Popen(
            [binary], env=dict(os.environ, HUB_LISTEN=listen, EPAPER_DATA_DIR=tmp.name)
        )
        cls.addClassCleanup(proc.wait, timeout=15)
        cls.addClassCleanup(proc.terminate)
        cls.http = httpx.Client(
            base_url="http://" + listen, trust_env=False, timeout=10
        )
        cls.addClassCleanup(cls.http.close)
        for _ in range(90):
            if proc.poll() is not None:
                raise RuntimeError("startup failed")
            try:
                if cls.http.get("/api/v1/health").is_success:
                    return
            except httpx.TransportError:
                pass
            time.sleep(1)
        raise TimeoutError("not ready")

    def test_registry(self):
        c = self.http
        path = "/api/admin/devices"

        def device(key):
            return next(d for d in c.get(path).json()["devices"] if d["id"] == key)

        self.assertEqual(device("xteink-x4")["last_seen"], 0)
        h = {
            "X-Device-Model": "xteink-x4",
            "X-Firmware-Release": "3",
            "X-Battery-Percent": "80",
        }
        snapshot = "/api/v1/kiosk/snapshot"
        self.assertEqual(
            c.get(snapshot, headers={**h, "X-Device-Token": "wrong"}).status_code, 401
        )
        self.assertEqual(device("xteink-x4")["last_seen"], 0)
        self.assertIn("hosts", c.get(snapshot, headers=h).json())
        self.assertEqual(device("xteink-x4")["bat_pct"], 80)
        extra = {
            **h,
            "X-Device-Id": "desk",
            "X-Firmware-Release": "4",
            "X-Firmware-Version": "v0.9.5",
        }
        compact = c.get(snapshot + "?view=x4", headers=extra).json()
        self.assertEqual(
            set(compact), {"ts", "weather", "hosts", "host_total", "alert_banner", "dashboard", "daily"}
        )
        self.assertEqual(device("xteink-x4:desk")["fw_ver"], "v0.9.5")
        c.get(snapshot, headers={**extra, "X-Battery-Percent": "0"})
        self.assertEqual(device("xteink-x4:desk")["bat_pct"], 0)
        c.get(snapshot, headers={**extra, "X-Device-Id": "bad/id"})
        self.assertEqual(device("xteink-x4")["bat_pct"], 80)
        c.post(
            "/api/v1/telemetry",
            json={"fw_ver": "v0.9.2", "bat_pct": 72, "mode": "clock"},
        ).raise_for_status()
        self.assertEqual(c.get(snapshot).json()["telemetry"]["bat_pct"], 72)
        self.assertEqual(device("xteink-x4")["fw_ver"], "r3")
        self.assertEqual(device("esp32-s3-epaper-154")["fw_ver"], "v0.9.2")
        for usb in (True, False):
            c.post("/api/v1/telemetry", json={"bat_pct": 71, "mode": "book", "usb_powered": usb}).raise_for_status()
            self.assertIs(device("esp32-s3-epaper-154")["usb_powered"], usb)
        history = c.get("/api/admin/telemetry/history").json()["points"]
        self.assertEqual([p["usb_powered"] for p in history[-3:]], [None, True, False])
        self.assertNotEqual(history[-1]["discharge_id"], history[-3]["discharge_id"])
        self.assertEqual(history[-1]["mode"], "book")
        readers = "/api/v1/devices/xteink-x4"
        self.assertEqual(
            c.get(readers, headers={"X-Device-Token": "bad"}).status_code, 401
        )
        result = c.get(readers).json()
        self.assertEqual(set(result), {"devices"})
        self.assertEqual(
            [d["id"] for d in result["devices"]], ["xteink-x4", "xteink-x4:desk"]
        )
        self.assertEqual(
            set(result["devices"][0]),
            {"id", "name", "last_seen", "fw_ver", "fw_release", "bat_pct"},
        )
        entry = c.post(path, json={"name": "Reader"}).json()["device"]
        c.delete(path + "/" + entry["id"]).raise_for_status()
        self.assertNotIn(entry, c.get(path).json()["devices"])

    def test_x4_pairing(self):
        c = self.http
        admin = {"X-Admin-Password": "pair-local-only"}
        path = "/api/admin/x4-pairing"
        url = path + "/pair20"
        snapshot = "/api/v1/kiosk/snapshot?view=x4"
        reader = {"X-Device-Model": "xteink-x4", "X-Firmware-Release": "17", "X-Device-Id": "pair20"}
        c.get(snapshot, headers=reader).raise_for_status()
        self.assertEqual(c.post(url).status_code, 409)
        c.put("/api/admin/secrets", json={"admin_password": admin["X-Admin-Password"]}).raise_for_status()
        try:
            self.assertEqual(c.post(url).status_code, 401)
            self.assertEqual(c.post(path + "/unknown", headers=admin).status_code, 404)
            first = c.post(url, headers=admin).json()["device_token"]
            paired = {**reader, "X-Device-Token": first}
            self.assertNotIn(first, c.get(path, headers=admin).text)
            c.get(snapshot, headers=reader).raise_for_status()
            self.assertEqual(c.get(snapshot, headers={**paired, "X-Device-Id": "other"}).status_code, 401)
            c.get(snapshot, headers=paired).raise_for_status()
            self.assertEqual(c.get(snapshot, headers=reader).status_code, 401)
            c.get("/api/v1/x4/opds", headers=paired).raise_for_status()
            self.assertEqual(c.get("/api/v1/weather", headers=paired).status_code, 401)
            shared = c.get("/api/admin/devices", headers=admin).json()["device_token"]
            self.assertEqual(c.get(snapshot, headers={**reader, "X-Device-Token": shared}).status_code, 401)
            ota = "/api/v1/ota/xteink-x4/latest"
            self.assertNotEqual(c.get(ota, headers=paired).status_code, 401)
            self.assertEqual(c.get(ota, headers=reader).status_code, 401)
            second = c.post(url, headers=admin).json()["device_token"]
            c.get(snapshot, headers=paired).raise_for_status()
            updated = {**reader, "X-Device-Token": second}
            c.get(snapshot, headers=updated).raise_for_status()
            self.assertEqual(c.get(snapshot, headers=paired).status_code, 401)
            c.delete(url, headers=admin).raise_for_status()
            for h in (reader, paired, updated):
                self.assertEqual(c.get(snapshot, headers=h).status_code, 401)
            third = c.post(url, headers=admin).json()["device_token"]
            c.get(snapshot, headers={**reader, "X-Device-Token": third}).raise_for_status()
        finally:
            c.delete("/api/admin/devices/xteink-x4:pair20", headers=admin)
            c.put("/api/admin/secrets", headers=admin, json={"admin_password": ""}).raise_for_status()

    def test_x4_profiles(self):
        c = self.http
        path = "/api/admin/devices"
        reader = "xteink-x4:profile18"
        url = path + "/" + reader
        snap = "/api/v1/kiosk/snapshot?view=x4"
        h = {"X-Device-Model": "xteink-x4", "X-Device-Id": "profile18", "X-Firmware-Release": "15"}
        c.get(snap, headers=h).raise_for_status()
        profile = {"name": "书房阅读器", "room": "书房", "group": "阅读"}
        self.assertEqual(c.put(url + "/profile", json={"name": " "}).status_code, 422)
        c.put(url + "/profile", json=profile).raise_for_status()
        c.get(snap, headers=h).raise_for_status()
        self.assertEqual(c.delete(path + "/xteink-x4").status_code, 409)
        c.delete(url).raise_for_status()
        self.assertEqual(c.get(snap, headers=h).status_code, 403)
        self.assertEqual(c.get("/api/v1/x4/cards/words", headers=h).status_code, 403)
        self.assertEqual(c.get("/api/v1/x4/opds", headers=h).status_code, 403)
        self.assertNotIn(reader, [d["id"] for d in c.get(path).json()["devices"]])
        self.assertNotIn(reader, [d["id"] for d in c.get("/api/v1/devices/xteink-x4").json()["devices"]])
        self.assertIn(reader, [d["id"] for d in c.get(path).json()["removed"]])
        c.post(url + "/restore").raise_for_status()
        c.get(snap, headers=h).raise_for_status()
        d = next(d for d in c.get(path).json()["devices"] if d["id"] == reader)
        self.assertEqual({k: d[k] for k in profile}, profile)
        self.assertEqual(d["fw_release"], 15)
        c.delete(url).raise_for_status()

    def test_x4_fonts(self):
        c = self.http
        catalog = c.get("/api/admin/x4-fonts").json()
        self.assertEqual(len(catalog["families"]), 3)
        for family in catalog["families"]:
            self.assertEqual(len(family["files"]), 3)
            self.assertFalse(any(f["ready"] for f in family["files"]))
        self.assertEqual(c.get("/api/v1/x4/fonts/gateway.db").status_code, 404)
        self.assertEqual(c.post("/api/admin/x4-fonts/no-such-font").status_code, 404)

    def test_admin_auth(self):
        headers = {"X-Admin-Password": "temporary-local-test"}
        path = "/api/admin/secrets"
        self.http.put(
            path, json={"admin_password": headers["X-Admin-Password"]}
        ).raise_for_status()
        try:
            for name in ["devices", "x4-fonts", "ota", "ota/xteink-x4", "overview", "backups", "notifications", "rss", "x4-dashboard/xteink-x4", "x4-dashboard/xteink-x4/push", "x4-controls", "x4-study", "x4-frame"]:
                url = "/api/admin/" + name
                self.assertEqual(self.http.get(url).status_code, 401)
                self.http.get(url, headers=headers).raise_for_status()
        finally:
            self.http.put(
                path, headers=headers, json={"admin_password": ""}
            ).raise_for_status()

    def test_dashboard(self):
        c = self.http
        path = "/api/admin/x4-dashboard/xteink-x4"
        default = {"note": "", "push": True, "weather": True, "refresh_on_open": False, "hidden": [], "order": []}
        menu = {"order": ["brief", "dashboard", "calendar", "mijia", "words", "photos"],
                "hidden": [], "selected": "brief"}
        default["menu"] = menu
        self.assertEqual(c.get(path).json()["config"], default)
        self.assertEqual(c.get(path + ":unknown").status_code, 404)
        for bad in [{}, dict(default, order=[-1]), dict(default, hidden=[999999])]:
            self.assertEqual(c.put(path, json=bad).status_code, 422)
        override = dict(default, weather=False, refresh_on_open=True)
        try:
            c.put(path, json=override).raise_for_status()
            self.assertEqual(c.get(path).json()["config"], override)
            snapshot = "/api/v1/kiosk/snapshot?view=x4"
            result = c.get(snapshot).json()
            self.assertEqual(result["dashboard"], {"push": True, "weather": False, "refresh_on_open": True, "menu": menu})
            self.assertFalse(result["weather"]["ok"])
            self.assertTrue(c.get(snapshot, headers={"X-Device-Id": "office"}).json()["dashboard"]["weather"])
            self.assertNotIn("dashboard", c.get("/api/v1/kiosk/snapshot").json())
            self.assertEqual(c.put("/api/admin/settings/x4_dashboard:xteink-x4", json={}).status_code, 422)
        finally:
            c.put(path, json=default).raise_for_status()

    def test_push(self):
        c = self.http
        base = "/api/admin/x4-dashboard/xteink-x4"
        route = base + "/push"
        stream = "/api/v1/x4/stream"
        ack = "/api/v1/x4/ack"
        cfg = c.get(base).json()["config"]
        self.assertEqual(c.put(base, json=dict(cfg, note="字"*33)).status_code, 422)
        self.assertEqual(c.get(stream, headers={"X-Device-Token":"wrong"}).status_code, 401)
        self.assertEqual(c.get(stream, headers={"X-Device-Id":"bad/id"}).status_code, 404)
        self.assertEqual(c.post(route).json()["state"], "queued")
        try:
            with c.stream("GET", stream) as response:
                response.raise_for_status()
                lines = response.iter_lines()
                def event():
                    for line in lines:
                        if line.startswith("id: "):
                            payload = next(lines)
                            self.assertTrue(payload.startswith("data: "))
                            return line[4:], json.loads(payload[6:])
                    self.fail("missing event")
                previous, data = event()
                self.assertIn("hosts", data)
                self.assertIn("lunar", data["daily"])
                order = cfg["menu"]["order"]
                menu = {"order": order[::-1], "hidden": ["brief", "calendar"], "selected": "photos"}
                rejected = (
                    dict(menu, selected="brief"),
                    dict(menu, order=order[:-1] + [order[0]]),
                    dict(menu, hidden=order),
                )
                for bad in rejected:
                    self.assertEqual(c.put(base, json=dict(cfg, menu=bad)).status_code, 422)
                c.put(base, json=dict(cfg, menu=menu)).raise_for_status()
                _, menu_event = event()
                self.assertEqual(menu_event["dashboard"]["menu"], menu)
                legacy = {key: value for key, value in cfg.items() if key != "menu"}
                c.put(base, json=legacy).raise_for_status()
                _, legacy_event = event()
                self.assertEqual(legacy_event["dashboard"]["menu"], menu)
                secondary = c.get("/api/v1/kiosk/snapshot?view=x4", headers={"X-Device-Id":"another"}).json()
                self.assertNotIn("menu", secondary["dashboard"])
                self.assertTrue(c.get(route).json()["online"])
                c.put(base, json=dict(cfg, note="记得给花浇水")).raise_for_status()
                current, data = event()
                self.assertNotEqual(previous, current)
                self.assertEqual(len(base64.b64decode(data["dashboard"]["note_1bpp"])), 2912)
                self.assertEqual(c.post(ack, json={"id":previous, "result":"applied"}).status_code, 409)
                receipt = {"id":current, "result":"applied"}
                self.assertEqual(c.post(ack, headers={"X-Device-Id":"other"}, json=receipt).status_code, 409)
                self.assertEqual(c.post(ack, headers={"X-Device-Token":"bad"}, json=receipt).status_code, 401)
                c.post(ack, json=receipt).raise_for_status()
                self.assertEqual(c.get(route).json()["state"],"applied")
                c.post(route).raise_for_status()
                pending, _ = event()
            with c.stream("GET",stream) as response:
                lines = response.iter_lines()
                repeated, _ = event()
                self.assertEqual(pending,repeated)
                c.post(ack,json={"id":repeated,"result":"failed"}).raise_for_status()
                self.assertEqual(c.get(route).json()["state"],"failed")
        finally:
            c.put(base, json=cfg).raise_for_status()

    def test_x4_collections(self):
        c = self.http
        invalid = {"X-Device-Token":"bad"}
        for name in ["words","mijia","photos"]:
            self.assertEqual(c.get("/api/v1/x4/cards/"+name,headers=invalid).status_code,401)
        self.assertEqual(c.post("/api/v1/x4/power",headers=invalid,json={}).status_code,401)
        data = c.get("/api/v1/x4/cards/words").raise_for_status().content
        self.assertEqual(data[:5],b"X4C1\x02")
        self.assertEqual(data[-32:], hashlib.sha256(data[:-32]).digest())
        self.assertEqual(c.post("/api/v1/x4/power", json={"power": True, "ticket": "bad"}).status_code, 403)

    def test_x4_frame(self):
        c = self.http
        route = "/api/admin/x4-frame"
        url = "/api/v1/x4/frame"
        before = c.get(route).raise_for_status().json()["config"]
        self.assertEqual(before, {"minutes": 0, "fit": "contain", "wallpaper": ""})
        self.assertEqual(c.get(url, headers={"X-Device-Token": "bad"}).status_code, 401)
        for data in [{"minutes": -1}, {"minutes": 2}, {"wallpaper": "unknown"}, {"fit": "stretch"}]:
            self.assertEqual(c.put(route, json=data).status_code, 422)
        img = io.BytesIO()
        Image.new("L", (120, 240), 0).save(img, "PNG")
        photo = (
            c.post("/api/admin/photos/upload", files={"file": ("ink.png", img.getvalue(), "image/png")})
            .raise_for_status()
            .json()["photo"]
        )
        try:
            saved = {"minutes": 5, "fit": "cover", "wallpaper": photo["id"]}
            self.assertEqual(c.put(route, json=saved).raise_for_status().json()["config"], saved)
            pack = c.get(url).raise_for_status().content
            self.assertEqual(pack[:5], b"X4F1\x03")
            self.assertEqual(pack[18:20], bytes((5, 1)))
            self.assertEqual(len(pack), 48084 + 116000 * pack[5])
            self.assertEqual(pack[48020:48052], hashlib.sha256(pack[:48020]).digest())
            self.assertEqual(pack[-32:], hashlib.sha256(pack[:-32]).digest())
            self.assertEqual(pack[20:48020], b"\xff" * 48000)
            self.assertEqual(pack[68052:164052], b"\xff" * 96000)
        finally:
            c.delete("/api/admin/photos/" + photo["id"]).raise_for_status()
            self.assertFalse(c.get(route).json()["config"]["wallpaper"])
            c.put(route, json=before).raise_for_status()

    def test_x4_study(self):
        c = self.http
        route = "/api/v1/x4/reviews"
        data = c.get("/api/v1/x4/cards/words?study=1").raise_for_status().content
        self.assertEqual(data[18], 3)
        item = {"ticket": data[19:51].decode(), "known": True}
        body = {"answers": [item]}
        self.assertEqual(c.post(route, json=body, headers={"X-Device-Token": "bad"}).status_code, 401)
        self.assertEqual(c.post(route, json=body, headers={"X-Device-Id": "other"}).status_code, 409)
        self.assertEqual(c.post(route, json={"answers": [item, item]}).status_code, 422)
        for _ in range(2):
            self.assertEqual(c.post(route, json=body).raise_for_status().text, "X4R1 ok")
        self.assertEqual(c.get("/api/admin/x4-study").json()["known"], 1)
        self.assertEqual(c.get("/api/v1/x4/cards/words").content[18:51], bytes(33))

    def test_ota(self):
        c = self.http
        self.assertEqual(c.get("/api/v1/ota/xteink-x4/latest").status_code, 404)
        self.assertEqual(
            c.get(
                "/api/v1/ota/latest", headers={"X-Device-Token": "wrong"}
            ).status_code,
            401,
        )
        wave = bytearray(65536)
        wave[0], wave[12] = 233, 9
        wave[23] = 1
        wave[32:36] = bytes.fromhex("3254cdab")
        wave[48:54] = b"v0.9.6"
        wave[80:93] = b"epaper_hub_v1"
        wave[-32:] = hashlib.sha256(wave[:-32]).digest()

        def upload(version):
            return c.post(
                "/api/admin/ota/upload",
                files={"file": ("ws.bin", bytes(wave))},
                data={"version": version},
            )

        self.assertEqual(upload("v0.9.5").status_code, 400)
        c.post(
            "/api/admin/ota/upload",
            files={"file": ("ws.bin", bytes(wave))},
            data={"version": "v0.9.6"},
        ).raise_for_status()
        self.assertEqual(c.get("/api/v1/health").json()["ota_ver"], "v0.9.6")
        self.assertEqual(c.get("/api/v1/ota/firmware.bin").content, wave)
        c.delete("/api/admin/ota").raise_for_status()
        wave[300] = 42
        wave[-32:] = hashlib.sha256(wave[:-32]).digest()
        self.assertEqual(upload("v0.9.6").status_code, 409)
        self.assertFalse(c.get("/api/v1/ota/latest").json()["available"])

    def test_wireless_library(self):
        from xml.etree import ElementTree as ET
        from zipfile import ZipFile
        from ebooklib import epub

        c = self.http
        root = "/api/v1/x4/opds"
        admin = "/api/admin/books"
        bad = {"X-Device-Token": "invalid"}
        self.assertEqual(c.get(root, headers=bad).status_code, 401)
        self.assertEqual(c.get(root + "?page=0").status_code, 422)
        self.assertEqual(c.get(root + "/unknown.epub").status_code, 404)
        ns = "{http://www.w3.org/2005/Atom}"
        for n in range(11):
            f = (f"A & B {n}.txt", ("第一章 标题\n你好 <reader> & book\n" + "页" * 14000).encode())
            c.post(admin + "/upload", files={"file": f}).raise_for_status()
        feed = ET.fromstring(c.get(root).content)
        self.assertEqual(len(feed.findall(ns + "entry")), 10)
        nxt = feed.find(ns + "link[@rel='next']").get("href")
        last = ET.fromstring(c.get(nxt).content)
        self.assertEqual(len(last.findall(ns + "entry")), 1)
        self.assertIn("page=1", last.find(ns + "link[@rel='previous']").get("href"))
        entry = feed.find(ns + "entry")
        href = entry.find(ns + "link").get("href")
        self.assertEqual(c.get(href, headers=bad).status_code, 401)
        data = c.get(href).content
        self.assertEqual(c.get(href, headers={"Range": "bytes=0-3"}).status_code, 206)
        with ZipFile(io.BytesIO(data)) as z:
            self.assertEqual(z.namelist()[0], "mimetype")
            self.assertIsNone(z.testzip())
        book = epub.read_epub(io.BytesIO(data))
        self.assertGreaterEqual(len(book.spine), 2)
        self.assertIn("你好", book.get_item_with_id(book.spine[0][0]).get_content().decode())
        uploaded = c.post(admin + "/upload", files={"file": ("original.epub", data)}).json()["book"]
        self.assertTrue(uploaded["epub_original"])
        self.assertEqual(c.get(href).content, data)
        item = admin + "/" + uploaded["id"]
        c.put(item, json={"title": "新标题"}).raise_for_status()
        self.assertEqual(c.get(href).content, data)
        c.delete(item).raise_for_status()
        self.assertEqual(c.get(href).status_code, 404)

    def test_pages(self):
        import re

        self.http.get("/healthz").raise_for_status()
        sess = self.http.get("/api/admin/session").raise_for_status().json()
        self.assertTrue(sess["authenticated"])
        self.assertFalse(sess["password_required"])

        for page in ("/", "/kiosk"):
            resp = self.http.get(page).raise_for_status()
            self.assertEqual(resp.headers.get("cache-control"), "no-cache")
            self.assertEqual(resp.headers.get("x-content-type-options"), "nosniff")
            assets = re.findall(r'(?:src|href)="(/assets/[^"]+)"', resp.text)
            self.assertGreaterEqual(len(assets), 3)
            for asset in assets:
                ar = self.http.get(asset).raise_for_status()
                self.assertIn("immutable", ar.headers.get("cache-control", ""))

        for path in [
            "/api/admin/overview",
            "/api/admin/books",
            "/api/admin/diag/logs",
            "/api/admin/calendar",
            "/api/admin/hosts/events",
            "/api/admin/devices/esp32-s3-epaper-154/reporting",
        ]:
            self.http.get(path).raise_for_status()
        self.assertEqual(self.http.get("/internal/registry").status_code, 404)
        self.assertEqual(self.http.get("/api/admin/photos").json()["photos"], [])


if __name__ == "__main__":
    unittest.main()
