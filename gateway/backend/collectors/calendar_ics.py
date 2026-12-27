"""RFC 5545 iCalendar (ICS) subscription collector with encrypted URL storage."""

import asyncio
import calendar as pycal
import datetime
import hashlib
import re
import time
from typing import Any, Dict, List, Optional, Tuple
from urllib.parse import urljoin, urlparse

import httpx

from backend.media.converters import _validate_public_http_url

MAX_CALENDARS = 10
MAX_ICS_BYTES = 2 * 1024 * 1024
BEIJING_TZ = datetime.timezone(datetime.timedelta(hours=8))

_WEEKDAY_MAP = {"MO": 0, "TU": 1, "WE": 2, "TH": 3, "FR": 4, "SA": 5, "SU": 6}


def _unfold_ics(text: str) -> List[str]:
    text = text.replace("\r\n", "\n").replace("\r", "\n")
    out: List[str] = []
    for raw in text.split("\n"):
        if raw.startswith((" ", "\t")) and out:
            out[-1] += raw[1:]
        else:
            out.append(raw)
    return out


def _unescape_ics(val: str) -> str:
    return (
        val.replace("\\n", " ")
        .replace("\\N", " ")
        .replace("\\,", ",")
        .replace("\\;", ";")
        .replace("\\\\", "\\")
        .strip()
    )


def _parse_ics_dt(raw_val: str, params: Dict[str, str], tz: datetime.timezone) -> Tuple[Optional[datetime.datetime], bool]:
    val = raw_val.strip()
    if not val:
        return None, False
    is_date = params.get("VALUE", "").upper() == "DATE" or (len(val) == 8 and val.isdigit())
    if is_date:
        m = re.match(r"^(\d{4})(\d{2})(\d{2})$", val)
        if not m:
            return None, False
        dt = datetime.datetime(int(m.group(1)), int(m.group(2)), int(m.group(3)), 0, 0, 0, tzinfo=tz)
        return dt, True
    m = re.match(r"^(\d{4})(\d{2})(\d{2})T(\d{2})(\d{2})(\d{2})?(Z)?$", val)
    if not m:
        return None, False
    y, mo, d, hh, mm = int(m.group(1)), int(m.group(2)), int(m.group(3)), int(m.group(4)), int(m.group(5))
    ss = int(m.group(6) or 0)
    if m.group(7) == "Z":
        dt = datetime.datetime(y, mo, d, hh, mm, ss, tzinfo=datetime.timezone.utc).astimezone(tz)
    else:
        dt = datetime.datetime(y, mo, d, hh, mm, ss, tzinfo=tz)
    return dt, False


def _parse_rrule(raw: str) -> Dict[str, str]:
    out: Dict[str, str] = {}
    for part in raw.strip().split(";"):
        if "=" in part:
            k, v = part.split("=", 1)
            out[k.strip().upper()] = v.strip().upper()
    return out


def _add_months(dt: datetime.datetime, months: int) -> datetime.datetime:
    total_m = (dt.month - 1) + months
    year = dt.year + total_m // 12
    month = (total_m % 12) + 1
    day = min(dt.day, pycal.monthrange(year, month)[1])
    return dt.replace(year=year, month=month, day=day)


