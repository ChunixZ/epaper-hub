import asyncio
import datetime
import json
import re
import secrets
import time
from pathlib import Path
from typing import Any, Dict, Optional

from fastapi import (
    APIRouter,
    Header,
    Depends,
    HTTPException,
)
from fastapi.responses import Response

from backend.media.converters import (
    list_vocab,
)
from backend.media.daily_calendar import ensure_daily_calendar, solar_to_lunar
from backend.media.renderer import render_screen_png
from backend.media.x4_note import note_bitmap
from backend.runtime import (
    calendar_svc,
    host_monitor,
    mijia_svc,
    store,
    usage_svc,
    verify_admin,
    verify_device,
    weather_svc,
)

router = APIRouter()


def _host_alert_messages(host):
    name = str(host.get("name") or host.get("ip") or "Host")
    if not host.get("online"):
        yield "offline", f"{name}离线"
        return

    # The collector has already applied this host's configured thresholds.
    kinds = host.get("alerts") or []
    cpu, temp, disk = host.get("cpu_pct"), host.get("temp_c"), host.get("disk_pct")
    if "cpu" in kinds and cpu is not None:
        yield "cpu", f"{name} CPU {cpu}%"
    if "temp" in kinds and temp is not None:
        yield "temp", f"{name}高温{temp:.0f}°C"
    if "disk" in kinds and disk is not None:
        yield "disk", f"{name}磁盘{disk:.0f}%"
    running, total = host.get("docker_ok"), host.get("docker_total")
    if "docker" in kinds and running is not None and total and running < total:
        yield "docker", f"{name}容器{running}/{total}"


def _build_host_alert_banner(hosts=None) -> str:
    if hosts is None:
        hosts = host_monitor.get_cached() or []
    alerts = {}
    for host in hosts:
        identity = host.get("id") or host.get("ip") or host.get("name")
        for kind, message in _host_alert_messages(host):
            source = "gateway" if host.get("host_type") == "local" and kind in ("cpu", "temp", "docker") else identity
            alerts.setdefault((source, kind), message)
            if len(alerts) == 2:
                return " · ".join(alerts.values())
    return " · ".join(alerts.values())


@router.get("/api/v1/health")
async def device_health():
    ota_meta = _read_ota_meta()
    cal_meta = ensure_daily_calendar(store, force=False)
    disp = store.get_setting("display") or {}
    return {
        "ok": True,
        "ts": int(time.time()),
        "version": "0.9",
        "ota_ver": ota_meta.get("version", "") if ota_meta.get("available") else "",
        "alert_banner": _build_host_alert_banner(),
        "daily_cal_date": cal_meta.get("date", ""),
        "daily_cal_enabled": bool(disp.get("daily_calendar_enabled", True)),
        "settings": {
            "refresh": store.get_setting("refresh"),
            "display": disp,
            "modes": store.get_setting("modes"),
            "ai_model": (store.get_setting("ai") or {}).get("model", "gpt-4o-mini"),
        },
    }


