#!/usr/bin/env python3
"""Unified build, sign, deploy, and byte-verified release CLI for ePaper Hub."""

import argparse
import datetime
import hashlib
import http.client
import json
import os
from pathlib import Path
import re
import shlex
import sqlite3
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import firmware  # noqa: E402

DEFAULT_GATEWAY = "http://192.168.2.4:8080"
DEFAULT_SIGNING_KEY = Path.home() / ".ssh" / "backup" / "ota-signing-key.pem"
ASSET_RE = re.compile(r'(?:src|href)="(/assets/[^"]+)"')


def _build_multipart(fields, files):
    boundary = "----epaperHubBoundary" + uuid.uuid4().hex
    parts = []
    for name, value in fields:
        parts.append(
            f"--{boundary}\r\n"
            f'Content-Disposition: form-data; name="{name}"\r\n\r\n'
            f"{value}\r\n".encode("utf-8")
        )
    for name, filename, content, content_type in files:
        parts.append(
            f"--{boundary}\r\n"
            f'Content-Disposition: form-data; name="{name}"; filename="{filename}"\r\n'
            f"Content-Type: {content_type}\r\n\r\n".encode("utf-8")
            + content
            + b"\r\n"
        )
    parts.append(f"--{boundary}--\r\n".encode("utf-8"))
    return f"multipart/form-data; boundary={boundary}", b"".join(parts)


class GatewayClient:
    """Minimal stdlib HTTP client that bypasses environment proxies for LAN gateways."""

    def __init__(self, base_url, admin_password="", device_token="", timeout=60):
        self.base_url = base_url.rstrip("/")
        self.admin_password = admin_password
        self.device_token = device_token
        self.timeout = timeout
        self._opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))

    def _headers(self, path, extra=None):
        hdrs = dict(extra or {})
        if self.admin_password and path.startswith("/api/admin/"):
            hdrs.setdefault("X-Admin-Password", self.admin_password)
        if self.device_token and path.startswith("/api/v1/"):
            hdrs.setdefault("X-Device-Token", self.device_token)
        return hdrs

    def request(self, method, path, data=None, headers=None):
        req = urllib.request.Request(
            self.base_url + path,
            data=data,
            headers=self._headers(path, headers),
            method=method,
        )
        try:
            with self._opener.open(req, timeout=self.timeout) as resp:
                return resp.status, dict(resp.headers.items()), resp.read()
        except urllib.error.HTTPError as exc:
            body = exc.read().decode("utf-8", errors="replace")
            raise RuntimeError(f"{method} {path} -> HTTP {exc.code}: {body}") from exc
        except (urllib.error.URLError, http.client.HTTPException, OSError) as exc:
            raise RuntimeError(f"{method} {path} failed: {exc}") from exc

    def get_json(self, path):
        _, _, raw = self.request("GET", path)
        return json.loads(raw.decode("utf-8"))

    def get_bytes(self, path):
        _, _, raw = self.request("GET", path)
        return raw

    def post_multipart(self, path, fields, files):
        ctype, body = _build_multipart(fields, files)
        _, _, raw = self.request("POST", path, data=body, headers={"Content-Type": ctype})
        return json.loads(raw.decode("utf-8"))


def validate_waveshare_image(data, expected_version):
    """Validate ESP32-S3 header, app descriptor, embedded version, and trailing SHA-256."""
    if not (65536 <= len(data) <= 0x1F0000):
        raise ValueError(f"Waveshare image size out of range: {len(data)}")
    if data[0] != 0xE9 or data[12:14] != b"\x09\x00" or data[23] != 1:
        raise ValueError("Invalid ESP32-S3 application image header or SHA-256 flag")
    if data[32:36] != bytes.fromhex("3254cdab"):
        raise ValueError("Missing ESP-IDF app descriptor magic")
    project = data[80:112].split(b"\x00", 1)[0].decode("ascii", errors="replace")
    if project != "epaper_hub_v1":
        raise ValueError(f"Unexpected ESP-IDF project name: {project!r}")
    embedded_ver = data[48:80].split(b"\x00", 1)[0].decode("ascii", errors="replace")
    if embedded_ver != expected_version:
        raise ValueError(f"Embedded version {embedded_ver!r} != expected {expected_version!r}")
    if hashlib.sha256(data[:-32]).digest() != data[-32:]:
        raise ValueError("ESP-IDF trailing SHA-256 checksum mismatch")
    return hashlib.sha256(data).hexdigest()


