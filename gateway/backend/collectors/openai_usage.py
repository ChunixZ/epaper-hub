"""OpenAI usage tracker: local SQLite ledger + optional official Organization Costs API."""

import time
from typing import Any, Dict

import httpx


class OpenAIUsageService:
    def __init__(self, store):
        self.store = store
        self.org_costs_cache: Dict[str, Any] = {}

    async def refresh_org_costs(self) -> Dict[str, Any]:
        admin_key = self.store.get_secret("openai_admin_key")
        if not admin_key:
            self.org_costs_cache = {}
            return {}
        now = time.localtime()
        month_start = int(time.mktime((now.tm_year, now.tm_mon, 1, 0, 0, 0, 0, 0, -1)))
        day_start = int(time.mktime((now.tm_year, now.tm_mon, now.tm_mday, 0, 0, 0, 0, 0, -1)))
        base_url = (self.store.get_secret("openai_base_url") or "https://api.openai.com/v1").rstrip("/")
        try:
            async with httpx.AsyncClient(timeout=10.0) as client:
                r = await client.get(
                    f"{base_url}/organization/costs",
                    params={"start_time": month_start, "bucket_width": "1d", "limit": 31},
                    headers={"Authorization": f"Bearer {admin_key}"},
                )
                r.raise_for_status()
                buckets = r.json().get("data") or []
            month_usd = 0.0
            today_usd = 0.0
            for b in buckets:
                b_start = int(b.get("start_time", 0))
                amt = sum(float(res.get("amount", {}).get("value", 0.0)) for res in (b.get("results") or []))
                month_usd += amt
                if b_start >= day_start:
                    today_usd += amt
            self.org_costs_cache = {
                "source": "openai_admin_api",
                "today_usd": round(today_usd, 4),
                "month_usd": round(month_usd, 4),
                "updated_ts": int(time.time()),
            }
        except Exception as exc:
            self.org_costs_cache = {"source": "error", "error": str(exc)[:140]}
        return self.org_costs_cache

    def get_summary(self) -> Dict[str, Any]:
        local = self.store.get_ai_usage_summary()
        if self.org_costs_cache.get("source") == "openai_admin_api":
            return {
                **local,
                "source": "openai_admin_api",
                "official_today_usd": self.org_costs_cache["today_usd"],
                "official_month_usd": self.org_costs_cache["month_usd"],
            }
        return {**local, "source": "local_ledger"}
