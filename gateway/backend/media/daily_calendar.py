"""Daily Tear-Off Chinese Lunar Calendar Cover Generator (200x200 1-bit e-paper)."""

import datetime
import hashlib
import json
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

from PIL import Image, ImageDraw, ImageFont

# Standard 1900-2100 Chinese Lunar Calendar bit-packed table (201 years)
# Bits 0..3: leap month (0=none); Bits 4..15: 12 months (1=30d, 0=29d); Bit 16: leap month days (1=30d, 0=29d)
LUNAR_INFO = [
    0x04BD8, 0x04AE0, 0x0A570, 0x054D5, 0x0D260, 0x0D950, 0x16554, 0x056A0, 0x09AD0, 0x055D2,
    0x04AE0, 0x0A5B6, 0x0A4D0, 0x0D250, 0x1D255, 0x0B540, 0x0D6A0, 0x0ADA2, 0x095B0, 0x14977,
    0x04970, 0x0A4B0, 0x0B4B5, 0x06A50, 0x06D40, 0x1AB54, 0x02B60, 0x09570, 0x052F2, 0x04970,
    0x06566, 0x0D4A0, 0x0EA50, 0x06E95, 0x05AD0, 0x02B60, 0x186E3, 0x092E0, 0x1C8D7, 0x0C950,
    0x0D4A0, 0x1D8A6, 0x0B550, 0x056A0, 0x1A5B4, 0x025D0, 0x092D0, 0x0D2B2, 0x0A950, 0x0B557,
    0x06CA0, 0x0B550, 0x15355, 0x04DA0, 0x0A5B0, 0x14573, 0x052B0, 0x0A9A8, 0x0E950, 0x06AA0,
    0x0AEA6, 0x0AB50, 0x04B60, 0x0AAE4, 0x0A570, 0x05260, 0x0F263, 0x0D950, 0x05B57, 0x056A0,
    0x096D0, 0x04DD5, 0x04AD0, 0x0A4D0, 0x0D4D4, 0x0D250, 0x0D558, 0x0B540, 0x0B6A0, 0x195A6,
    0x095B0, 0x049B0, 0x0A974, 0x0A4B0, 0x0B27A, 0x06A50, 0x06D40, 0x0AF46, 0x0AB60, 0x09570,
    0x04AF5, 0x04970, 0x064B0, 0x074A3, 0x0EA50, 0x06B58, 0x055C0, 0x0AB60, 0x096D5, 0x092E0,
    0x0C960, 0x0D954, 0x0D4A0, 0x0DA50, 0x07552, 0x056A0, 0x0ABB7, 0x025D0, 0x092D0, 0x0CAB5,
    0x0A950, 0x0B4A0, 0x0BAA4, 0x0AD50, 0x055D9, 0x04BA0, 0x0A5B0, 0x15176, 0x052B0, 0x0A930,
    0x07954, 0x06AA0, 0x0AD50, 0x05B52, 0x04B60, 0x0A6E6, 0x0A4E0, 0x0D260, 0x0EA65, 0x0D530,
    0x05AA0, 0x076A3, 0x096D0, 0x04AFB, 0x04AD0, 0x0A4D0, 0x1D0B6, 0x0D250, 0x0D520, 0x0DD45,
    0x0B5A0, 0x056D0, 0x055B2, 0x049B0, 0x0A577, 0x0A4B0, 0x0AA50, 0x1B255, 0x06D20, 0x0ADA0,
    0x14B63, 0x09370, 0x049F8, 0x04970, 0x064B0, 0x168A6, 0x0EA50, 0x06B20, 0x1A6C4, 0x0AAE0,
    0x0A2E0, 0x0D2E3, 0x0C960, 0x0D557, 0x0D4A0, 0x0DA50, 0x05D55, 0x056A0, 0x0A6D0, 0x055D4,
    0x052D0, 0x0A9B8, 0x0A950, 0x0B4A0, 0x0B6A6, 0x0AD50, 0x055A0, 0x0ABA4, 0x0A5B0, 0x052B0,
    0x0B273, 0x06930, 0x07337, 0x06AA0, 0x0AD50, 0x14B55, 0x04B60, 0x0A570, 0x054E4, 0x0D160,
    0x0E968, 0x0D520, 0x0DAA0, 0x16AA6, 0x056D0, 0x04AE0, 0x0A9D4, 0x0A2D0, 0x0D150, 0x0F252,
    0x0D520,
]