def validate_x4_package(pkg_dir, expected_version, expected_release):
    """Validate signed X4 release directory (latest.json + <sha256>.bin)."""
    pkg = Path(pkg_dir)
    manifest_path = pkg / "latest.json"
    if not manifest_path.is_file():
        raise FileNotFoundError(f"Missing manifest: {manifest_path}")
    manifest_raw = manifest_path.read_text(encoding="utf-8")
    manifest = json.loads(manifest_raw)
    if manifest.get("version") != expected_version:
        raise ValueError(f"Manifest version {manifest.get('version')!r} != {expected_version!r}")
    if manifest.get("release") != expected_release:
        raise ValueError(f"Manifest release {manifest.get('release')!r} != {expected_release!r}")
    sha = manifest.get("sha256", "")
    image_path = pkg / f"{sha}.bin"
    if not image_path.is_file():
        raise FileNotFoundError(f"Missing X4 image: {image_path}")
    data = image_path.read_bytes()
    if len(data) != manifest.get("size") or hashlib.sha256(data).hexdigest() != sha:
        raise ValueError("X4 image size or SHA-256 does not match manifest")
    return manifest_raw, manifest, image_path, data


def publish_waveshare(client, image_path, expected_version, notes=""):
    data = Path(image_path).read_bytes()
    sha = validate_waveshare_image(data, expected_version)
    filename = f"epaper-hub-waveshare-{expected_version}.bin"
    uploaded = client.post_multipart(
        "/api/admin/ota/upload",
        fields=[("version", expected_version), ("notes", notes)],
        files=[("file", filename, data, "application/octet-stream")],
    )
    health = client.get_json("/api/v1/health")
    if health.get("ota_ver") != expected_version:
        raise RuntimeError(f"/api/v1/health ota_ver={health.get('ota_ver')!r}, expected {expected_version!r}")
    meta = client.get_json("/api/v1/ota/latest")
    if meta.get("version") != expected_version or meta.get("sha256") != sha or meta.get("size") != len(data):
        raise RuntimeError(f"/api/v1/ota/latest metadata mismatch: {meta}")
    readback = client.get_bytes("/api/v1/ota/firmware.bin")
    if readback != data:
        raise RuntimeError("Waveshare /api/v1/ota/firmware.bin byte-for-byte readback mismatch")
    return {"version": expected_version, "size": len(data), "sha256": sha, "uploaded": uploaded}


def publish_x4(client, pkg_dir, expected_version, expected_release, channels=("beta", "latest")):
    manifest_raw, manifest, image_path, data = validate_x4_package(pkg_dir, expected_version, expected_release)
    sha = manifest["sha256"]
    for ch in channels:
        if ch not in ("beta", "latest"):
            raise ValueError(f"Invalid X4 channel: {ch!r}")
        client.post_multipart(
            "/api/admin/ota/xteink-x4",
            fields=[("target", ch), ("manifest", manifest_raw)],
            files=[("file", image_path.name, data, "application/octet-stream")],
        )
    for ch in channels:
        live = client.get_json(f"/api/v1/ota/xteink-x4/{ch}")
        if live != manifest:
            raise RuntimeError(f"X4 {ch} manifest readback mismatch: {live}")
    readback = client.get_bytes(f"/api/v1/ota/xteink-x4/{sha}.bin")
    if readback != data:
        raise RuntimeError(f"X4 /api/v1/ota/xteink-x4/{sha}.bin byte-for-byte readback mismatch")
    return {"version": expected_version, "release": expected_release, "size": len(data), "sha256": sha, "channels": list(channels)}


