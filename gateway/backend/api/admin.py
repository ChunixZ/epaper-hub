import asyncio
import time
from typing import Any, Dict, List, Optional

from fastapi import APIRouter, Depends, HTTPException, Response
from pydantic import BaseModel, StrictBool

from backend.backup_svc import create_backup, list_backups
from backend.collectors.host_monitor import collect_host
from backend.media.converters import (
    count_vocab,
    list_books,
    list_fonts,
    list_photos,
)
from backend.runtime import (
    calendar_svc,
    host_monitor,
    mijia_svc,
    notifier_svc,
    store,
    usage_svc,
    verify_admin,
    verify_device,
    weather_svc,
)

router = APIRouter()


class DiagReportIn(BaseModel):
    fw_ver: str = ""
    rst_reason: int = 0
    rst_name: str = ""
    wake_cause: int = 0
    boot_seq: int = 0
    wdt_count: int = 0
    panic_count: int = 0
    crash_stage: str = ""
    last_stage: str = ""
    mode: int = 0
    bat_v: float = 0.0
    bat_pct: int = 0
    heap_free: int = 0
    psram_free: int = 0
    events: List[str] = []


@router.post("/api/v1/diag/report", dependencies=[Depends(verify_device)])
async def device_diag_report(body: DiagReportIn, device_id: str = "esp32-s3-epaper-154"):
    row_id = store.add_diag_log(body.model_dump(), device_id=device_id)
    print(
        f"[diag] report #{row_id} [{body.fw_ver}] rst={body.rst_name} "
        f"crash_stage={body.crash_stage} wdt={body.wdt_count} panic={body.panic_count} events={len(body.events)}",
        flush=True,
    )
    return {"ok": True, "id": row_id, "ts": int(time.time())}


@router.get("/api/admin/diag/logs", dependencies=[Depends(verify_admin)])
async def admin_diag_logs(limit: int = 30):
    logs = store.list_diag_logs(limit=limit)
    return {"ok": True, "count": len(logs), "logs": logs}


@router.delete("/api/admin/diag/logs", dependencies=[Depends(verify_admin)])
async def admin_diag_logs_clear():
    deleted = store.clear_diag_logs()
    return {"ok": True, "deleted": deleted}


@router.get("/api/admin/overview", dependencies=[Depends(verify_admin)])
async def admin_overview():
    return {
        "latest_telemetry": store.get_latest_telemetry(),
        "telemetry_24h": store.get_recent_telemetry(24),
        "weather": weather_svc.get_cached(),
        "hosts": host_monitor.get_cached(),
        "calendar_events": calendar_svc.get_upcoming(days=7),
        "mijia": mijia_svc.get_status(),
        "ai_usage": usage_svc.get_summary(),
        "counts": {
            "books": len(list_books(store)),
            "fonts": len(list_fonts(store)),
            "photos": len(list_photos(store)),
            "vocab": count_vocab(store),
        },
        "device_token": store.get_secret("device_token"),
        "settings": store.get_all_settings(),
        "secrets_status": {
            "has_openai_api_key": store.has_secret("openai_api_key"),
            "has_openai_admin_key": store.has_secret("openai_admin_key"),
            "openai_base_url": store.get_secret("openai_base_url") or "https://api.openai.com/v1",
            "has_deepseek_api_key": store.has_secret("deepseek_api_key"),
            "deepseek_base_url": store.get_secret("deepseek_base_url") or "https://api.deepseek.com/v1",
            "has_admin_password": store.has_secret("admin_password_hash"),
        },
    }


ALLOWED_SETTING_KEYS = frozenset({"weather", "refresh", "ai", "display", "modes", "vocab"})


@router.put("/api/admin/settings/{key}", dependencies=[Depends(verify_admin)])
async def admin_update_setting(key: str, body: Dict[str, Any]):
    if key.startswith("x4_dashboard:") or key in ("x4_power_ids", "x4_frame"):
        raise HTTPException(422, "请使用 X4 看板配置接口")
    if key not in ALLOWED_SETTING_KEYS:
        raise HTTPException(400, f"不允许修改受保护配置项: {key}")
    store.set_setting(key, body.get("value", body))
    if key == "weather":
        await weather_svc.refresh()
    return {"ok": True}


class SecretsUpdateIn(BaseModel):
    openai_api_key: Optional[str] = None
    openai_admin_key: Optional[str] = None
    openai_base_url: Optional[str] = None
    deepseek_api_key: Optional[str] = None
    deepseek_base_url: Optional[str] = None
    admin_password: Optional[str] = None
    device_token: Optional[str] = None


