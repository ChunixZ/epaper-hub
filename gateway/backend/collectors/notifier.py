"""Proactive server-side alert push supporting Bark, Telegram Bot, and Generic Webhooks."""

import asyncio
import ipaddress
import time
from collections import deque
from typing import Any, Dict, List, Optional
from urllib.parse import urlparse

import httpx

ALERT_LABELS = {
    "offline": "离线",
    "cpu": "CPU 过高",
    "temp": "温度过高",
    "disk": "磁盘不足",
    "docker": "Docker 容器异常",
    "low_battery": "电量偏低",
}

DEFAULT_NOTIFY_CFG: Dict[str, Any] = {
    "enabled": False,
    "notify_recovery": True,
    "cooldown_min": 30,
    "low_battery_pct": 20,
    "bark_group": "ePaperHub",
    "telegram_chat_id": "",
}


def validate_webhook_url(url: str) -> str:
    """Allow public HTTPS/HTTP and LAN RFC1918 webhooks; block loopback and metadata IPs."""
    raw = (url or "").strip()
    if not raw:
        return ""
    parsed = urlparse(raw)
    if parsed.scheme not in ("http", "https") or not parsed.hostname:
        raise ValueError("推送地址必须为有效的 http:// 或 https:// URL")
    host = parsed.hostname.strip().lower()
    if host in ("localhost", "localhost.localdomain", "metadata.google.internal"):
        raise ValueError("不允许推送至本机或云元数据地址")
    try:
        ip = ipaddress.ip_address(host)
        if ip.is_loopback or ip.is_link_local or ip.is_multicast or ip.is_unspecified:
            raise ValueError("不允许推送至回环、链路本地或保留 IP 地址")
    except ValueError as exc:
        if "不允许推送至" in str(exc):
            raise
    return raw