GAN = "甲乙丙丁戊己庚辛壬癸"
ZHI = "子丑寅卯辰巳午未申酉戌亥"
ZODIAC = "鼠牛虎兔龙蛇马羊猴鸡狗猪"
LUNAR_MONTHS = ["正", "二", "三", "四", "五", "六", "七", "八", "九", "十", "冬", "腊"]
LUNAR_DAYS = [
    "初一", "初二", "初三", "初四", "初五", "初六", "初七", "初八", "初九", "初十",
    "十一", "十二", "十三", "十四", "十五", "十六", "十七", "十八", "十九", "二十",
    "廿一", "廿二", "廿三", "廿四", "廿五", "廿六", "廿七", "廿八", "廿九", "三十",
]
WEEKDAYS_ZH = ["星期一", "星期二", "星期三", "星期四", "星期五", "星期六", "星期日"]

# Approximate 24 solar term dates (accurate within ±1 day)
SOLAR_TERMS = {
    (1, 5): "小寒", (1, 20): "大寒", (2, 4): "立春", (2, 19): "雨水",
    (3, 5): "惊蛰", (3, 20): "春分", (4, 4): "清明", (4, 20): "谷雨",
    (5, 5): "立夏", (5, 21): "小满", (6, 5): "芒种", (6, 21): "夏至",
    (7, 7): "小暑", (7, 22): "大暑", (8, 7): "立秋", (8, 23): "处暑",
    (9, 7): "白露", (9, 23): "秋分", (10, 8): "寒露", (10, 23): "霜降",
    (11, 7): "立冬", (11, 22): "小雪", (12, 7): "大雪", (12, 21): "冬至",
}

GOOD_LIST = [
    "专注编码 · 早睡", "阅读半小时 · 喝茶", "整理桌面 · 复盘", "散步透气 · 听歌",
    "攻克难题 · 记笔记", "背二十个新词", "备份数据 · 断舍离", "喝杯咖啡 · 写文档",
    "保持好奇 · 慢思考", "早起运动 · 晒太阳", "深度工作 · 少刷屏", "给老友发个消息",
]
AVOID_LIST = [
    "熬夜刷手机", "久坐不喝水", "盲目重构代码", "空腹猛灌冰美式",
    "过度焦虑内耗", "边吃饭边看屏幕", "临时抱佛脚", "忘记保存进度",
]
QUOTES = [
    "日拱一卒，功不唐捐",
    "Keep it simple, make it last.",
    "凡事预则立，不预则废",
    "Stay hungry, stay foolish.",
    "静以修身，俭以养德",
    "Less is more.",
    "行百里者半九十",
    "Done is better than perfect.",
    "知行合一，止于至善",
    "Focus on what truly matters.",
    "山高路远，止不住行者征程",
    "Simplicity is the ultimate sophistication.",
]


def _leap_month(year: int) -> int:
    return LUNAR_INFO[year - 1900] & 0xF


def _leap_days(year: int) -> int:
    if _leap_month(year):
        return 30 if (LUNAR_INFO[year - 1900] & 0x10000) else 29
    return 0


def _month_days(year: int, month: int) -> int:
    return 30 if (LUNAR_INFO[year - 1900] & (0x10000 >> month)) else 29


def _year_days(year: int) -> int:
    total = 348
    info = LUNAR_INFO[year - 1900]
    bit = 0x8000
    while bit > 0x8:
        if info & bit:
            total += 1
        bit >>= 1
    return total + _leap_days(year)


def solar_to_lunar(dt: datetime.date) -> Dict[str, Any]:
    base = datetime.date(1900, 1, 31)
    offset = (dt - base).days
    if offset < 0:
        offset = 0
    year = 1900
    while year < 2100 and offset > 0:
        yd = _year_days(year)
        if offset < yd:
            break
        offset -= yd
        year += 1

    leap = _leap_month(year)
    # Walk each regular month once, followed by its optional leap month.
    # Offset zero belongs to the new month, including the first leap day.
    is_leap = False
    for month in range(1, 13):
        regular_days = _month_days(year, month)
        if offset < regular_days:
            break
        offset -= regular_days
        if month == leap:
            extra_days = _leap_days(year)
            if offset < extra_days:
                is_leap = True
                break
            offset -= extra_days
    day = offset + 1
    gz = GAN[(year - 4) % 10] + ZHI[(year - 4) % 12]
    zodiac = ZODIAC[(year - 4) % 12]
    m_name = ("闰" if is_leap else "") + LUNAR_MONTHS[(month - 1) % 12] + "月"
    d_name = LUNAR_DAYS[max(0, min(29, day - 1))]
    term = SOLAR_TERMS.get((dt.month, dt.day), "")
    return {
        "lunar_year": year,
        "ganzhi": gz,
        "zodiac": zodiac,
        "lunar_month": m_name,
        "lunar_day": d_name,
        "solar_term": term,
        "lunar_text": f"农历{m_name}{d_name}",
    }


def _pick_font(size: int) -> ImageFont.FreeTypeFont:
    candidates = [
        "/data/fonts/lxgw-neoxihei.ttf",
        "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/System/Library/Fonts/PingFang.ttc",
    ]
    for p in candidates:
        if Path(p).exists():
            try:
                return ImageFont.truetype(p, size)
            except Exception:
                continue
    return ImageFont.load_default()


