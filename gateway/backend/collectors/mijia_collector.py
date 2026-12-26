"""Xiaomi Mi Home (米家) collector & whitelisted voice controller using mijiaAPI."""

import asyncio
import base64
import io
import json
import threading
import time
from pathlib import Path
from typing import Any, Dict, List, Optional

import qrcode


class MijiaService:
    def __init__(self, store):
        self.store = store
        self.auth_path: Path = store.data_dir / "mijia_auth.json"
        self.cache: List[Dict[str, Any]] = []
        self._dev_cache: Dict[str, Any] = {}
        self._prev_by_did: Dict[str, Dict[str, Any]] = {}
        self._offline_streak: Dict[str, int] = {}
        self._state_lock = threading.Lock()
        self._bg_refresh_task: Optional[asyncio.Task] = None
        self._qr_task: Optional[asyncio.Task] = None
        self.logged_in: bool = self.auth_path.exists()
        self.last_error: str = ""
        self._api = None
        self._qr_data_url: str = ""
        self._login_status: str = "idle"

    def _load_api(self):
        try:
            from mijiaAPI import mijiaAPI
            if self.auth_path.exists():
                api = mijiaAPI(str(self.auth_path))
                if api.available:
                    self._api = api
                    self.logged_in = True
                    return api
        except Exception as exc:
            self.last_error = str(exc)[:160]
        self.logged_in = False
        return None

    async def start_qr_login(self) -> Dict[str, Any]:
        """Start Mi Home QR code login flow using mijiaAPI 5.x and return QR PNG data URL."""
        self._login_status = "pending"
        self._qr_data_url = ""
        self.last_error = ""
        try:
            from mijiaAPI import mijiaAPI
            api = mijiaAPI(auth_data_path=str(self.auth_path))
            login_data = await asyncio.to_thread(api._get_qr_login_data)
            if login_data.get("refreshed"):
                self._api = api
                self.logged_in = True
                self._login_status = "ok"
                await self.refresh()
                return {"status": "ok", "message": "已有有效登录凭证，已自动刷新设备列表"}
            qr_url = login_data.get("loginUrl") or login_data.get("qr")
            if qr_url:
                img = qrcode.make(qr_url)
                buf = io.BytesIO()
                img.save(buf, format="PNG")
                self._qr_data_url = "data:image/png;base64," + base64.b64encode(buf.getvalue()).decode("ascii")
                if self._qr_task and not self._qr_task.done():
                    self._qr_task.cancel()
                self._qr_task = asyncio.create_task(self._poll_qr_login(api, login_data))
                return {
                    "status": "pending",
                    "qr_data_url": self._qr_data_url,
                    "qr_image_url": login_data.get("qr", ""),
                }
        except Exception as exc:
            self.last_error = str(exc)[:180]
            self._login_status = "error"
        return {
            "status": "error",
            "error": self.last_error or "获取米家登录二维码失败",
            "message": f"获取二维码失败: {self.last_error}",
        }

    async def _poll_qr_login(self, api_obj, login_data: Dict[str, Any]) -> None:
        try:
            await asyncio.to_thread(api_obj._complete_qr_login, login_data)
            self._api = api_obj
            self.logged_in = True
            self._login_status = "ok"
            self._qr_data_url = ""
            await self.refresh()
        except Exception as exc:
            self._login_status = "error"
            self.last_error = str(exc)[:180]

    @staticmethod
    def _find_power_prop(md, require_writable: bool = False) -> Optional[str]:
        props = getattr(md, "prop_list", {}) or {}
        def _ok(p) -> bool:
            if getattr(p, "type", "") != "bool":
                return False
            rw = getattr(p, "rw", "") or ""
            return ("w" in rw) if require_writable else ("r" in rw or "w" in rw)

        # 1. Exact standard keys first (lamps, washers, AC partners, plugs)
        for key in ("on", "on-2", "on_2", "switch"):
            if key in props and _ok(props[key]):
                return key
        # 2. Fallback: lowest siid writable bool property whose name starts with on-/on_
        cands = []
        for k, p in props.items():
            if not _ok(p):
                continue
            if k.startswith(("on-", "on_")) and "duration" not in k and "count" not in k:
                siid = int((getattr(p, "method", {}) or {}).get("siid", 99))
                cands.append((siid, k))
        if cands:
            cands.sort()
            return cands[0][1]
        return None

    def _extract_device_state(self, api, dev: Dict[str, Any]) -> Dict[str, Any]:
        from mijiaAPI import mijiaDevice
        did = str(dev.get("did", ""))
        name = dev.get("name", did)
        model = dev.get("model", "")
        online = bool(dev.get("isOnline", False))
        state: Dict[str, Any] = {
            "did": did,
            "name": name,
            "model": model,
            "localip": str(dev.get("localip") or ""),
            "online": online,
            "on": None,
            "controllable": False,
            "has_brightness": False,
            "brightness": None,
            "has_color_temp": False,
            "color_temp": None,
            "ct_min": 2700,
            "ct_max": 6500,
            "power_w": None,
            "summary": "在线" if online else "离线",
        }
        try:
            md = self._dev_cache.get(did)
            if md is None:
                md = mijiaDevice(api, did=did, sleep_time=0.15)
                self._dev_cache[did] = md
            props = getattr(md, "prop_list", {}) or {}
            pwr_key = self._find_power_prop(md, require_writable=False)
            state["controllable"] = self._find_power_prop(md, require_writable=True) is not None

            def _get_retry(k: str):
                for attempt in range(2):
                    try:
                        return md.get(k)
                    except Exception:
                        if attempt == 0:
                            time.sleep(0.15)
                return None

            if pwr_key:
                val = _get_retry(pwr_key)
                if val is not None:
                    state["on"] = bool(val)
            if "brightness" in props:
                state["has_brightness"] = "w" in (getattr(props["brightness"], "rw", "") or "")
                val = _get_retry("brightness")
                if val is not None:
                    state["brightness"] = int(val)
            ct_key = "color-temperature" if "color-temperature" in props else ("color_temperature" if "color_temperature" in props else None)
            if ct_key:
                ct_prop = props[ct_key]
                state["has_color_temp"] = "w" in (getattr(ct_prop, "rw", "") or "")
                rng = getattr(ct_prop, "range", None)
                if rng and len(rng) >= 2:
                    state["ct_min"], state["ct_max"] = int(rng[0]), int(rng[1])
                val = _get_retry(ct_key)
                if val is not None:
                    state["color_temp"] = int(val)
            for key in ("electric-power", "electric_power", "power-consumption", "power_consumption"):
                if key in props:
                    val = _get_retry(key)
                    if isinstance(val, (int, float)):
                        desc = str(getattr(props[key], "desc", "") or "").lower()
                        w = float(val) / 100.0 if "0.01w" in desc else float(val)
                        state["power_w"] = round(w, 1)
                        break
            # Anti-flap stabilization: if Mi Cloud briefly reports offline/empty for <3 consecutive polls,
            # preserve last-known online state so lamps never falsely flash offline!
            prev = self._prev_by_did.get(did)
            if online or state["on"] is not None:
                self._offline_streak[did] = 0
                if state["on"] is not None:
                    state["online"] = True
                    online = True
            else:
                streak = self._offline_streak.get(did, 0) + 1
                self._offline_streak[did] = streak
                if prev and prev.get("online") and streak < 3:
                    state["online"] = True
                    online = True
                    for fk in ("on", "brightness", "color_temp", "power_w"):
                        if state[fk] is None and prev.get(fk) is not None:
                            state[fk] = prev[fk]
            parts = []
            if not online:
                parts.append("离线")
            if state["on"] is not None:
                parts.append("开" if state["on"] else "关")
            if state["brightness"] is not None and state["on"]:
                parts.append(f"亮度 {state['brightness']}%")
            if state["color_temp"] is not None and state["on"]:
                parts.append(f"{state['color_temp']}K")
            if state["power_w"] is not None:
                parts.append(f"{state['power_w']}W")
            if parts:
                state["summary"] = " · ".join(parts)
            self._prev_by_did[did] = dict(state)
        except Exception:
            prev = self._prev_by_did.get(did)
            streak = self._offline_streak.get(did, 0) + 1
            self._offline_streak[did] = streak
            if prev and prev.get("online") and streak < 3:
                return dict(prev)
        return state

    async def refresh(self) -> List[Dict[str, Any]]:
        api = self._api or self._load_api()
        if not api:
            return self.cache
        raw_devs = None
        try:
            raw_devs = await asyncio.to_thread(api.get_devices_list)
        except Exception as exc:
            # Auto-retry once after reloading auth session on transient Mi Cloud error
            try:
                api2 = self._load_api()
                if api2:
                    raw_devs = await asyncio.to_thread(api2.get_devices_list)
                    api = api2
                else:
                    self.last_error = str(exc)[:180]
                    return self.cache
            except Exception as retry_exc:
                self.last_error = str(retry_exc or exc)[:180]
                return self.cache

        def _extract_locked(cur_api, dev):
            with self._state_lock:
                return self._extract_device_state(cur_api, dev)

        try:
            prefs = self.store.get_mijia_prefs()
            out: List[Dict[str, Any]] = []
            for d in (raw_devs or []):
                did = str(d.get("did", ""))
                pref = prefs.get(did, {})
                show = bool(pref.get("show_on_epd", False))
                allow = bool(pref.get("allow_voice_control", False))
                if show or allow:
                    item = await asyncio.to_thread(_extract_locked, api, d)
                else:
                    online = bool(d.get("isOnline", False))
                    item = {
                        "did": did,
                        "name": d.get("name", did),
                        "model": d.get("model", ""),
                        "localip": str(d.get("localip") or ""),
                        "online": online,
                        "on": None,
                        "controllable": True,
                        "brightness": None,
                        "power_w": None,
                        "summary": ("在线 · 未启用监控" if online else "离线 · 未启用监控"),
                    }
                item["show_on_epd"] = show
                item["allow_voice_control"] = allow
                out.append(item)
            # Fixed deterministic sort: online devices first, then sorted by name
            out.sort(key=lambda x: (not bool(x.get("online")), str(x.get("name") or "")))
            self.cache = out
            self.last_error = ""
        except Exception as exc:
            self.last_error = str(exc)[:180]
        return self.cache

    async def control_device(
        self,
        query_name_or_did: str,
        power: Optional[bool] = None,
        brightness: Optional[int] = None,
        color_temp: Optional[int] = None,
        enforce_whitelist: bool = True,
        exact_id: bool = False,
    ) -> Dict[str, Any]:
        api = self._api or self._load_api()
        if not api:
            return {"ok": False, "error": "米家账号尚未登录"}
        if not self.cache:
            await self.refresh()
        prefs = self.store.get_mijia_prefs()
        target = None
        for d in self.cache:
            if d["did"] == query_name_or_did or (not exact_id and (d["name"] == query_name_or_did or query_name_or_did in d["name"])):
                target = d
                break
        if not target:
            return {"ok": False, "error": f"未找到米家设备: {query_name_or_did}"}
        pref = prefs.get(target["did"], {})
        if enforce_whitelist and not pref.get("allow_voice_control"):
            return {"ok": False, "error": f"设备「{target['name']}」未在语音控制白名单中，已拒绝操作"}

        try:
            from mijiaAPI import mijiaDevice
            def _do():
                last_err = None
                for attempt in range(1 if exact_id else 2):
                    try:
                        cur_api = api if attempt == 0 else (self._load_api() or api)
                        md = self._dev_cache.get(target["did"]) if attempt == 0 else None
                        if md is None:
                            md = mijiaDevice(cur_api, did=target["did"], sleep_time=0.05)
                            self._dev_cache[target["did"]] = md
                        props = getattr(md, "prop_list", {}) or {}
                        acted = False
                        if power is not None:
                            pwr_key = self._find_power_prop(md, require_writable=True)
                            if not pwr_key:
                                raise RuntimeError(f"设备「{target['name']}」({target.get('model','')}) 不支持远程开关属性")
                            if exact_id:
                                current = md.get(pwr_key)
                                if type(current) is not bool or current == power:
                                    raise RuntimeError("米家状态已变化，请刷新")
                            md.set(pwr_key, bool(power))
                            acted = True
                        if brightness is not None:
                            if "brightness" not in props:
                                raise RuntimeError(f"设备「{target['name']}」不支持亮度调节")
                            rng = getattr(props["brightness"], "range", None)
                            lo, hi = (int(rng[0]), int(rng[1])) if (rng and len(rng) >= 2) else (1, 100)
                            md.set("brightness", max(lo, min(hi, int(brightness))))
                            acted = True
                        if color_temp is not None:
                            ct_key = "color-temperature" if "color-temperature" in props else ("color_temperature" if "color_temperature" in props else None)
                            if not ct_key:
                                raise RuntimeError(f"设备「{target['name']}」不支持色温调节")
                            rng = getattr(props[ct_key], "range", None)
                            lo, hi = (int(rng[0]), int(rng[1])) if (rng and len(rng) >= 2) else (2700, 6500)
                            md.set(ct_key, max(lo, min(hi, int(color_temp))))
                            acted = True
                        if not acted:
                            raise RuntimeError("未指定开关、亮度或色温参数")
                        return
                    except Exception as err:
                        last_err = err
                        self._dev_cache.pop(target["did"], None)
                        if attempt == 0 and not exact_id:
                            time.sleep(0.25)
                raise last_err
            await asyncio.to_thread(_do)

            if exact_id:
                # Keep exact-ID controls disarmed until a fresh reading confirms the state.
                target["on"] = None
                target["summary"] = "等待状态更新"
            else:
                # Optimistically update in-memory cache immediately so HTTP responds in ~0.3s!
                if power is not None:
                    target["on"] = bool(power)
                if brightness is not None:
                    target["brightness"] = int(brightness)
                if color_temp is not None:
                    target["color_temp"] = int(color_temp)
                parts = []
                if target.get("on") is not None:
                    parts.append("开" if target["on"] else "关")
                if target.get("brightness") is not None and target.get("on"):
                    parts.append(f"亮度 {target['brightness']}%")
                if target.get("color_temp") is not None and target.get("on"):
                    parts.append(f"{target['color_temp']}K")
                if target.get("power_w") is not None:
                    parts.append(f"{target['power_w']}W")
                if parts:
                    target["summary"] = " · ".join(parts)

            # Schedule debounced background refresh without blocking the HTTP response!
            if self._bg_refresh_task is None or self._bg_refresh_task.done():
                async def _delayed_sync():
                    await asyncio.sleep(1.5)
                    await self.refresh()
                self._bg_refresh_task = asyncio.create_task(_delayed_sync())

            return {"ok": True, "device": target["name"], "power": power, "brightness": brightness, "color_temp": color_temp}
        except Exception as exc:
            msg = str(exc)[:180]
            if not target.get("online"):
                msg = f"设备当前离线，米家云端拒绝控制 ({msg})"
            return {"ok": False, "error": msg}

    def get_epd_devices(self) -> List[Dict[str, Any]]:
        return [d for d in self.cache if d.get("show_on_epd")]

    def get_status(self) -> Dict[str, Any]:
        return {
            "logged_in": self.logged_in,
            "login_status": self._login_status,
            "qr_data_url": self._qr_data_url,
            "last_error": self.last_error,
            "devices": self.cache,
            "whitelist_count": sum(1 for d in self.cache if d.get("allow_voice_control")),
        }


if __name__ == "__main__":
    from backend.config_store import ConfigStore
    from mijiaAPI import mijiaAPI
    st = ConfigStore()
    auth_file = st.data_dir / "mijia_auth.json"
    print(f"Starting Mi Home QR Login -> saving to {auth_file}")
    api = mijiaAPI(auth_data_path=str(auth_file))
    api.login()
    print("Login complete!")