class NotifierService:
    def __init__(self, store, transport: Optional[httpx.AsyncBaseTransport] = None):
        self.store = store
        self._transport = transport
        self._active_alerts: Dict[str, str] = {}
        self._last_sent_at: Dict[str, float] = {}
        self._history: deque = deque(maxlen=20)
        self._lock = asyncio.Lock()

    def _raw_cfg(self) -> Dict[str, Any]:
        saved = self.store.get_setting("notifications") or {}
        cfg = dict(DEFAULT_NOTIFY_CFG)
        cfg.update(saved)
        cfg["enabled"] = bool(cfg.get("enabled", False))
        cfg["notify_recovery"] = bool(cfg.get("notify_recovery", True))
        cfg["cooldown_min"] = max(5, min(1440, int(cfg.get("cooldown_min", 30) or 30)))
        cfg["low_battery_pct"] = max(0, min(50, int(cfg.get("low_battery_pct", 20) or 0)))
        cfg["bark_group"] = str(cfg.get("bark_group") or "ePaperHub").strip()[:32] or "ePaperHub"
        cfg["telegram_chat_id"] = str(cfg.get("telegram_chat_id") or "").strip()[:64]
        return cfg

    def get_config(self) -> Dict[str, Any]:
        cfg = self._raw_cfg()
        return {
            **cfg,
            "has_bark_url": self.store.has_secret("notify_bark_url"),
            "has_telegram_token": self.store.has_secret("notify_telegram_token"),
            "has_webhook_url": self.store.has_secret("notify_webhook_url"),
            "active_count": len(self._active_alerts),
            "history": list(self._history),
        }

    def update_config(self, body: Dict[str, Any]) -> Dict[str, Any]:
        cfg = self._raw_cfg()
        if "enabled" in body:
            cfg["enabled"] = bool(body["enabled"])
        if "notify_recovery" in body:
            cfg["notify_recovery"] = bool(body["notify_recovery"])
        if "cooldown_min" in body:
            cfg["cooldown_min"] = max(5, min(1440, int(body["cooldown_min"])))
        if "low_battery_pct" in body:
            cfg["low_battery_pct"] = max(0, min(50, int(body["low_battery_pct"])))
        if "bark_group" in body:
            cfg["bark_group"] = str(body["bark_group"] or "ePaperHub").strip()[:32] or "ePaperHub"
        if "telegram_chat_id" in body:
            cfg["telegram_chat_id"] = str(body["telegram_chat_id"] or "").strip()[:64]

        if body.get("clear_bark_url"):
            self.store.set_secret("notify_bark_url", "")
        elif body.get("bark_url"):
            self.store.set_secret("notify_bark_url", validate_webhook_url(str(body["bark_url"])))

        if body.get("clear_telegram_token"):
            self.store.set_secret("notify_telegram_token", "")
        elif body.get("telegram_bot_token"):
            tok = str(body["telegram_bot_token"]).strip()
            if len(tok) > 128 or " " in tok:
                raise ValueError("Telegram Bot Token 格式无效")
            self.store.set_secret("notify_telegram_token", tok)

        if body.get("clear_webhook_url"):
            self.store.set_secret("notify_webhook_url", "")
        elif body.get("webhook_url"):
            self.store.set_secret("notify_webhook_url", validate_webhook_url(str(body["webhook_url"])))

        self.store.set_setting("notifications", cfg)
        return self.get_config()

    async def send_message(
        self,
        title: str,
        body: str,
        *,
        event: str = "alert",
        details: Optional[List[str]] = None,
    ) -> Dict[str, Any]:
        cfg = self._raw_cfg()
        bark_url = (self.store.get_secret("notify_bark_url") or "").strip()
        tg_token = (self.store.get_secret("notify_telegram_token") or "").strip()
        tg_chat = cfg["telegram_chat_id"]
        webhook_url = (self.store.get_secret("notify_webhook_url") or "").strip()

        results: Dict[str, Dict[str, Any]] = {}
        client_kwargs: Dict[str, Any] = {"timeout": 8.0, "follow_redirects": False}
        if self._transport is not None:
            client_kwargs["transport"] = self._transport

        async with httpx.AsyncClient(**client_kwargs) as client:
            tasks = {}
            if bark_url:
                tasks["bark"] = self._send_bark(client, bark_url, title, body, cfg["bark_group"], event)
            if tg_token and tg_chat:
                tasks["telegram"] = self._send_telegram(client, tg_token, tg_chat, title, body)
            if webhook_url:
                tasks["webhook"] = self._send_webhook(client, webhook_url, title, body, event, details or [])

            if not tasks:
                return {"ok": False, "error": "尚未配置任何推送渠道", "results": {}}

            gathered = await asyncio.gather(*tasks.values(), return_exceptions=True)
            for name, outcome in zip(tasks.keys(), gathered):
                if isinstance(outcome, Exception):
                    results[name] = {"ok": False, "error": str(outcome)[:160]}
                else:
                    results[name] = outcome

        any_ok = any(r.get("ok") for r in results.values())
        self._history.appendleft({
            "ts": int(time.time()),
            "event": event,
            "title": title,
            "body": body[:200],
            "ok": any_ok,
            "channels": {k: bool(v.get("ok")) for k, v in results.items()},
        })
        return {"ok": any_ok, "results": results}

    async def _send_bark(
        self, client: httpx.AsyncClient, bark_url: str, title: str, body: str, group: str, event: str
    ) -> Dict[str, Any]:
        url = validate_webhook_url(bark_url).rstrip("/")
        payload = {
            "title": title,
            "body": body,
            "group": group,
            "level": "timeSensitive" if event == "alert" else "active",
        }
        r = await client.post(url, json=payload)
        return {"ok": 200 <= r.status_code < 300, "status": r.status_code}

    async def _send_telegram(
        self, client: httpx.AsyncClient, token: str, chat_id: str, title: str, body: str
    ) -> Dict[str, Any]:
        url = f"https://api.telegram.org/bot{token}/sendMessage"
        r = await client.post(url, json={"chat_id": chat_id, "text": f"{title}\n{body}"})
        return {"ok": 200 <= r.status_code < 300, "status": r.status_code}

    async def _send_webhook(
        self, client: httpx.AsyncClient, webhook_url: str, title: str, body: str, event: str, details: List[str]
    ) -> Dict[str, Any]:
        url = validate_webhook_url(webhook_url)
        payload = {
            "title": title,
            "body": body,
            "text": f"{title}\n{body}",
            "event": event,
            "alerts": details,
            "ts": int(time.time()),
        }
        r = await client.post(url, json=payload)
        return {"ok": 200 <= r.status_code < 300, "status": r.status_code}

    async def _process_alert_scope(self, prefix: str, current: Dict[str, str], title_alert: str, title_ok: str) -> None:
        cfg = self._raw_cfg()
        if not cfg["enabled"]:
            return
        now = time.monotonic()
        cooldown_s = cfg["cooldown_min"] * 60.0

        async with self._lock:
            prev_keys = {k for k in self._active_alerts if k.startswith(prefix)}
            curr_keys = set(current.keys())
            new_keys = curr_keys - prev_keys
            cleared_keys = prev_keys - curr_keys

            to_alert: List[str] = []
            for k in sorted(new_keys):
                last = self._last_sent_at.get(k, 0.0)
                if now - last >= cooldown_s:
                    to_alert.append(current[k])
                    self._last_sent_at[k] = now

            recovered: List[str] = []
            for k in sorted(cleared_keys):
                recovered.append(self._active_alerts[k])
                self._active_alerts.pop(k, None)

            for k, desc in current.items():
                self._active_alerts[k] = desc

        if to_alert:
            await self.send_message(title_alert, "\n".join(to_alert), event="alert", details=to_alert)
        if recovered and cfg["notify_recovery"]:
            await self.send_message(title_ok, "\n".join(f"已恢复：{item}" for item in recovered), event="recovery", details=recovered)

    async def evaluate_hosts(self, hosts: List[Dict[str, Any]]) -> None:
        current: Dict[str, str] = {}
        for h in hosts:
            hid = h.get("id") or h.get("name") or "?"
            name = str(h.get("name") or hid)
            for kind in h.get("alerts") or []:
                label = ALERT_LABELS.get(kind, kind)
                extra = ""
                if kind == "cpu" and h.get("cpu_pct") is not None:
                    extra = f" ({h['cpu_pct']}%)"
                elif kind == "temp" and h.get("temp_c") is not None:
                    extra = f" ({h['temp_c']}°C)"
                elif kind == "disk" and h.get("disk_pct") is not None:
                    extra = f" ({h['disk_pct']}%)"
                elif kind == "docker" and h.get("docker_total") is not None:
                    extra = f" ({h.get('docker_ok')}/{h.get('docker_total')})"
                current[f"host:{hid}:{kind}"] = f"{name} · {label}{extra}"
        await self._process_alert_scope("host:", current, "⚠️ ePaper Hub 主机告警", "✅ ePaper Hub 主机恢复")

    async def evaluate_devices(self) -> None:
        cfg = self._raw_cfg()
        threshold = cfg["low_battery_pct"]
        if not cfg["enabled"] or threshold <= 0:
            return
        devices = self.store.get_setting("devices") or []
        now_ts = int(time.time())
        current: Dict[str, str] = {}
        for d in devices:
            if d.get("removed") is True or d.get("kind") != "epaper":
                continue
            last_seen = int(d.get("last_seen") or 0)
            bat = d.get("bat_pct")
            if bat is None or d.get("usb_powered") is True:
                continue
            if last_seen > 0 and (now_ts - last_seen) <= 86400 and int(bat) <= threshold:
                did = str(d.get("id") or "device")
                name = str(d.get("name") or did)
                current[f"device:{did}:low_battery"] = f"{name} · 电量仅剩 {bat}%（阈值 ≤ {threshold}%）"
        await self._process_alert_scope("device:", current, "🔋 ePaper Hub 设备低电量提醒", "⚡ ePaper Hub 设备电量恢复")