def _run(cmd, dry_run=False, **kwargs):
    print("+", " ".join(shlex.quote(str(c)) for c in cmd))
    if dry_run:
        return None
    return subprocess.run(cmd, check=True, **kwargs)


def cmd_status(args):
    wave = firmware.current(firmware.WAVE)
    x4 = firmware.current(firmware.X4)
    print(f"Local ledger: waveshare-154={wave['version']}  xteink-x4={x4['version']} (r{x4['release']})")
    if not args.gateway:
        return
    client = _make_client(args)
    health = client.get_json("/api/v1/health")
    wave_ota = client.get_json("/api/admin/ota")
    x4_ota = client.get_json("/api/admin/ota/xteink-x4")
    devices = client.get_json("/api/admin/devices").get("devices", [])
    print(f"Gateway {args.gateway}: health.ota_ver={health.get('ota_ver')}  waveshare.ota={wave_ota.get('version')}")
    lat = x4_ota.get("latest") or {}
    beta = x4_ota.get("beta") or {}
    print(f"Gateway X4: latest={lat.get('version')} (r{lat.get('release')})  beta={beta.get('version')} (r{beta.get('release')})")
    for d in devices:
        print(f"  device {d['id']}: fw={d.get('fw_ver')} bat={d.get('bat_pct')}% last_seen={d.get('last_seen')}")


def cmd_waveshare(args):
    if args.reserve:
        if args.dry_run:
            print("+ firmware.reserve('waveshare-154')")
        else:
            row = firmware.reserve(firmware.WAVE)
            print(f"Reserved {row['version']} for {firmware.WAVE}")
    ver = firmware.current(firmware.WAVE)["version"]
    tag = ver.replace(".", "")
    if args.image:
        image_path = Path(args.image).expanduser().resolve()
    else:
        out_dir = ROOT / "clients" / "waveshare-154" / f"build_{tag}"
        image_path = out_dir / "epaper_hub_v1.bin"
        ws_dir = ROOT / "clients" / "waveshare-154"
        defaults = "sdkconfig.defaults;sdkconfig.local" if (ws_dir / "sdkconfig.local").is_file() else "sdkconfig.defaults"
        if args.build_host:
            remote_dir = f"/tmp/waveshare-build-{tag}"
            _run(["ssh", args.build_host, f"rm -rf {remote_dir} && mkdir -p {remote_dir}/clients/waveshare-154 {remote_dir}/tools"], dry_run=args.dry_run)
            _run([
                "rsync", "-a",
                "--include=CMakeLists.txt", "--include=partitions.csv",
                "--include=sdkconfig.defaults", "--include=sdkconfig.local",
                "--include=main/***", "--exclude=*",
                f"{ws_dir}/", f"{args.build_host}:{remote_dir}/clients/waveshare-154/",
            ], dry_run=args.dry_run)
            _run(["scp", "-q", str(ROOT / "tools" / "firmware.py"), f"{args.build_host}:{remote_dir}/tools/firmware.py"], dry_run=args.dry_run)
            _run(["scp", "-q", str(ROOT / "firmware-versions.json"), f"{args.build_host}:{remote_dir}/firmware-versions.json"], dry_run=args.dry_run)
            _run([
                "ssh", args.build_host,
                f"sudo docker run --rm -v {remote_dir}:/repo -w /repo/clients/waveshare-154 "
                f"espressif/idf:v5.4.2 idf.py -B build_{tag} -DSDKCONFIG=build_{tag}/sdkconfig "
                f"-DSDKCONFIG_DEFAULTS={shlex.quote(defaults)} build",
            ], dry_run=args.dry_run)
            if not args.dry_run:
                out_dir.mkdir(parents=True, exist_ok=True)
            _run(["scp", "-q", f"{args.build_host}:{remote_dir}/clients/waveshare-154/build_{tag}/epaper_hub_v1.bin", str(image_path)], dry_run=args.dry_run)
            _run(["ssh", args.build_host, f"sudo rm -rf {remote_dir}"], dry_run=args.dry_run)
        else:
            _run([
                "docker", "run", "--rm",
                "-v", f"{ws_dir}:/repo/clients/waveshare-154",
                "-v", f"{ROOT / 'tools'}:/repo/tools:ro",
                "-v", f"{ROOT / 'firmware-versions.json'}:/repo/firmware-versions.json:ro",
                "-w", "/repo/clients/waveshare-154",
                "espressif/idf:v5.4.2",
                "idf.py", "-B", f"build_{tag}", f"-DSDKCONFIG=build_{tag}/sdkconfig",
                f"-DSDKCONFIG_DEFAULTS={defaults}", "build",
            ], dry_run=args.dry_run)

    if args.dry_run:
        if args.publish:
            print(f"+ publish_waveshare({args.gateway}, {image_path}, {ver})")
        return

    sha = validate_waveshare_image(image_path.read_bytes(), ver)
    print(f"Verified Waveshare {ver}: {image_path} ({image_path.stat().st_size} B, sha256={sha})")
    if args.publish:
        res = publish_waveshare(_make_client(args), image_path, ver, notes=args.notes or "")
        print(f"Published & readback verified: {res['version']} ({res['size']} B, sha256={res['sha256']})")


