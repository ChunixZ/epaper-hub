"""Internal services. Only the Go gateway listens on the public port."""

import asyncio
from contextlib import asynccontextmanager

from fastapi import Depends, FastAPI

from backend.api import admin, dashboard, media, pairing, voice, x4
from backend.backup_svc import create_backup
from backend.media.daily_calendar import ensure_daily_calendar, generate_morning_brief
from backend.media.rss_digest import generate_rss_digest
from backend.runtime import (
    calendar_svc,
    host_monitor,
    mijia_svc,
    notifier_svc,
    scheduler,
    store,
    usage_svc,
    verify_admin,
    verify_device,
    weather_svc,
)


@asynccontextmanager
async def lifespan(app: FastAPI):
    # Initial non-blocking background warm-up
    scheduler.add_job(host_monitor.refresh_all, "interval", seconds=30, id="lan_hosts", max_instances=1)
    scheduler.add_job(weather_svc.refresh, "interval", minutes=20, id="weather", max_instances=1)
    scheduler.add_job(mijia_svc.refresh, "interval", seconds=120, id="mijia", max_instances=1)
    scheduler.add_job(usage_svc.refresh_org_costs, "interval", minutes=30, id="openai_costs", max_instances=1)
    scheduler.add_job(calendar_svc.refresh, "interval", minutes=30, id="calendar_ics", max_instances=1)
    scheduler.add_job(notifier_svc.evaluate_devices, "interval", minutes=15, id="device_alerts", max_instances=1)
    scheduler.add_job(
        lambda: ensure_daily_calendar(store, force=True),
        "cron",
        hour=0,
        minute=5,
        id="daily_calendar",
        max_instances=1,
    )
    scheduler.add_job(
        lambda: generate_rss_digest(store, force=False),
        "cron",
        hour=7,
        minute=30,
        id="rss_digest",
        max_instances=1,
    )
    scheduler.add_job(
        lambda: generate_morning_brief(store, weather_svc.get_cached(), host_monitor.get_cached(), calendar_svc.get_upcoming(days=2)),
        "cron",
        hour=8,
        minute=0,
        id="morning_brief",
        max_instances=1,
    )
    scheduler.add_job(
        lambda: create_backup(store),
        "cron",
        hour=3,
        minute=15,
        id="daily_backup",
        max_instances=1,
    )
    scheduler.add_job(
        lambda: store.prune_old_telemetry(30),
        "cron",
        hour=3,
        minute=30,
        id="prune_telemetry",
        max_instances=1,
    )
    scheduler.add_job(
        lambda: store.prune_old_host_history(7),
        "cron",
        hour=3,
        minute=35,
        id="prune_host_history",
        max_instances=1,
    )
    scheduler.add_job(
        lambda: store.prune_old_ai_usage(90),
        "cron",
        hour=3,
        minute=45,
        id="prune_ai_usage",
        max_instances=1,
    )
    scheduler.start()
    try:
        store.prune_old_telemetry(30)
        store.prune_old_host_history(7)
        store.prune_old_ai_usage(90)
        ensure_daily_calendar(store, force=False)
    except Exception:
        pass

    async def _initial_warmup():
        try:
            await host_monitor.refresh_all()
            await weather_svc.refresh()
            await calendar_svc.refresh()
            await asyncio.to_thread(
                generate_morning_brief, store, weather_svc.get_cached(), host_monitor.get_cached(), calendar_svc.get_upcoming(days=2)
            )
            if mijia_svc.logged_in:
                await mijia_svc.refresh()
        except Exception:
            pass

    warmup_task = asyncio.create_task(_initial_warmup())
    yield
    warmup_task.cancel()
    scheduler.shutdown(wait=False)


app = FastAPI(title="ePaper Hub Gateway", version="2.0.0", lifespan=lifespan)


for module in (admin, dashboard, media, pairing, voice, x4):
    app.include_router(module.router)


@app.get("/internal/device", dependencies=[Depends(verify_device)])
def device_auth():
    return {}


@app.get("/internal/admin", dependencies=[Depends(verify_admin)])
def admin_auth():
    return {}


@app.get("/internal/registry", dependencies=[Depends(verify_admin)])
def registry_auth():
    return {"device_token": store.get_secret("device_token")}
