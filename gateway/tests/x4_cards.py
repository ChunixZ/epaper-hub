"""Isolated X4 media and control tests. No home network or real appliances."""

import asyncio
import hashlib
import io
import os
import struct
import tempfile
from types import SimpleNamespace
from unittest.mock import AsyncMock, Mock, patch

from fastapi import HTTPException
from PIL import Image


async def run():
    from backend.api import x4
    from backend.media.converters import add_vocab_word, convert_photo_bytes
    from backend.runtime import mijia_svc, store

    async def pack(kind, code, offset=0, token="test"):
        data = (await x4.cards(kind, offset, "desk", token)).body
        assert hashlib.sha256(data[:-32]).digest() == data[-32:]
        magic, kind_id, count, index, total, ts = struct.unpack(">4sBBIII", data[:18])
        assert magic == b"X4C1" and kind_id == code and ts and index + count <= total
        assert len(data) == 50 + count * (33 + (20000 if code == 3 else 16000))
        return data

    store.set_setting("vocab", {"active_deck": "test"})
    for i in range(14):
        add_vocab_word(store, "card" + str(i), "测试内容", deck="test")
    assert (await pack("words", 2))[5] == 12
    assert (await pack("words", 2, 12))[5] == 2
    assert (await pack("photos", 3))[5] == 0
    raw = io.BytesIO()
    Image.new("RGB", (240, 480), "black").save(raw, format="PNG")
    item = convert_photo_bytes(store, "sample.png", raw.getvalue(), "threshold")
    assert (await pack("photos", 3))[5] == 1
    (store.data_dir / "photos" / (item["id"] + ".x4.png")).unlink()
    assert (await pack("photos", 3))[5] == 1
    mijia_svc.logged_in = True
    device = {
        "did": "lamp1",
        "name": "书房灯",
        "online": True,
        "on": False,
        "controllable": True,
        "show_on_epd": True,
    }
    mijia_svc.cache = [device, dict(device, did="hidden")]
    store.set_mijia_pref("lamp1", "书房灯", "light", True, False)
    data = await pack("mijia", 1)
    assert data[5] == 1 and data[18] == 0
    try:
        await x4.save_controls(x4.Permissions(ids=["lamp1"]))
        raise AssertionError("unauthenticated gateway")
    except HTTPException as error:
        assert error.status_code == 403
    store.set_admin_password("local-test")
    store.set_secret("device_token", "test")

    async def ticket():
        frame = await pack("mijia", 1)
        assert frame[18] == 2
        return frame[19:51].decode()

    async def denied(key, reader="desk", desired=True, token="test"):
        try:
            await x4.power(x4.Switch(ticket=key, power=desired), reader, token)
        except HTTPException as err:
            assert err.status_code in (403, 409)
            return
        raise AssertionError("unexpected acceptance")

    with patch.object(mijia_svc, "control_device", new=AsyncMock(return_value={"ok": True})) as control:
        await x4.save_controls(x4.Permissions(ids=["lamp1"]))
        assert (await pack("mijia", 1, token=""))[18] == 0
        await denied(await ticket(), token="")
        await denied(await ticket(), "wrong")
        await denied(await ticket(), desired=False)
        stale = await ticket()
        device["on"] = True
        await denied(stale)
        device["on"] = False
        expired = await ticket()
        x4._tickets[expired] = (0, *x4._tickets[expired][1:])
        await denied(expired)
        revoked = await ticket()
        await x4.save_controls(x4.Permissions(ids=[]))
        await denied(revoked)
        control.assert_not_called()
        await x4.save_controls(x4.Permissions(ids=["lamp1"]))
        key = await ticket()
        assert (await x4.power(x4.Switch(ticket=key, power=True), "desk", "test")).status_code == 202
        await denied(key)
        control.assert_awaited_once_with("lamp1", power=True, enforce_whitelist=False, exact_id=True)
    # Exercise the collector without importing credentials or contacting a cloud API.
    lamp = Mock()
    lamp.prop_list = {"on": SimpleNamespace(type="bool", rw="rw")}
    mijia_svc._api = object()
    mijia_svc.cache.insert(0, dict(device, name="lamp1", did="wrong"))
    with (
        patch("mijiaAPI.mijiaDevice", return_value=lamp) as factory,
        patch.object(mijia_svc, "refresh", new=AsyncMock()),
    ):
        lamp.get.return_value = True
        result = await mijia_svc.control_device("lamp1", power=True, enforce_whitelist=False, exact_id=True)
        assert not result["ok"]
        lamp.set.assert_not_called()
        factory.assert_called_once_with(mijia_svc._api, did="lamp1", sleep_time=0.05)
        lamp.get.return_value = False
        key = await ticket()
        assert (await x4.power(x4.Switch(ticket=key, power=True), "desk", "test")).status_code == 202
        lamp.set.assert_called_once_with("on", True)
        assert device["on"] is None and device["summary"] == "等待状态更新"
        assert (await pack("mijia", 1))[18] == 0
        mijia_svc._bg_refresh_task.cancel()
        await asyncio.gather(mijia_svc._bg_refresh_task, return_exceptions=True)
    print("X4 packs and simulated control checks passed")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        os.environ["EPAPER_DATA_DIR"] = tmp
        asyncio.run(run())