def cmd_x4(args):
    if args.reserve:
        if args.dry_run:
            print("+ firmware.reserve('xteink-x4')")
        else:
            row = firmware.reserve(firmware.X4)
            print(f"Reserved {row['version']} (r{row['release']}) for {firmware.X4}")
    row = firmware.current(firmware.X4)
    ver, rel = row["version"], row["release"]
    pub_client = (ROOT / "clients/xteink-x4/ota-public-key.pem").read_text(encoding="utf-8").strip()
    pub_gw = (ROOT / "gateway/internal/hub/x4.pem").read_text(encoding="utf-8").strip()
    if pub_client != pub_gw:
        raise SystemExit("Public key mismatch between clients/xteink-x4/ota-public-key.pem and gateway/internal/hub/x4.pem")

    image_path = Path(args.image).expanduser().resolve() if args.image else (ROOT / "clients/xteink-x4/build" / f"epaper-hub-x4-{ver}.bin")
    if not args.image:
        penv_py = ROOT / "clients/xteink-x4/build/platformio/penv/bin/python"
        pio_py = args.pio_python or (str(penv_py) if penv_py.exists() else sys.executable)
        _run([pio_py, str(ROOT / "clients/xteink-x4/build.py"), "--current", "-j", str(args.jobs)], dry_run=args.dry_run)

    pkg_dir = ROOT / "clients/xteink-x4/build" / f"ota-{ver}"
    signing_key = Path(args.signing_key).expanduser().resolve()
    if not args.dry_run and not signing_key.is_file():
        raise SystemExit(f"Signing key not found: {signing_key}")
    _run([
        sys.executable, str(ROOT / "clients/xteink-x4/package_release.py"),
        str(image_path), "--signing-key", str(signing_key), "--output", str(pkg_dir),
    ], dry_run=args.dry_run)

    channels = tuple(ch.strip() for ch in args.channels.split(",") if ch.strip())
    if args.dry_run:
        if args.publish:
            print(f"+ publish_x4({args.gateway}, {pkg_dir}, {ver}, r{rel}, channels={channels})")
        return

    _, manifest, _, _ = validate_x4_package(pkg_dir, ver, rel)
    print(f"Verified signed X4 {ver} (r{rel}): {manifest['size']} B, sha256={manifest['sha256']}")
    if args.publish:
        res = publish_x4(_make_client(args), pkg_dir, ver, rel, channels=channels)
        print(f"Published & readback verified: {res['version']} r{res['release']} on {res['channels']} (sha256={res['sha256']})")


