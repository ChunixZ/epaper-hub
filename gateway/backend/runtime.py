"""Shared collectors and persistence for the internal worker."""

from typing import Optional

from apscheduler.schedulers.asyncio import AsyncIOScheduler
from fastapi import Header, HTTPException, Request

from backend.collectors.host_monitor import HostMonitorService
from backend.collectors.mijia_collector import MijiaService
from backend.collectors.openai_usage import OpenAIUsageService
from backend.collectors.weather_collector import WeatherService
from backend.config_store import ConfigStore
from backend.media.converters import (
    ensure_starter_vocab,
)
from backend.voice.pipeline import VoicePipelineService

store = ConfigStore()
ensure_starter_vocab(store)
host_monitor = HostMonitorService(store)
weather_svc = WeatherService(store)
mijia_svc = MijiaService(store)
usage_svc = OpenAIUsageService(store)
voice_svc = VoicePipelineService(store, host_monitor, mijia_svc)
scheduler = AsyncIOScheduler()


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
        if enforce and (not x_device_token or x_device_token != expected):
            raise HTTPException(status_code=401, detail="Device token required")
        if x_device_token and x_device_token != expected:
            raise HTTPException(status_code=401, detail="Invalid device token")


def verify_admin(x_admin_password: Optional[str] = Header(default=None)):
    if store.has_secret("admin_password_hash"):
        if not x_admin_password or not store.verify_admin_password(x_admin_password):
            raise HTTPException(status_code=401, detail="Admin authentication required")