@router.put("/api/admin/secrets", dependencies=[Depends(verify_admin)])
async def admin_update_secrets(body: SecretsUpdateIn, response: Response):
    if body.openai_api_key is not None and body.openai_api_key.strip():
        store.set_secret("openai_api_key", body.openai_api_key.strip())
    if body.openai_admin_key is not None:
        store.set_secret("openai_admin_key", body.openai_admin_key.strip())
        if body.openai_admin_key.strip():
            await usage_svc.refresh_org_costs()
    if body.openai_base_url is not None:
        store.set_secret("openai_base_url", body.openai_base_url.strip())
    if body.deepseek_api_key is not None and body.deepseek_api_key.strip():
        store.set_secret("deepseek_api_key", body.deepseek_api_key.strip())
    if body.deepseek_base_url is not None:
        store.set_secret("deepseek_base_url", body.deepseek_base_url.strip())
    if body.device_token is not None and body.device_token.strip():
        store.set_secret("device_token", body.device_token.strip())
    if body.admin_password is not None:
        pw = body.admin_password.strip()
        if pw == "":
            if store.has_active_x4_keys() or bool(store.get_setting("x4_power_ids")):
                raise HTTPException(409, "已启用 X4 独立密钥或开关控制，请先撤销后再清除管理员密码")
        elif not (6 <= len(pw) <= 128):
            raise HTTPException(422, "管理员密码长度需在 6 至 128 位之间")
        store.set_admin_password(pw)
        response.headers["X-Admin-Password-Changed"] = "1"
    return {"ok": True}


# --- LAN Hosts CRUD & Test ---


@router.get("/api/admin/hosts", dependencies=[Depends(verify_admin)])
async def admin_list_hosts():
    cfg_hosts = store.list_hosts(include_secret=False)
    live_map = {h["id"]: h for h in host_monitor.get_cached()}
    for h in cfg_hosts:
        h["live"] = live_map.get(h["id"])
    return {"hosts": cfg_hosts}


@router.post("/api/admin/hosts", dependencies=[Depends(verify_admin)])
async def admin_create_host(body: Dict[str, Any]):
    hid = store.upsert_host(body)
    await host_monitor.refresh_all()
    return {"ok": True, "id": hid}


@router.put("/api/admin/hosts/{host_id}", dependencies=[Depends(verify_admin)])
async def admin_update_host(host_id: int, body: Dict[str, Any]):
    store.upsert_host(body, host_id=host_id)
    await host_monitor.refresh_all()
    return {"ok": True, "id": host_id}


@router.delete("/api/admin/hosts/{host_id}", dependencies=[Depends(verify_admin)])
async def admin_delete_host(host_id: int):
    store.delete_host(host_id)
    await host_monitor.refresh_all()
    return {"ok": True}


@router.post("/api/admin/hosts/test", dependencies=[Depends(verify_admin)])
async def admin_test_host(body: Dict[str, Any]):
    # Allow testing an unsaved host or an existing host_id (filling saved secret only when
    # the connection target matches the persisted host so stored secrets cannot be exfiltrated).
    payload = dict(body)
    if payload.get("id") and not payload.get("secret"):
        saved = store.get_host(int(payload["id"]), include_secret=True)
        if saved:
            same_target = (
                str(payload.get("ip", saved.get("ip", ""))).strip() == str(saved.get("ip", "")).strip()
                and int(payload.get("port") or saved.get("port") or 22) == int(saved.get("port") or 22)
                and str(payload.get("username", saved.get("username", ""))).strip() == str(saved.get("username", "")).strip()
                and str(payload.get("auth_type", saved.get("auth_type", "password"))).strip() == str(saved.get("auth_type", "password")).strip()
                and str(payload.get("host_type", saved.get("host_type", "ssh_linux"))).strip() == str(saved.get("host_type", "ssh_linux")).strip()
            )
            if not same_target:
                raise HTTPException(400, "修改主机地址、端口或用户名后需重新填写认证凭据")
            payload["secret"] = saved.get("secret", "")
    res = await collect_host(payload)
    return res


@router.post("/api/admin/hosts/refresh", dependencies=[Depends(verify_admin)])
async def admin_refresh_hosts():
    data = await host_monitor.refresh_all()
    return {"ok": True, "hosts": data}


@router.get("/api/admin/hosts/events", dependencies=[Depends(verify_admin)])
async def admin_host_events(limit: int = 30):
    return {"events": store.list_host_events(limit=limit)}


@router.get("/api/admin/hosts/{host_id}/history", dependencies=[Depends(verify_admin)])
async def admin_host_history(host_id: int, hours: int = 24):
    return {"host_id": host_id, "hours": hours, "points": store.get_host_history(host_id, hours=hours)}


# --- Mi Home ---


