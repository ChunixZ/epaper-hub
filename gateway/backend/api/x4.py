"""X4 on-demand data and explicitly confirmed, single-use Mi Home commands."""

import asyncio
import secrets
import time
from typing import Literal

from fastapi import APIRouter, Depends, Header, HTTPException, Query, Response
from pydantic import BaseModel, Field, StrictBool

from backend.media.converters import list_photos
from backend.media.x4_cards import SPECS, collection
from backend.media.x4_frame import FrameSettings, frame_pack, options
from backend.media.x4_study import progress, submit
from backend.runtime import mijia_svc, store, verify_admin, verify_device

router = APIRouter()
_tickets = {}
_power_lock = asyncio.Lock()


def visible_devices():
    prefs = store.get_mijia_prefs()
    return [d for d in mijia_svc.get_epd_devices() if prefs.get(d["did"], {}).get("show_on_epd")]


def control_ready():
    return store.has_secret("admin_password_hash") and store.has_secret("device_token")


def authenticated(token, reader):
    return bool(
        token
        and control_ready()
        and (secrets.compare_digest(token.encode(), store.get_secret("device_token").encode())
             or store.reader_key(reader, token) is True)
    )


def allowed():
    return set(store.get_setting("x4_power_ids") or [])


@router.get("/api/admin/x4-controls", dependencies=[Depends(verify_admin)])
def controls():
    enabled = allowed()
    return {
        "ready": control_ready(),
        "devices": [
            {
                "id": d["did"],
                "name": d["name"],
                "enabled": d["did"] in enabled,
                "writable": bool(d.get("controllable")),
            }
            for d in visible_devices()
        ],
    }


class Permissions(BaseModel):
    ids: list[str]


@router.put("/api/admin/x4-controls", dependencies=[Depends(verify_admin)])
async def save_controls(body: Permissions):
    if body.ids and not control_ready():
        raise HTTPException(403, "请先设置管理员密码和设备令牌")
    available = {d["did"] for d in visible_devices() if d.get("controllable")}
    if not set(body.ids) <= available:
        raise HTTPException(422, "设备不可用，请刷新米家设备")
    store.set_setting("x4_power_ids", sorted(set(body.ids)))
    _tickets.clear()
    return controls()


def issue_tickets(devices, reader):
    enabled = allowed()
    now = time.monotonic()
    for key in list(_tickets):
        if _tickets[key][0] <= now:
            del _tickets[key]
    issued = {}
    for d in devices:
        if (
            not mijia_svc.logged_in
            or d["did"] not in enabled
            or not d.get("controllable")
            or not d.get("online")
            or type(d.get("on")) is not bool
        ):
            continue
        code = secrets.token_hex(16)
        _tickets[code] = (now + 120, reader, d["did"], d["name"], d["on"])
        issued[d["did"]] = (1 if d["on"] else 2, code.encode("ascii"))
    while len(_tickets) > 512:
        del _tickets[next(iter(_tickets))]
    return issued


@router.get("/api/v1/x4/cards/{kind}", dependencies=[Depends(verify_device)])
async def cards(
    kind: Literal["mijia", "words", "photos"],
    offset: int = Query(0, ge=0, le=2147483647),
    x_device_id: str = Header(default=""),
    x_device_token: str = Header(default=""),
    study: bool = False,
):
    devices, tickets = [], {}
    if kind == "mijia":
        if not mijia_svc.logged_in:
            raise HTTPException(409, "米家未登录")
        devices = [dict(d) for d in visible_devices()]
        if offset >= len(devices):
            offset = 0
        if authenticated(x_device_token, x_device_id):
            tickets = issue_tickets(devices[offset : offset + SPECS[kind][1]], x_device_id)
    data = await asyncio.to_thread(
        collection, store, kind, offset, devices, tickets, x_device_id if study else None
    )
    return Response(data, media_type="application/octet-stream", headers={"Cache-Control": "no-store"})


class Switch(BaseModel):
    ticket: str
    power: StrictBool


@router.post("/api/v1/x4/power", dependencies=[Depends(verify_device)])
async def power(
    body: Switch, x_device_id: str = Header(default=""), x_device_token: str = Header(default="")
):
    if not authenticated(x_device_token, x_device_id):
        raise HTTPException(403, "需要设备令牌")
    async with _power_lock:
        ticket = _tickets.pop(body.ticket, None)
        if ticket is None:
            raise HTTPException(409, "请刷新后重试")
        expiry, reader, did, name, previous = ticket
        if reader != x_device_id or time.monotonic() >= expiry or body.power == previous:
            raise HTTPException(409, "操作已失效")
        if did not in allowed() or not mijia_svc.logged_in:
            raise HTTPException(403, "未授权")
        target = next((d for d in visible_devices() if d["did"] == did), None)
        if (
            not target
            or target["name"] != name
            or not target.get("online")
            or not target.get("controllable")
            or target.get("on") is not previous
        ):
            raise HTTPException(409, "设备状态已改变")
        result = await mijia_svc.control_device(did, power=body.power, enforce_whitelist=False, exact_id=True)
        if not result.get("ok"):
            raise HTTPException(502, "米家操作未确认")
        return Response(status_code=202)


class Grade(BaseModel):
    ticket: str = Field(pattern=r"^[a-f0-9]{32}$")
    known: StrictBool


class Reviews(BaseModel):
    answers: list[Grade] = Field(min_length=1, max_length=12)


@router.post("/api/v1/x4/reviews", dependencies=[Depends(verify_device)])
def reviews(body: Reviews, x_device_id: str = Header(default="")):
    if len({a.ticket for a in body.answers}) != len(body.answers):
        raise HTTPException(422, "同一批次存在重复词卡")
    try:
        stale = submit(store, x_device_id, body.answers)
    except ValueError as exc:
        raise HTTPException(409, "请核对阅读器标识与网关") from exc
    return Response("X4R1 stale" if stale else "X4R1 ok", media_type="text/plain")


@router.get("/api/admin/x4-study", dependencies=[Depends(verify_admin)])
def study_progress():
    return progress(store)


@router.get("/api/admin/x4-frame", dependencies=[Depends(verify_admin)])
def frame_settings():
    photos = list_photos(store)
    return {
        "config": options(store, photos),
        "photos": [{"id": p["id"], "title": p.get("title") or p["id"]} for p in photos],
    }


@router.put("/api/admin/x4-frame", dependencies=[Depends(verify_admin)])
def save_frame(body: FrameSettings):
    if body.wallpaper and not any(p["id"] == body.wallpaper for p in list_photos(store)):
        raise HTTPException(422, "照片已移除，请重新选择")
    store.set_setting("x4_frame", body.model_dump())
    return frame_settings()


@router.get("/api/v1/x4/frame", dependencies=[Depends(verify_device)])
async def frame(offset: int = Query(0, ge=0, le=2147483647)):
    data = await asyncio.to_thread(frame_pack, store, offset)
    return Response(data, media_type="application/octet-stream", headers={"Cache-Control": "no-store"})
