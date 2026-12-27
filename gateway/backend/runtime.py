"""Shared collectors and persistence for the internal worker."""

import secrets
import time
from collections import deque
from typing import Dict, Optional

from apscheduler.schedulers.asyncio import AsyncIOScheduler
from fastapi import Header, HTTPException, Request

from backend.collectors.calendar_ics import CalendarService
from backend.collectors.host_monitor import HostMonitorService
from backend.collectors.mijia_collector import MijiaService
from backend.collectors.notifier import NotifierService
from backend.collectors.openai_usage import OpenAIUsageService
from backend.collectors.weather_collector import WeatherService
from backend.config_store import ConfigStore
from backend.media.converters import (
    ensure_starter_vocab,
)
from backend.voice.pipeline import VoicePipelineService

store = ConfigStore()
ensure_starter_vocab(store)
notifier_svc = NotifierService(store)
calendar_svc = CalendarService(store)
host_monitor = HostMonitorService(store, notifier=notifier_svc)
weather_svc = WeatherService(store)
mijia_svc = MijiaService(store)
usage_svc = OpenAIUsageService(store)
voice_svc = VoicePipelineService(store, host_monitor, mijia_svc)
scheduler = AsyncIOScheduler()


_ADMIN_FAILS: Dict[str, deque] = {}
_ADMIN_FAIL_WINDOW_SEC = 60.0
_ADMIN_FAIL_LIMIT = 20


def verify_device(request: Request, x_device_token: Optional[str] = Header(default=None),
                  x_device_id: str = Header(default="")):
    path = request.url.path
    snapshot = path == "/api/v1/kiosk/snapshot"
    if x_device_id and (snapshot or path.startswith("/api/v1/x4/") or path == "/internal/device"):
        valid = store.reader_key(x_device_id, x_device_token or "", activate=snapshot)
        if valid is True:
            return
        if valid is False:
            raise HTTPException(status_code=401, detail="Reader key required")
    expected = store.get_secret("device_token")
    sec = store.get_setting("security") or {}
    enforce = bool(sec.get("enforce_device_token", False))
    if expected:
        matches = bool(x_device_token) and secrets.compare_digest(x_device_token, expected)
        if enforce and not matches:
            raise HTTPException(status_code=401, detail="Device token required")
        if x_device_token and not matches:
            raise HTTPException(status_code=401, detail="Invalid device token")


def verify_admin(request: Request = None, x_admin_password: Optional[str] = Header(default=None)):
    if not store.has_secret("admin_password_hash"):
        return
    if not x_admin_password:
        raise HTTPException(status_code=401, detail="Admin authentication required")
    client_ip = (
        (request.headers.get("x-forwarded-for", "").split(",")[0].strip() if request else "")
        or (request.client.host if request and request.client else "local")
    )
    now = time.monotonic()
    fails = _ADMIN_FAILS.setdefault(client_ip, deque())
    while fails and now - fails[0] > _ADMIN_FAIL_WINDOW_SEC:
        fails.popleft()
    if len(fails) >= _ADMIN_FAIL_LIMIT:
        raise HTTPException(status_code=429, detail="Too many failed authentication attempts")
    if not store.verify_admin_password(x_admin_password):
        fails.append(now)
        if len(_ADMIN_FAILS) > 256:
            stale = [k for k, v in _ADMIN_FAILS.items() if not v or now - v[-1] > _ADMIN_FAIL_WINDOW_SEC]
            for k in stale:
                _ADMIN_FAILS.pop(k, None)
        raise HTTPException(status_code=401, detail="Admin authentication required")
    fails.clear()