def _build_kiosk_snapshot() -> Dict[str, Any]:
    hosts = host_monitor.get_cached()
    usage = usage_svc.get_summary()
    deck = (store.get_setting("vocab") or {}).get("active_deck", "ielts")
    if deck == "starter_ielts":
        deck = "ielts"
    words = list_vocab(store, deck=deck)
    word_today = words[int(time.time() // 3600) % len(words)] if words else None
    return {
        "ts": int(time.time()),
        "version": "0.9",
        "alert_banner": _build_host_alert_banner(hosts),
        "telemetry": store.get_latest_telemetry(),
        "weather": weather_svc.get_cached(),
        "hosts": hosts,
        "mijia": mijia_svc.get_epd_devices(),
        "mijia_logged_in": mijia_svc.logged_in,
        "ai_usage": {
            "today_calls": usage["today_calls"],
            "today_usd": usage.get("official_today_usd", usage["today_usd"]),
            "month_usd": usage.get("official_month_usd", usage["month_usd"]),
        },
        "vocab_word": word_today,
        "calendar_events": calendar_svc.get_upcoming(days=3)[:8],
    }


def _x4_daily(ts, weather, hosts, telemetry):
    # Keep the calendar on the same civil date as the Pi's daily jobs.
    zone = datetime.timezone(datetime.timedelta(hours=8))
    date = datetime.datetime.fromtimestamp(ts, zone).date()
    lunar = solar_to_lunar(date) if 1901 <= date.year <= 2099 else {}
    daily = {
        "lunar": lunar.get("lunar_text", ""),
        "zodiac": lunar.get("ganzhi", "") + lunar.get("zodiac", ""),
        "online": sum(1 for host, _ in hosts if host["online"]),
        "attention": sum(1 for host, _ in hosts if host["alert"]),
    }
    if weather.get("ok"):
        daily.update({key: weather.get(key) for key in ("temp_min", "temp_max")})
    # Discard stale sensor values instead of presenting them as current.
    if telemetry and 0 <= ts - (telemetry.get("ts") or 0) <= 7200:
        daily.update(indoor_ts=telemetry["ts"], indoor_c=telemetry.get("temp_c"),
                     indoor_hum=telemetry.get("hum_pct"))
    return daily


def _x4_snapshot(device_id: str = ""):
    reader = "xteink-x4"
    if device_id and re.fullmatch(r"[a-zA-Z0-9_-]{1,32}", device_id):
        reader += ":" + device_id
    config = store.get_setting("x4_dashboard:" + reader) or {}
    rank = {hid: i for i, hid in enumerate(config.get("order", []))}
    hidden = set(config.get("hidden", []))
    # Filter before generating the banner to avoid exposing hidden host names.
    hosts = []
    ordered = sorted(host_monitor.get_cached() or [], key=lambda h: rank.get(h.get("id"), len(rank)))
    for h in ordered:
        if not h.get("show_on_epd", True) or h.get("id") in hidden:
            continue
        host = {k: h.get(k) for k in ("online", "cpu_pct", "mem_pct")}
        if h.get("online"):
            for key in ("disk_pct", "temp_c", "docker_ok", "docker_total"):
                if h.get(key) is not None:
                    host[key] = h[key]
        host["name"] = str(h.get("name") or h.get("ip") or "Host")[:48]
        raw_visible = {**h, "name": host["name"]}
        banner = _build_host_alert_banner([raw_visible])
        host["alert"] = bool(banner or h.get("alerts"))
        hosts.append((host, raw_visible))
    hosts.sort(key=lambda item: not item[0]["alert"])
    note = config.get("note", "")
    menu = config.get("menu")
    show_weather = config.get("weather", True)
    weather = (weather_svc.get_cached() or {}) if show_weather else {}
    ts = int(time.time())
    return {
        "ts": ts,
        "daily": _x4_daily(ts, weather, hosts, store.get_latest_telemetry()),
        "dashboard": {
            "weather": show_weather,
            "refresh_on_open": config.get("refresh_on_open", False),
            "push": config.get("push", True),
            **({"note_1bpp": note_bitmap(note)} if note else {}),
            **({"menu": menu} if isinstance(menu, dict) else {}),
        },
        "weather": {
            k: weather.get(k) for k in ("ok", "city", "weather_text", "temp_c")
        },
        "host_total": len(hosts),
        "hosts": [h for h, _ in hosts[:24]],
        "alert_banner": _build_host_alert_banner([raw for _, raw in hosts]),
    }


@router.get("/api/v1/kiosk/snapshot", dependencies=[Depends(verify_device)])
async def device_kiosk_snapshot(view: str = "", x_device_id: str = Header(default="")):
    if view == "x4":
        return _x4_snapshot(x_device_id)
    return _build_kiosk_snapshot()


@router.get("/api/v1/render/screen.png", dependencies=[Depends(verify_device)])
async def device_render_screen(
    w: int = 400,
    h: int = 300,
    mode: str = "summary",
    theme: str = "light",
    dither: int = 0,
    lang: str = "zh",
    topbar: int = 1,
):
    snap = _build_kiosk_snapshot()
    png = await asyncio.to_thread(
        render_screen_png,
        snap,
        width=w,
        height=h,
        mode=mode,
        theme=theme,
        one_bit=bool(dither),
        lang=lang,
        topbar=bool(topbar),
        store=store,
    )
    return Response(content=png, media_type="image/png")


@router.get("/api/v1/weather", dependencies=[Depends(verify_device)])
async def device_weather():
    w = weather_svc.get_cached()
    if not w.get("ok"):
        w = await weather_svc.refresh()
    return w


@router.get("/api/v1/dashboard/lan", dependencies=[Depends(verify_device)])
async def device_dashboard_lan():
    hosts = host_monitor.get_cached(only_epd=True)
    if not hosts:
        await host_monitor.refresh_all()
        hosts = host_monitor.get_cached(only_epd=True)
    tot_rx = round(sum(float(h.get("net_rx_mbps") or 0) for h in hosts), 1)
    tot_tx = round(sum(float(h.get("net_tx_mbps") or 0) for h in hosts), 1)
    d_ok = sum(int(h.get("docker_ok") or 0) for h in hosts if h.get("docker_total"))
    d_tot = sum(int(h.get("docker_total") or 0) for h in hosts if h.get("docker_total"))
    usage = usage_svc.get_summary()
    ai_cfg = store.get_setting("ai") or {}
    prov = ai_cfg.get("provider", "openai")
    active_model = (
        ai_cfg.get("deepseek_model", "deepseek-chat")
        if prov == "deepseek"
        else ai_cfg.get("model", "gpt-4o-mini")
    )
    last_rec = (usage.get("recent") or [None])[0] or {}
    return {
        "ts": int(time.time()),
        "hosts": hosts,
        "summary": {
            "net_rx_mbps": tot_rx,
            "net_tx_mbps": tot_tx,
            "docker_ok": d_ok,
            "docker_total": d_tot,
        },
        "ai_usage": {
            "provider": prov,
            "model": active_model,
            "today_calls": usage["today_calls"],
            "today_tokens": usage.get("today_tokens", 0),
            "today_usd": usage.get("official_today_usd", usage["today_usd"]),
            "month_calls": usage.get("month_calls", 0),
            "month_tokens": usage.get("month_tokens", 0),
            "month_usd": usage.get("official_month_usd", usage["month_usd"]),
            "last_model": last_rec.get("model", active_model),
            "last_ts": int(last_rec.get("ts") or 0),
            "source": usage.get("source", "local_ledger"),
        },
    }


@router.get("/api/v1/dashboard/mijia", dependencies=[Depends(verify_device)])
async def device_dashboard_mijia():
    return {
        "ts": int(time.time()),
        "logged_in": mijia_svc.logged_in,
        "devices": mijia_svc.get_epd_devices(),
        "whitelist_count": sum(
            1 for d in mijia_svc.cache if d.get("allow_voice_control")
        ),
    }


@router.post("/api/v1/dashboard/mijia/toggle", dependencies=[Depends(verify_device)])
async def device_dashboard_mijia_toggle(
    body: Dict[str, Any],
    x_device_token: Optional[str] = Header(default=None),
):
    expected = store.get_secret("device_token")
    if not expected or not x_device_token or not secrets.compare_digest(x_device_token, expected):
        raise HTTPException(status_code=403, detail="Device token required for Mi Home control")
    did = str(body.get("did") or "").strip()
    if not did:
        raise HTTPException(status_code=400, detail="Missing did")
    prefs = store.get_mijia_prefs()
    pref = prefs.get(did)
    if not pref or not pref.get("show_on_epd"):
        raise HTTPException(status_code=403, detail="Device not enabled for EPD control")
    return await mijia_svc.control_device(
        did, power=bool(body.get("power", True)), enforce_whitelist=False, exact_id=True
    )


def _ota_dir() -> Path:
    d = store.data_dir / "ota"
    d.mkdir(parents=True, exist_ok=True)
    return d


def _read_ota_meta() -> Dict[str, Any]:
    od = _ota_dir()
    bin_path = od / "firmware.bin"
    meta_path = od / "meta.json"
    if not bin_path.exists() or not meta_path.exists():
        return {"available": False}
    try:
        meta = json.loads(meta_path.read_text(encoding="utf-8"))
        meta["available"] = True
        meta["size"] = bin_path.stat().st_size
        meta["url"] = "/api/v1/ota/firmware.bin"
        return meta
    except Exception:
        return {"available": False}


@router.get("/api/admin/telemetry/history", dependencies=[Depends(verify_admin)])
async def admin_telemetry_history(hours: int = 24):
    pts = store.get_telemetry_history(hours=hours, max_points=120)
    return {"hours": hours, "points": pts, "alert_banner": _build_host_alert_banner()}


@router.get("/api/admin/usage/stats", dependencies=[Depends(verify_admin)])
async def admin_usage_stats(days: int = 7):
    return store.get_ai_usage_analytics(days=days)
