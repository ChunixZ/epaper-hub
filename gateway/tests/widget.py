"""Exercise the widget power endpoint with a temporary store and no real devices."""

import asyncio
import os
import tempfile
from unittest.mock import AsyncMock, patch

import httpx
from fastapi import FastAPI


async def run():
    from backend.api.admin import router
    from backend.runtime import mijia_svc, store

    app = FastAPI()
    app.include_router(router)
    store.set_admin_password("test")
    path = "/api/admin/mijia/power"
    lamp = dict(did="42", name="Lamp", online=True, controllable=True, on=False)
    other = dict(lamp, did="2", name="Lamp 42")
    command = {"did": "42", "power": True}
    mijia_svc.logged_in = True
    control = AsyncMock(return_value={"ok": True})
    async with httpx.AsyncClient(transport=httpx.ASGITransport(app=app), base_url="http://test") as client:
        with patch.object(mijia_svc, "control_device", control):
            mijia_svc.cache = [other, lamp]
            assert (await client.post(path, json=command)).status_code == 401
            client.headers["X-Admin-Password"] = "test"
            assert (await client.post(path, json=dict(command, power=1))).status_code == 422
            for devices in (
                [other], [lamp, lamp], [dict(lamp, online=False)], [dict(lamp, controllable=False)],
                [dict(lamp, on=None)], [dict(lamp, on=True)],
            ):
                mijia_svc.cache = devices
                assert (await client.post(path, json=command)).status_code == 409
            control.assert_not_awaited()
            for devices in ([other, lamp], [lamp, other]):
                mijia_svc.cache = devices
                assert (await client.post(path, json=command)).json() == {"ok": True}
                control.assert_awaited_once_with("42", power=True, enforce_whitelist=False, exact_id=True)
                control.reset_mock()
            control.return_value = {"ok": False}
            assert (await client.post(path, json=command)).status_code == 502


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as data:
        os.environ["EPAPER_DATA_DIR"] = data
        asyncio.run(run())