def cmd_gateway(args):
    stamp = datetime.datetime.now().strftime("%Y%m%d")
    backup_tag = f"epaper-epaper-hub:before-{stamp}"
    _run([
        "ssh", args.host,
        f"sudo docker tag epaper-epaper-hub:latest {backup_tag} && "
        f"sudo docker exec epaper-hub python3 -c "
        f"\"from backend.config_store import ConfigStore; from backend.backup_svc import create_backup; print(create_backup(ConfigStore()))\" "
        f"|| sudo docker exec epaper-hub python3 -c "
        f"\"import sqlite3; s=sqlite3.connect('/data/gateway.db'); d=sqlite3.connect('/tmp/gateway.db.bak'); s.backup(d); d.close(); s.close()\"",
    ], dry_run=args.dry_run)
    _run([
        "rsync", "-av", "--delete",
        "--exclude=data/", "--exclude=firmware-src/", "--exclude=.venv/",
        "--exclude=.dockerignore", "--exclude=frontend/node_modules/",
        "--exclude=frontend/dist/", "--exclude=__pycache__/", "--exclude=*.pyc",
        f"{ROOT / 'gateway'}/", f"{args.host}:{args.remote_dir.rstrip('/')}/",
    ], dry_run=args.dry_run)
    _run([
        "ssh", args.host,
        f"cd {shlex.quote(args.remote_dir)} && sudo docker compose build && sudo docker compose up -d",
    ], dry_run=args.dry_run)
    if args.dry_run:
        print(f"+ verify live gateway {args.gateway}")
        return
    client = _make_client(args)
    deadline = time.time() + 45
    while time.time() < deadline:
        try:
            if client.get_json("/healthz").get("ok"):
                break
        except Exception:
            time.sleep(1)
    else:
        raise RuntimeError(f"Gateway {args.gateway}/healthz did not become ready")
    health = client.get_json("/api/v1/health")
    for page in ("/", "/kiosk"):
        status, hdrs, raw = client.request("GET", page)
        if status != 200:
            raise RuntimeError(f"{page} returned {status}")
        assets = ASSET_RE.findall(raw.decode("utf-8"))
        if len(assets) < 3:
            raise RuntimeError(f"{page} missing hashed assets: {assets}")
        for asset in assets:
            astatus, ahdrs, _ = client.request("GET", asset)
            cc = {k.lower(): v for k, v in ahdrs.items()}.get("cache-control", "")
            if astatus != 200 or "immutable" not in cc:
                raise RuntimeError(f"{asset} check failed: status={astatus} cache-control={cc!r}")
    print(f"Gateway live & verified: {args.gateway} (ota_ver={health.get('ota_ver')})")


def verify_backup_archive(archive_path):
    """Verify an epaper-backup-*.tar.gz archive safely (no path traversal + SQLite quick_check)."""
    path = Path(archive_path).expanduser().resolve()
    if not path.is_file():
        raise FileNotFoundError(f"Backup archive not found: {path}")
    with tarfile.open(path, "r:gz") as tf:
        names = tf.getnames()
        for name in names:
            p = Path(name)
            if p.is_absolute() or ".." in p.parts:
                raise ValueError(f"Unsafe archive member path: {name!r}")
        if "gateway.db" not in names:
            raise ValueError("Archive missing gateway.db")
        with tempfile.TemporaryDirectory() as tmp:
            db_out = Path(tmp) / "gateway.db"
            member = tf.getmember("gateway.db")
            src = tf.extractfile(member)
            if src is None:
                raise ValueError("Could not read gateway.db from archive")
            db_out.write_bytes(src.read())
            conn = sqlite3.connect(db_out)
            try:
                qc = conn.execute("PRAGMA quick_check").fetchone()[0]
                if qc != "ok":
                    raise ValueError(f"SQLite quick_check failed: {qc}")
                tables = {}
                for tbl in ("kv_settings", "lan_hosts", "telemetry"):
                    try:
                        tables[tbl] = int(conn.execute(f"SELECT COUNT(*) FROM {tbl}").fetchone()[0])
                    except sqlite3.Error:
                        tables[tbl] = -1
            finally:
                conn.close()
    return {
        "ok": True,
        "archive": str(path),
        "size_bytes": path.stat().st_size,
        "files": len(names),
        "has_secret_key": ".secret.key" in names,
        "has_ota": any(n.startswith("ota/") for n in names),
        "quick_check": "ok",
        "tables": tables,
    }


