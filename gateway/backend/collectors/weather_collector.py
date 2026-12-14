"""Free Open-Meteo weather collector & Chinese city geocoder."""

import time
from typing import Any, Dict, List

import httpx

WMO_CN = {
    0: "晴", 1: "晴间多云", 2: "多云", 3: "阴",
    45: "雾", 48: "冻雾",
    51: "毛毛雨", 53: "小雨", 55: "细雨",
    61: "小雨", 63: "中雨", 65: "大雨",
    66: "冻雨", 67: "强冻雨",
    71: "小雪", 73: "中雪", 75: "大雪", 77: "雪粒",
    80: "阵雨", 81: "强阵雨", 82: "暴雨",
    85: "阵雪", 86: "大阵雪",
    95: "雷阵雨", 96: "雷雨冰雹", 99: "强雷雹",
}


class WeatherService:
    def __init__(self, store):
        self.store = store
        self.cache: Dict[str, Any] = {}

    async def search_city(self, query: str) -> List[Dict[str, Any]]:
        url = "https://geocoding-api.open-meteo.com/v1/search"
        async with httpx.AsyncClient(timeout=8.0) as client:
            r = await client.get(url, params={"name": query, "count": 6, "language": "zh", "format": "json"})
            r.raise_for_status()
            results = r.json().get("results") or []
            return [
                {
                    "name": item.get("name", ""),
                    "admin1": item.get("admin1", ""),
                    "country": item.get("country", ""),
                    "lat": round(float(item["latitude"]), 4),
                    "lon": round(float(item["longitude"]), 4),
                    "timezone": item.get("timezone", "Asia/Shanghai"),
                }
                for item in results
            ]

    async def refresh(self) -> Dict[str, Any]:
        cfg = self.store.get_setting("weather") or {}
        lat = cfg.get("lat", 31.2304)
        lon = cfg.get("lon", 121.4737)
        tz = cfg.get("timezone", "Asia/Shanghai")
        city = cfg.get("city", "上海")
        url = "https://api.open-meteo.com/v1/forecast"
        params = {
            "latitude": lat,
            "longitude": lon,
            "current": "temperature_2m,relative_humidity_2m,weather_code,wind_speed_10m",
            "daily": "temperature_2m_max,temperature_2m_min,weather_code",
            "timezone": tz,
            "forecast_days": 2,
        }
        try:
            async with httpx.AsyncClient(timeout=10.0) as client:
                r = await client.get(url, params=params)
                r.raise_for_status()
                data = r.json()
            cur = data.get("current", {})
            daily = data.get("daily", {})
            wcode = int(cur.get("weather_code", 0))
            self.cache = {
                "city": city,
                "temp_c": round(float(cur.get("temperature_2m", 0)), 1),
                "hum_pct": int(cur.get("relative_humidity_2m", 0)),
                "wind_kmh": round(float(cur.get("wind_speed_10m", 0)), 1),
                "weather_code": wcode,
                "weather_text": WMO_CN.get(wcode, "未知"),
                "temp_min": round(float((daily.get("temperature_2m_min") or [0])[0]), 1),
                "temp_max": round(float((daily.get("temperature_2m_max") or [0])[0]), 1),
                "updated_ts": int(time.time()),
                "ok": True,
            }
        except Exception as exc:
            self.cache = {**self.cache, "city": city, "ok": False, "error": str(exc)[:120]}
        return self.cache

    def get_cached(self) -> Dict[str, Any]:
        return self.cache or {"city": (self.store.get_setting("weather") or {}).get("city", "上海"), "ok": False}