def _expand_occurrences(
    start: datetime.datetime,
    duration: datetime.timedelta,
    rrule_raw: str,
    exdates: set,
    win_start: datetime.datetime,
    win_end: datetime.datetime,
    tz: datetime.timezone,
) -> List[datetime.datetime]:
    if not rrule_raw:
        end = start + duration
        if end > win_start and start < win_end and start.date() not in exdates:
            return [start]
        return []

    rr = _parse_rrule(rrule_raw)
    freq = rr.get("FREQ", "")
    if freq not in ("DAILY", "WEEKLY", "MONTHLY", "YEARLY"):
        return [start] if (start + duration > win_start and start < win_end) else []

    try:
        interval = max(1, int(rr.get("INTERVAL", "1")))
    except ValueError:
        interval = 1
    count_limit: Optional[int] = None
    if "COUNT" in rr:
        try:
            count_limit = max(1, int(rr["COUNT"]))
        except ValueError:
            count_limit = None
    until_dt: Optional[datetime.datetime] = None
    if "UNTIL" in rr:
        until_dt, until_date_only = _parse_ics_dt(rr["UNTIL"], {}, tz)
        if until_dt and until_date_only:
            until_dt = until_dt + datetime.timedelta(days=1) - datetime.timedelta(seconds=1)

    results: List[datetime.datetime] = []
    emitted = 0
    cur = start
    safety = 0

    if freq == "WEEKLY" and rr.get("BYDAY"):
        days_idx = sorted({_WEEKDAY_MAP[p[-2:]] for p in rr["BYDAY"].split(",") if len(p) >= 2 and p[-2:] in _WEEKDAY_MAP})
        if not days_idx:
            days_idx = [start.weekday()]
        week_monday = start - datetime.timedelta(days=start.weekday())
        # Fast-forward when no COUNT is set and event began long before window
        if count_limit is None and week_monday < win_start - datetime.timedelta(days=14):
            skip_weeks = int((win_start - week_monday).days // (7 * interval))
            if skip_weeks > 1:
                week_monday += datetime.timedelta(days=7 * interval * (skip_weeks - 1))
        while week_monday < win_end and safety < 2500:
            safety += 1
            for wd in days_idx:
                cand = week_monday + datetime.timedelta(days=wd)
                if cand < start:
                    continue
                if until_dt and cand > until_dt:
                    return results
                emitted += 1
                if count_limit and emitted > count_limit:
                    return results
                if cand >= win_end:
                    return results
                if cand + duration > win_start and cand.date() not in exdates:
                    results.append(cand)
            week_monday += datetime.timedelta(days=7 * interval)
        return results

    # Fast-forward non-counted long-running rules to near win_start
    if count_limit is None and cur < win_start - datetime.timedelta(days=32):
        if freq == "DAILY":
            steps = int((win_start - cur).days // interval) - 2
            if steps > 0:
                cur += datetime.timedelta(days=steps * interval)
        elif freq == "WEEKLY":
            steps = int((win_start - cur).days // (7 * interval)) - 2
            if steps > 0:
                cur += datetime.timedelta(days=steps * 7 * interval)
        elif freq == "MONTHLY":
            months_diff = (win_start.year - cur.year) * 12 + (win_start.month - cur.month)
            steps = (months_diff // interval) - 2
            if steps > 0:
                cur = _add_months(cur, steps * interval)
        elif freq == "YEARLY":
            years_diff = win_start.year - cur.year
            steps = (years_diff // interval) - 1
            if steps > 0:
                cur = _add_months(cur, steps * 12 * interval)

    while cur < win_end and safety < 4000:
        safety += 1
        if until_dt and cur > until_dt:
            break
        emitted += 1
        if count_limit and emitted > count_limit:
            break
        if cur + duration > win_start and cur.date() not in exdates:
            results.append(cur)
        if freq == "DAILY":
            cur += datetime.timedelta(days=interval)
        elif freq == "WEEKLY":
            cur += datetime.timedelta(days=7 * interval)
        elif freq == "MONTHLY":
            cur = _add_months(cur, interval)
        elif freq == "YEARLY":
            cur = _add_months(cur, 12 * interval)
    return results


def parse_ics_events(
    raw_text: str,
    *,
    calendar_name: str = "日程",
    now: Optional[datetime.datetime] = None,
    days: int = 7,
    tz: datetime.timezone = BEIJING_TZ,
) -> List[Dict[str, Any]]:
    """Parse VEVENT items from an ICS document and return upcoming events within `days`."""
    ref = (now or datetime.datetime.now(tz)).astimezone(tz)
    today = ref.date()
    win_start = datetime.datetime(today.year, today.month, today.day, 0, 0, 0, tzinfo=tz)
    win_end = win_start + datetime.timedelta(days=max(1, min(int(days), 30)))

    lines = _unfold_ics(raw_text)
    in_event = False
    cur: Dict[str, Any] = {}
    events: List[Dict[str, Any]] = []

    for line in lines:
        upper = line.strip().upper()
        if upper == "BEGIN:VEVENT":
            in_event = True
            cur = {"exdates": set()}
            continue
        if upper == "END:VEVENT":
            if in_event and cur.get("start") and cur.get("summary") and cur.get("status") != "CANCELLED":
                start: datetime.datetime = cur["start"]
                all_day: bool = bool(cur.get("all_day"))
                end: Optional[datetime.datetime] = cur.get("end")
                if end and end > start:
                    dur = end - start
                else:
                    dur = datetime.timedelta(days=1) if all_day else datetime.timedelta(hours=1)
                for occ in _expand_occurrences(
                    start, dur, cur.get("rrule", ""), cur["exdates"], win_start, win_end, tz
                ):
                    occ_end = occ + dur
                    # If a multi-day event started before today, anchor displayed date to today
                    disp_dt = occ if occ >= win_start else win_start
                    events.append({
                        "title": cur["summary"][:80],
                        "location": cur.get("location", "")[:60],
                        "calendar": calendar_name[:32],
                        "date": disp_dt.date().isoformat(),
                        "start_time": "" if all_day else occ.strftime("%H:%M"),
                        "end_time": "" if all_day else occ_end.strftime("%H:%M"),
                        "all_day": all_day,
                        "is_today": disp_dt.date() == today,
                        "start_ts": int(occ.timestamp()),
                    })
            in_event = False
            cur = {}
            continue
        if not in_event or ":" not in line:
            continue
        head, value = line.split(":", 1)
        parts = head.split(";")
        prop = parts[0].strip().upper()
        params: Dict[str, str] = {}
        for p in parts[1:]:
            if "=" in p:
                pk, pv = p.split("=", 1)
                params[pk.strip().upper()] = pv.strip()

        if prop == "SUMMARY":
            cur["summary"] = _unescape_ics(value)
        elif prop == "LOCATION":
            cur["location"] = _unescape_ics(value)
        elif prop == "STATUS":
            cur["status"] = value.strip().upper()
        elif prop == "RRULE":
            cur["rrule"] = value.strip()
        elif prop == "DTSTART":
            dt, is_all = _parse_ics_dt(value, params, tz)
            if dt:
                cur["start"] = dt
                cur["all_day"] = is_all
        elif prop == "DTEND":
            dt, _ = _parse_ics_dt(value, params, tz)
            if dt:
                cur["end"] = dt
        elif prop == "EXDATE":
            for item in value.split(","):
                dt, _ = _parse_ics_dt(item, params, tz)
                if dt:
                    cur["exdates"].add(dt.date())

    events.sort(key=lambda e: (e["date"], 0 if e["all_day"] else 1, e["start_time"], e["title"]))
    return events


def _normalize_ics_url(url: str, *, validate_url: bool = True) -> str:
    raw = (url or "").strip()
    if raw.lower().startswith("webcal://"):
        raw = "https://" + raw[9:]
    elif raw.lower().startswith("webcals://"):
        raw = "https://" + raw[10:]
    if validate_url:
        return _validate_public_http_url(raw)
    p = urlparse(raw)
    if p.scheme not in ("http", "https") or not p.netloc:
        raise ValueError("日历地址必须以 http://、https:// 或 webcal:// 开头")
    return raw


def _mask_url(url: str) -> str:
    if not url:
        return ""
    p = urlparse(url)
    host = p.netloc or ""
    return f"{p.scheme}://{host}/•••" if host else "•••"


class CalendarService:
    """Manages encrypted ICS calendar feeds and caches upcoming events."""

    def __init__(self, store):
        self.store = store
        self._events: List[Dict[str, Any]] = []
        self._last_sync_ts: int = 0
        self._last_error: str = ""

    def _raw_cfg(self) -> Dict[str, Any]:
        saved = self.store.get_setting("calendar_ics") or {}
        return {
            "enabled": bool(saved.get("enabled", False)),
            "feeds": list(saved.get("feeds") or []),
            "last_sync_ts": int(saved.get("last_sync_ts") or self._last_sync_ts or 0),
            "last_error": str(saved.get("last_error") or self._last_error or ""),
        }

    def get_config(self) -> Dict[str, Any]:
        cfg = self._raw_cfg()
        public_feeds = []
        for f in cfg["feeds"]:
            plain = self.store.decrypt(f.get("url_enc", "")) if f.get("url_enc") else ""
            public_feeds.append({
                "id": f.get("id", ""),
                "name": f.get("name", "日程"),
                "enabled": bool(f.get("enabled", True)),
                "has_url": bool(plain),
                "masked_url": _mask_url(plain),
            })
        return {
            "enabled": cfg["enabled"],
            "feeds": public_feeds,
            "last_sync_ts": cfg["last_sync_ts"],
            "last_error": cfg["last_error"],
            "events": self.get_upcoming(days=7),
        }

    def update_config(self, body: Dict[str, Any], *, validate_urls: bool = True) -> Dict[str, Any]:
        cfg = self._raw_cfg()
        if "enabled" in body:
            cfg["enabled"] = bool(body["enabled"])
        if "feeds" in body:
            raw_feeds = body["feeds"]
            if not isinstance(raw_feeds, list) or len(raw_feeds) > MAX_CALENDARS:
                raise ValueError(f"日历订阅不能超过 {MAX_CALENDARS} 个")
            existing_by_id = {f.get("id"): f for f in cfg["feeds"] if f.get("id")}
            cleaned = []
            for item in raw_feeds:
                if not isinstance(item, dict):
                    continue
                fid = str(item.get("id") or "").strip()
                new_url = str(item.get("url") or "").strip()
                if new_url:
                    norm = _normalize_ics_url(new_url, validate_url=validate_urls)
                    url_enc = self.store.encrypt(norm)
                    if not fid:
                        fid = hashlib.sha256(norm.encode("utf-8")).hexdigest()[:12]
                elif fid and fid in existing_by_id:
                    url_enc = existing_by_id[fid].get("url_enc", "")
                else:
                    continue
                if not url_enc:
                    continue
                name = str(item.get("name") or "").strip()[:32] or "家庭日历"
                cleaned.append({
                    "id": fid,
                    "name": name,
                    "enabled": bool(item.get("enabled", True)),
                    "url_enc": url_enc,
                })
            cfg["feeds"] = cleaned
        self.store.set_setting("calendar_ics", cfg)
        return self.get_config()

    async def _fetch_ics(
        self, url: str, *, transport: Optional[httpx.AsyncBaseTransport] = None, validate_url: bool = True
    ) -> str:
        current = await asyncio.to_thread(_normalize_ics_url, url, validate_url=validate_url)
        kwargs: Dict[str, Any] = {"timeout": 15.0, "follow_redirects": False}
        if transport is not None:
            kwargs["transport"] = transport
        async with httpx.AsyncClient(**kwargs) as client:
            for _ in range(4):
                async with client.stream("GET", current, headers={"User-Agent": "ePaperHub-Calendar/1.0"}) as r:
                    if r.status_code in (301, 302, 303, 307, 308) and r.headers.get("location"):
                        nxt = urljoin(current, r.headers["location"])
                        current = await asyncio.to_thread(_normalize_ics_url, nxt, validate_url=validate_url)
                        continue
                    r.raise_for_status()
                    buf = bytearray()
                    async for chunk in r.aiter_bytes():
                        buf.extend(chunk)
                        if len(buf) > MAX_ICS_BYTES:
                            raise ValueError("ICS 文件超过 2 MB 限制")
                    return buf.decode(r.encoding or "utf-8", errors="replace")
            raise ValueError("ICS 重定向次数过多")

    async def refresh(
        self,
        *,
        force: bool = False,
        transport: Optional[httpx.AsyncBaseTransport] = None,
        validate_urls: bool = True,
        now: Optional[datetime.datetime] = None,
    ) -> Dict[str, Any]:
        cfg = self._raw_cfg()
        if not force and not cfg["enabled"]:
            return {"ok": True, "skipped": True, "events": []}
        active = [f for f in cfg["feeds"] if f.get("enabled", True) and f.get("url_enc")]
        if not active:
            self._events = []
            return {"ok": True, "events": [], "count": 0}

        collected: List[Dict[str, Any]] = []
        errors: List[str] = []
        for f in active:
            plain = self.store.decrypt(f["url_enc"])
            if not plain:
                continue
            try:
                raw = await self._fetch_ics(plain, transport=transport, validate_url=validate_urls)
                collected.extend(parse_ics_events(raw, calendar_name=f.get("name", "日程"), now=now, days=14))
            except Exception as exc:
                errors.append(f"{f.get('name', '日历')}: {exc}")

        collected.sort(key=lambda e: (e["date"], 0 if e["all_day"] else 1, e["start_time"], e["title"]))
        self._events = collected[:100]
        self._last_sync_ts = int(time.time())
        self._last_error = "; ".join(errors[:2])
        cfg["last_sync_ts"] = self._last_sync_ts
        cfg["last_error"] = self._last_error
        self.store.set_setting("calendar_ics", cfg)
        return {
            "ok": len(errors) < len(active) or len(collected) > 0,
            "count": len(self._events),
            "events": self.get_upcoming(days=7, now=now),
            "errors": errors,
        }

    def get_upcoming(self, days: int = 7, now: Optional[datetime.datetime] = None) -> List[Dict[str, Any]]:
        if not self._events:
            return []
        ref = (now or datetime.datetime.now(BEIJING_TZ)).astimezone(BEIJING_TZ).date()
        end_date = (ref + datetime.timedelta(days=max(1, min(int(days), 30)))).isoformat()
        start_date = ref.isoformat()
        out = []
        for ev in self._events:
            d = ev.get("date", "")
            if start_date <= d < end_date:
                item = dict(ev)
                item["is_today"] = d == start_date
                out.append(item)
        return out