def cmd_doctor(args):
    """Run live gateway, firmware ledger, backup recency, device, and Pi host health checks."""
    checks = []

    def record(level, label, detail):
        checks.append((level, label, detail))
        print(f"[{level:<4}] {label}: {detail}")

    client = _make_client(args)
    try:
        hz = client.get_json("/healthz")
        if hz.get("ok"):
            record("PASS", "healthz", f"{args.gateway} healthy")
        else:
            record("FAIL", "healthz", str(hz))
    except Exception as exc:
        record("FAIL", "healthz", str(exc))
        raise SystemExit(1)

    try:
        status, _, raw = client.request("GET", "/")
        assets = ASSET_RE.findall(raw.decode("utf-8", errors="replace"))
        if status == 200 and len(assets) >= 3:
            record("PASS", "frontend", f"{len(assets)} hashed assets ({assets[0]})")
        else:
            record("WARN", "frontend", f"status={status} assets={assets}")
    except Exception as exc:
        record("FAIL", "frontend", str(exc))

    try:
        wave_local = firmware.current(firmware.WAVE)["version"]
        x4_local = firmware.current(firmware.X4)
        wave_live = client.get_json("/api/admin/ota").get("version") or ""
        x4_live = (client.get_json("/api/admin/ota/xteink-x4").get("latest") or {})
        if wave_live == wave_local:
            record("PASS", "ota-waveshare", f"live={wave_live} matches ledger")
        else:
            record("WARN", "ota-waveshare", f"live={wave_live or 'none'} != ledger={wave_local}")
        if x4_live.get("version") == x4_local["version"] and x4_live.get("release") == x4_local["release"]:
            record("PASS", "ota-x4", f"live={x4_live.get('version')} (r{x4_live.get('release')}) matches ledger")
        else:
            record("WARN", "ota-x4", f"live={x4_live.get('version')} (r{x4_live.get('release')}) != ledger={x4_local['version']} (r{x4_local['release']})")
    except Exception as exc:
        record("WARN", "ota-check", str(exc))

    try:
        bks = client.get_json("/api/admin/backups").get("backups", [])
        if not bks:
            record("WARN", "backups", "no automated backups found")
        else:
            newest = bks[0]
            age_h = (time.time() - float(newest.get("mtime") or 0)) / 3600.0
            lvl = "PASS" if age_h <= 36 else "WARN"
            record(lvl, "backups", f"{len(bks)} kept, latest {newest['filename']} ({age_h:.1f}h ago)")
    except Exception as exc:
        record("WARN", "backups", str(exc))

    try:
        devs = client.get_json("/api/admin/devices").get("devices", [])
        for d in devs:
            if d.get("kind") == "web":
                continue
            bat = d.get("bat_pct")
            usb = d.get("usb_powered")
            lvl = "WARN" if (bat is not None and bat <= 20 and not usb) else "PASS"
            record(lvl, f"device:{d['id']}", f"fw={d.get('fw_ver') or '—'} bat={bat}% usb={usb} last_seen={d.get('last_seen')}")
    except Exception as exc:
        record("WARN", "devices", str(exc))

    try:
        hosts = client.get_json("/api/admin/hosts").get("hosts", [])
        bad = [h["name"] for h in hosts if (h.get("live") or {}).get("online") is False or (h.get("live") or {}).get("alerts")]
        if bad:
            record("WARN", "lan-hosts", f"{len(hosts)} monitored, attention: {', '.join(bad)}")
        else:
            record("PASS", "lan-hosts", f"{len(hosts)} monitored, all healthy")
    except Exception as exc:
        record("WARN", "lan-hosts", str(exc))

    if args.host:
        try:
            out = subprocess.check_output(
                ["ssh", args.host, "sudo docker ps --filter name=epaper-hub --format '{{.Status}}' && df -P / | awk 'NR==2{print $5, $4}'"],
                text=True,
                timeout=15,
            ).strip().splitlines()
            cstatus = out[0] if out else "unknown"
            disk_info = out[1] if len(out) > 1 else ""
            pct = int(disk_info.split()[0].rstrip("%")) if disk_info and disk_info.split()[0].endswith("%") else 0
            record("PASS" if "healthy" in cstatus else "WARN", f"ssh:{args.host}:container", cstatus)
            record("WARN" if pct >= 85 else "PASS", f"ssh:{args.host}:disk", f"root usage {disk_info}")
        except Exception as exc:
            record("WARN", f"ssh:{args.host}", str(exc))

    fails = sum(1 for c in checks if c[0] == "FAIL")
    warns = sum(1 for c in checks if c[0] == "WARN")
    print(f"Doctor summary: {len(checks) - fails - warns} pass, {warns} warn, {fails} fail")
    if fails:
        raise SystemExit(1)