def _pack_1bit_epimg(img_1bit: Image.Image) -> bytes:
    # Waveshare 200x200 1-bit EPD: bit=1 white, bit=0 black, MSB first, 25 bytes/row
    bw = img_1bit.convert("1")
    pix = bw.load()
    out = bytearray(5000)
    for y in range(200):
        for x in range(200):
            if pix[x, y] != 0:
                out[y * 25 + (x >> 3)] |= (0x80 >> (x & 7))
    return bytes(out)


def render_daily_calendar_image(dt: datetime.date) -> Tuple[Image.Image, Dict[str, Any]]:
    lunar = solar_to_lunar(dt)
    seed = int(hashlib.md5(dt.isoformat().encode()).hexdigest()[:8], 16)
    good = GOOD_LIST[seed % len(GOOD_LIST)]
    avoid = AVOID_LIST[(seed // 7) % len(AVOID_LIST)]
    quote = QUOTES[(seed // 13) % len(QUOTES)]
    wd_str = WEEKDAYS_ZH[dt.weekday()]

    img = Image.new("L", (200, 200), 255)
    draw = ImageDraw.Draw(img)

    f_hdr = _pick_font(14)
    f_big = _pick_font(76)
    f_mid = _pick_font(14)
    f_sm = _pick_font(12)

    # 1. Crisp tear-off calendar top bar (solid black, 30px) + twin binder rings
    draw.rectangle((0, 0, 199, 30), fill=0)
    draw.ellipse((14, 7, 22, 15), fill=255)
    draw.ellipse((177, 7, 185, 15), fill=255)
    hdr_txt = f"{dt.year}.{dt.month:02d}  {wd_str}"
    hb = draw.textbbox((0, 0), hdr_txt, font=f_hdr)
    draw.text(((200 - (hb[2] - hb[0])) // 2, 7), hdr_txt, fill=255, font=f_hdr)

    # 2. Giant center solar day number
    day_txt = f"{dt.day:02d}"
    db = draw.textbbox((0, 0), day_txt, font=f_big)
    dw, dh = db[2] - db[0], db[3] - db[1]
    draw.text(((200 - dw) // 2 - db[0], 34 + (78 - dh) // 2 - db[1]), day_txt, fill=0, font=f_big)

    # 3. Lunar date + Ganzhi + optional Solar Term badge
    lunar_line = f"{lunar['lunar_text']} · {lunar['ganzhi']}{lunar['zodiac']}年"
    if lunar["solar_term"]:
        lunar_line = f"{lunar['lunar_text']} · [{lunar['solar_term']}]"
    lb = draw.textbbox((0, 0), lunar_line, font=f_mid)
    draw.text(((200 - (lb[2] - lb[0])) // 2, 118), lunar_line, fill=0, font=f_mid)

    # 4. Crisp divider + Almanac 宜/忌 + daily quote
    draw.rectangle((10, 140, 189, 141), fill=0)

    # 宜 pill + text
    draw.rectangle((10, 147, 26, 163), fill=0)
    draw.text((12, 148), "宜", fill=255, font=f_sm)
    draw.text((31, 148), good, fill=0, font=f_sm)

    # 忌 outline + text
    draw.rectangle((10, 167, 26, 183), outline=0, width=1)
    draw.text((12, 168), "忌", fill=0, font=f_sm)
    draw.text((31, 168), avoid, fill=0, font=f_sm)

    # Footer micro-quote or clean frame border
    draw.rectangle((0, 0, 199, 199), outline=0, width=2)

    # Threshold cleanly to pure 1-bit B&W (razor sharp text on e-paper, zero fuzzy halo)
    bw = img.point(lambda p: 255 if p > 150 else 0, mode="1")
    meta = {
        "date": dt.isoformat(),
        "weekday": wd_str,
        **lunar,
        "good": good,
        "avoid": avoid,
        "quote": quote,
    }
    return bw, meta


def ensure_daily_calendar(store, force: bool = False) -> Dict[str, Any]:
    tz = datetime.timezone(datetime.timedelta(hours=8))
    today = datetime.datetime.now(tz).date()
    pdir = store.data_dir / "photos"
    pdir.mkdir(parents=True, exist_ok=True)
    epimg_path = pdir / "daily_calendar.epimg"
    png_path = pdir / "daily_calendar.png"
    meta_path = pdir / "daily_calendar.json"

    if not force and meta_path.exists() and epimg_path.exists() and png_path.exists():
        try:
            cached = json.loads(meta_path.read_text(encoding="utf-8"))
            if cached.get("date") == today.isoformat():
                return cached
        except Exception:
            pass

    bw, meta = render_daily_calendar_image(today)
    ep_bytes = _pack_1bit_epimg(bw)
    tmp_ep = epimg_path.with_suffix(".epimg.tmp")
    tmp_ep.write_bytes(ep_bytes)
    tmp_ep.replace(epimg_path)
    tmp_png = png_path.with_suffix(".png.tmp")
    bw.convert("L").save(tmp_png, format="PNG")
    tmp_png.replace(png_path)
    meta["size_bytes"] = len(ep_bytes)
    tmp_meta = meta_path.with_suffix(".json.tmp")
    tmp_meta.write_text(json.dumps(meta, ensure_ascii=False, indent=2), encoding="utf-8")
    tmp_meta.replace(meta_path)
    return meta


def generate_morning_brief(store, weather: Optional[Dict[str, Any]] = None, hosts: Optional[List[Dict[str, Any]]] = None) -> Dict[str, Any]:
    """Generate a crisp 200x200 1-bit daily morning briefing card (Weather + Lunar + Indoor + LAN Health)."""
    tz = datetime.timezone(datetime.timedelta(hours=8))
    today = datetime.datetime.now(tz).date()
    lunar = solar_to_lunar(today)
    wd = WEEKDAYS_ZH[today.weekday()]
    tele = store.get_latest_telemetry() or {}

    img = Image.new("L", (200, 200), 255)
    draw = ImageDraw.Draw(img)
    f_hdr = _pick_font(14)
    f_big = _pick_font(22)
    f_md = _pick_font(13)
    f_sm = _pick_font(12)

    draw.rectangle((0, 0, 199, 26), fill=0)
    draw.text((8, 5), f"早报 {today.month:02d}/{today.day:02d} {wd}", fill=255, font=f_hdr)
    draw.text((132, 6), lunar["lunar_text"][-4:], fill=255, font=f_sm)

    # Outdoor Weather block
    w = weather or {}
    city = str(w.get("city") or "本地")
    wtxt = str(w.get("weather_text") or "晴")
    wt = w.get("temp_c")
    wmin, wmax = w.get("temp_min"), w.get("temp_max")
    wt_line = f"{city} {wtxt} {wt:.0f}°" if isinstance(wt, (int, float)) else f"{city} {wtxt}"
    draw.text((8, 34), wt_line, fill=0, font=f_big)
    if isinstance(wmin, (int, float)) and isinstance(wmax, (int, float)):
        draw.text((8, 62), f"气温 {wmin:.0f}° ~ {wmax:.0f}°", fill=0, font=f_md)
    if tele.get("temp_c") is not None:
        in_t = float(tele["temp_c"])
        in_h = float(tele.get("hum_pct") or 0)
        draw.text((8, 82), f"室内 {in_t:.1f}°C · 湿度 {in_h:.0f}%", fill=0, font=f_md)

    draw.rectangle((8, 104, 191, 105), fill=0)

    # LAN Hosts health summary
    hs = hosts or []
    online_n = sum(1 for h in hs if h.get("online"))
    alerts = [str(h.get("name", "")) for h in hs if not h.get("online") or h.get("alerts")]
    draw.text((8, 112), f"局域网主机: {online_n}/{len(hs)} 在线", fill=0, font=f_md)
    if alerts:
        draw.rectangle((8, 132, 191, 152), fill=0)
        draw.text((12, 135), ("告警: " + ",".join(alerts))[:14], fill=255, font=f_sm)
    else:
        draw.text((8, 134), "所有服务器与容器运行正常", fill=0, font=f_sm)

    draw.rectangle((8, 158, 191, 159), fill=0)
    seed = int(hashlib.md5(today.isoformat().encode()).hexdigest()[:8], 16)
    draw.text((8, 166), f"宜 {GOOD_LIST[seed % len(GOOD_LIST)]}", fill=0, font=f_sm)
    draw.text((8, 182), QUOTES[(seed // 13) % len(QUOTES)][:15], fill=0, font=f_sm)
    draw.rectangle((0, 0, 199, 199), outline=0, width=2)

    bw = img.point(lambda p: 255 if p > 150 else 0, mode="1")
    ep_bytes = _pack_1bit_epimg(bw)
    pdir = store.data_dir / "photos"
    pdir.mkdir(parents=True, exist_ok=True)
    ep_p = pdir / "morning_brief.epimg"
    png_p = pdir / "morning_brief.png"
    tmp_ep = ep_p.with_suffix(".epimg.tmp")
    tmp_ep.write_bytes(ep_bytes)
    tmp_ep.replace(ep_p)
    tmp_png = png_p.with_suffix(".png.tmp")
    bw.convert("L").save(tmp_png, format="PNG")
    tmp_png.replace(png_p)
    return {"ok": True, "date": today.isoformat(), "size_bytes": len(ep_bytes), "preview_url": "/api/admin/daily/brief.png"}