@router.get("/api/admin/mijia", dependencies=[Depends(verify_admin)])
async def admin_mijia_status():
    return mijia_svc.get_status()


@router.post("/api/admin/mijia/qr", dependencies=[Depends(verify_admin)])
async def admin_mijia_qr():
    return await mijia_svc.start_qr_login()


@router.post("/api/admin/mijia/refresh", dependencies=[Depends(verify_admin)])
async def admin_mijia_refresh():
    await mijia_svc.refresh()
    return mijia_svc.get_status()


@router.put("/api/admin/mijia/prefs", dependencies=[Depends(verify_admin)])
async def admin_mijia_prefs(body: Dict[str, Any]):
    store.set_mijia_pref(
        body["did"],
        body.get("name", ""),
        body.get("model", ""),
        bool(body.get("show_on_epd", False)),
        bool(body.get("allow_voice_control", False)),
        int(body.get("sort_order", 0)),
    )
    await mijia_svc.refresh()
    return {"ok": True}


@router.post("/api/admin/mijia/control", dependencies=[Depends(verify_admin)])
async def admin_mijia_control(body: Dict[str, Any]):
    return await mijia_svc.control_device(
        body["did"],
        power=body.get("power"),
        brightness=body.get("brightness"),
        color_temp=body.get("color_temp"),
        enforce_whitelist=False,
    )


class MijiaPower(BaseModel):
    did: str
    power: StrictBool


_power_lock = asyncio.Lock()


@router.post("/api/admin/mijia/power", dependencies=[Depends(verify_admin)])
async def admin_mijia_power(body: MijiaPower):
    """Widget toggles must never fall back to fuzzy device-name matching."""
    async with _power_lock:
        matches = [d for d in mijia_svc.cache if d.get("did") == body.did]
        if not mijia_svc.logged_in or not body.did.strip() or len(matches) != 1:
            raise HTTPException(409, "请重新选择米家设备")
        target = matches[0]
        current = target.get("on")
        if (
            target.get("online") is not True
            or target.get("controllable") is not True
            or type(current) is not bool
            or current == body.power
        ):
            raise HTTPException(409, "设备不可控或状态已改变")
        result = await mijia_svc.control_device(
            body.did, power=body.power, enforce_whitelist=False, exact_id=True
        )
        if not result.get("ok"):
            raise HTTPException(502, "米家操作未确认")
        return {"ok": True}


# --- AI & TTS Test ---


@router.get("/api/admin/weather/search", dependencies=[Depends(verify_admin)])
async def admin_weather_search(q: str):
    return {"results": await weather_svc.search_city(q)}


# --- Books ---


@router.put("/api/admin/security/token_enforce", dependencies=[Depends(verify_admin)])
async def admin_toggle_token_enforce(body: Dict[str, Any]):
    sec = store.get_setting("security") or {}
    sec["enforce_device_token"] = bool(body.get("enforce", False))
    store.set_setting("security", sec)
    return {"ok": True, **sec}


@router.get("/api/admin/backups", dependencies=[Depends(verify_admin)])
async def admin_list_backups():
    return {"backups": list_backups(store)}


@router.post("/api/admin/backups/run", dependencies=[Depends(verify_admin)])
async def admin_run_backup(keep: int = 7):
    return await asyncio.to_thread(create_backup, store, keep)


@router.get("/api/admin/notifications", dependencies=[Depends(verify_admin)])
async def admin_get_notifications():
    return notifier_svc.get_config()


@router.put("/api/admin/notifications", dependencies=[Depends(verify_admin)])
async def admin_update_notifications(body: Dict[str, Any]):
    try:
        return {"ok": True, **notifier_svc.update_config(body)}
    except ValueError as exc:
        raise HTTPException(status_code=422, detail=str(exc))


@router.post("/api/admin/notifications/test", dependencies=[Depends(verify_admin)])
async def admin_test_notifications():
    return await notifier_svc.send_message(
        "🔔 ePaper Hub 测试通知",
        "网关主动推送渠道连通正常，主机异常与设备低电量将自动提醒。",
        event="test",
    )


@router.get("/api/admin/calendar", dependencies=[Depends(verify_admin)])
async def admin_get_calendar():
    return calendar_svc.get_config()


@router.put("/api/admin/calendar", dependencies=[Depends(verify_admin)])
async def admin_update_calendar(body: Dict[str, Any]):
    try:
        cfg = await asyncio.to_thread(calendar_svc.update_config, body)
        return {"ok": True, **cfg}
    except ValueError as exc:
        raise HTTPException(status_code=422, detail=str(exc))


@router.post("/api/admin/calendar/refresh", dependencies=[Depends(verify_admin)])
async def admin_refresh_calendar():
    return await calendar_svc.refresh(force=True)