def cmd_restore(args):
    """Verify a backup archive locally and optionally apply a safe rollback restore on Pi."""
    info = verify_backup_archive(args.archive)
    print(
        f"Verified backup {info['archive']}: {info['files']} files, "
        f"quick_check={info['quick_check']}, secret_key={info['has_secret_key']}, "
        f"ota={info['has_ota']}, tables={info['tables']}"
    )
    if not info["has_secret_key"]:
        print("WARNING: archive does not contain .secret.key; encrypted secrets require the matching key.")
    if not args.apply or args.dry_run:
        print("Dry-run / verify-only complete. Pass --apply --host pi to execute live restore.")
        return

    remote_tmp = f"/tmp/epaper-restore-{int(time.time())}.tar.gz"
    remote_dir = shlex.quote(args.remote_dir)
    _run(["scp", "-q", info["archive"], f"{args.host}:{remote_tmp}"])
    _run([
        "ssh", args.host,
        f"set -e; cd {remote_dir}; "
        f"SAFETY=data/pre-restore-$(date +%Y%m%d-%H%M%S); "
        f"sudo docker compose stop; "
        f"sudo mkdir -p \"$SAFETY\"; "
        f"sudo cp -a data/gateway.db data/.secret.key \"$SAFETY/\" 2>/dev/null || true; "
        f"sudo tar -xzf {shlex.quote(remote_tmp)} -C data; "
        f"sudo rm -f data/gateway.db-wal data/gateway.db-shm {shlex.quote(remote_tmp)}; "
        f"sudo docker compose start",
    ])
    client = _make_client(args)
    deadline = time.time() + 30
    while time.time() < deadline:
        try:
            if client.get_json("/healthz").get("ok"):
                print(f"Restore applied & verified healthy: {args.gateway}")
                return
        except Exception:
            time.sleep(1)
    raise RuntimeError(f"Gateway {args.gateway}/healthz did not recover after restore")


def _make_client(args):
    return GatewayClient(
        args.gateway,
        admin_password=getattr(args, "admin_password", "") or os.environ.get("EPAPER_ADMIN_PASSWORD", ""),
        device_token=getattr(args, "device_token", "") or os.environ.get("EPAPER_DEVICE_TOKEN", ""),
    )


def build_parser():
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest="command", required=True)

    def add_common(sp):
        sp.add_argument("--gateway", default=DEFAULT_GATEWAY, help="Gateway base URL")
        sp.add_argument("--admin-password", default="", help="Admin password (or EPAPER_ADMIN_PASSWORD env)")
        sp.add_argument("--device-token", default="", help="Device token (or EPAPER_DEVICE_TOKEN env)")
        sp.add_argument("--dry-run", action="store_true", help="Print steps without executing")

    sp_status = sub.add_parser("status", help="Compare local firmware ledger with live gateway")
    add_common(sp_status)
    sp_status.set_defaults(func=cmd_status)

    sp_ws = sub.add_parser("waveshare", help="Build, verify, and optionally publish Waveshare 1.54 firmware")
    add_common(sp_ws)
    sp_ws.add_argument("--reserve", action="store_true", help="Allocate next firmware version first")
    sp_ws.add_argument("--build-host", default="", help="SSH host running espressif/idf:v5.4.2 (e.g. pi)")
    sp_ws.add_argument("--image", default="", help="Skip build and use existing epaper_hub_v1.bin")
    sp_ws.add_argument("--publish", action="store_true", help="Upload to gateway and verify readback")
    sp_ws.add_argument("--notes", default="", help="Release notes shown in admin/iOS")
    sp_ws.set_defaults(func=cmd_waveshare)

    sp_x4 = sub.add_parser("x4", help="Build, sign, verify, and optionally publish Xteink X4 firmware")
    add_common(sp_x4)
    sp_x4.add_argument("--reserve", action="store_true", help="Allocate next firmware version first")
    sp_x4.add_argument("--image", default="", help="Skip build and use existing epaper-hub-x4-*.bin")
    sp_x4.add_argument("--pio-python", default="", help="Python interpreter with pioarduino==6.1.19")
    sp_x4.add_argument("--signing-key", default=str(DEFAULT_SIGNING_KEY), help="ECDSA P-256 private key PEM")
    sp_x4.add_argument("--channels", default="beta,latest", help="Comma-separated OTA channels")
    sp_x4.add_argument("--publish", action="store_true", help="Upload to gateway and verify readback")
    sp_x4.add_argument("-j", "--jobs", type=int, default=8)
    sp_x4.set_defaults(func=cmd_x4)

    sp_gw = sub.add_parser("gateway", help="Backup, sync, rebuild, and verify Raspberry Pi gateway")
    add_common(sp_gw)
    sp_gw.add_argument("--host", default="pi", help="SSH host alias for Raspberry Pi")
    sp_gw.add_argument("--remote-dir", default="/home/dietpi/docker/epaper", help="Remote compose directory")
    sp_gw.set_defaults(func=cmd_gateway)

    sp_doc = sub.add_parser("doctor", help="Check live gateway, OTA ledger parity, backups, devices, and Pi disk")
    add_common(sp_doc)
    sp_doc.add_argument("--host", default="", help="Optional SSH host alias (e.g. pi) for container & disk checks")
    sp_doc.set_defaults(func=cmd_doctor)

    sp_res = sub.add_parser("restore", help="Verify a backup .tar.gz archive and optionally restore to Pi")
    add_common(sp_res)
    sp_res.add_argument("archive", help="Path to epaper-backup-*.tar.gz")
    sp_res.add_argument("--host", default="pi", help="SSH host alias for Raspberry Pi")
    sp_res.add_argument("--remote-dir", default="/home/dietpi/docker/epaper", help="Remote compose directory")
    sp_res.add_argument("--apply", action="store_true", help="Actually stop container and restore on --host")
    sp_res.set_defaults(func=cmd_restore)

    return p


def main(argv=None):
    args = build_parser().parse_args(argv)
    args.func(args)


if __name__ == "__main__":
    main()
