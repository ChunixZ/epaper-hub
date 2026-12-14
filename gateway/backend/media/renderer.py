"""Universal multi-resolution screen renderer for e-Paper, LCD, Kindle & Web Kiosk displays."""

import datetime
import io
from pathlib import Path
from typing import Any, Dict, List, Optional

from PIL import Image, ImageDraw, ImageFont

FONT_CANDIDATES = [
    "/Library/Fonts/Arial Unicode.ttf",
    "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
]


def _load_font(size: int, store=None) -> ImageFont.FreeTypeFont:
    # Prefer user-uploaded font if any, else system CJK font
    if store is not None:
        for p in sorted((store.data_dir / "fonts").glob("*/*.ttf")) + sorted((store.data_dir / "fonts").glob("*/*.otf")):
            try:
                return ImageFont.truetype(str(p), size)
            except Exception:
                pass
    for fp in FONT_CANDIDATES:
        if Path(fp).exists():
            try:
                return ImageFont.truetype(fp, size)
            except Exception:
                pass
    return ImageFont.load_default()


def render_screen_png(
    snapshot: Dict[str, Any],
    width: int = 400,
    height: int = 300,
    mode: str = "summary",
    theme: str = "light",
    one_bit: bool = False,
    lang: str = "zh",
    topbar: bool = True,
    store=None,
) -> bytes:
    """Render a crisp dashboard image at arbitrary resolution (128..1920)."""
    w = max(128, min(1920, int(width)))
    h = max(128, min(1920, int(height)))
    dark = theme == "dark"
    bg = (15, 23, 42) if (dark and not one_bit) else ((0, 0, 0) if dark else (255, 255, 255))
    fg = (248, 250, 252) if (dark and not one_bit) else ((255, 255, 255) if dark else (15, 23, 42))
    muted = (148, 163, 184) if (dark and not one_bit) else fg
    accent_bg = fg
    accent_fg = bg

    img = Image.new("RGB", (w, h), bg)
    draw = ImageDraw.Draw(img)

    # Local time (UTC+8 default)
    now = datetime.datetime.now(datetime.timezone(datetime.timedelta(hours=8)))
    weekdays = ["周一", "周二", "周三", "周四", "周五", "周六", "周日"] if lang == "zh" else ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"]
    hhmm = now.strftime("%H:%M")
    date_s = f"{now.strftime('%m/%d')} {weekdays[now.weekday()]}"

    tel = snapshot.get("telemetry") or {}
    weather = snapshot.get("weather") or {}
    hosts: List[Dict[str, Any]] = snapshot.get("hosts") or []
    mijia: List[Dict[str, Any]] = snapshot.get("mijia") or []
    ai = snapshot.get("ai_usage") or {}

    pad = max(8, w // 36)
    bar_h = max(24, min(42, h // 9)) if topbar else 0
    f_bar = _load_font(max(12, (bar_h or 24) - 10), store)
    f_sec = _load_font(max(13, min(22, h // 16)), store)
    f_sm = _load_font(max(11, min(18, h // 20)), store)

    # Optional persistent status bar (with graphical battery icon + %)
    if topbar:
        draw.rectangle((0, 0, w, bar_h), fill=accent_bg)
        w_short = f"{weather.get('city', '')} {weather.get('weather_text', '')} {weather.get('temp_c', '--')}°C" if weather.get("ok") else ("未获取天气" if lang == "zh" else "No Weather")
        bat_pct = tel.get("bat_pct")
        bat_s = f"{bat_pct}%" if bat_pct is not None else "ONLINE"
        ty = max(2, (bar_h - (f_bar.size if hasattr(f_bar, 'size') else 12)) // 2)
        draw.text((pad, ty), f"{hhmm}  {date_s}  {w_short}", fill=accent_fg, font=f_bar)
        bw = draw.textlength(bat_s, font=f_bar)
        bx = w - bw - pad
        draw.text((bx, ty), bat_s, fill=accent_fg, font=f_bar)
        if bat_pct is not None:
            bh = max(10, bar_h - 10)
            bw_ic = int(bh * 1.7)
            ix = int(bx - bw_ic - 8)
            iy = (bar_h - bh) // 2
            draw.rectangle((ix, iy, ix + bw_ic, iy + bh), outline=accent_fg, width=2)
            draw.rectangle((ix + bw_ic + 1, iy + bh // 4, ix + bw_ic + 3, iy + (bh * 3) // 4), fill=accent_fg)
            fill_w = max(1, int((bw_ic - 4) * min(100, max(0, int(bat_pct))) / 100))
            draw.rectangle((ix + 2, iy + 2, ix + 2 + fill_w, iy + bh - 2), fill=accent_fg)

    y = bar_h + pad

    if mode in ("clock", "summary"):
        # Big clock block
        clk_sz = max(36, min(110, int(min(w * 0.24, h * 0.26))))
        f_clk = _load_font(clk_sz, store)
        cw = draw.textlength(hhmm, font=f_clk)
        draw.text(((w - cw) / 2, y), hhmm, fill=fg, font=f_clk)
        y += clk_sz + pad

        # Indoor / Outdoor split
        draw.line((pad, y, w - pad, y), fill=fg, width=2)
        y += pad // 2
        in_t = f"{tel['temp_c']}°C" if tel.get("temp_c") is not None else "--°C"
        in_h = f"{tel['hum_pct']}%" if tel.get("hum_pct") is not None else "--%"
        out_t = f"{weather['temp_c']}°C" if weather.get("ok") else "--°C"
        out_rng = f"{weather.get('temp_min', '--')}~{weather.get('temp_max', '--')}°" if weather.get("ok") else "--"
        draw.text((pad, y), f"室内 {in_t}  湿度 {in_h}", fill=fg, font=f_sec)
        right_str = f"室外 {out_t} ({out_rng})"
        rw = draw.textlength(right_str, font=f_sec)
        if w >= 320:
            draw.text((w - rw - pad, y), right_str, fill=fg, font=f_sec)
            y += (f_sec.size if hasattr(f_sec, "size") else 16) + pad
        else:
            y += (f_sec.size if hasattr(f_sec, "size") else 16) + 4
            draw.text((pad, y), right_str, fill=fg, font=f_sec)
            y += (f_sec.size if hasattr(f_sec, "size") else 16) + pad

    if mode in ("lan", "summary") and y < h - 36:
        draw.line((pad, y, w - pad, y), fill=fg, width=2)
        y += pad // 2
        draw.text((pad, y), f"局域网主机 ({len(hosts)})  ·  GPT今日 ${ai.get('today_usd', 0):.2f}", fill=muted, font=f_sm)
        y += (f_sm.size if hasattr(f_sm, "size") else 14) + 6
        row_h = max(20, (f_sm.size if hasattr(f_sm, "size") else 14) + 8)
        for host in hosts[:4]:
            if y + row_h > h - pad:
                break
            name = host.get("name", "Host")
            cpu = host.get("cpu_pct", 0)
            mem = host.get("mem_pct", 0)
            tmp = host.get("temp_c")
            t_str = f"{tmp:.0f}°C" if isinstance(tmp, (int, float)) else "--"
            line = f"{name[:12]}   CPU {cpu:.0f}%  MEM {mem:.0f}%  {t_str}"
            draw.text((pad, y), line, fill=fg, font=f_sm)
            y += row_h

    if mode == "mijia":
        draw.text((pad, y), f"小米米家设备 ({len(mijia)})", fill=muted, font=f_sec)
        y += (f_sec.size if hasattr(f_sec, "size") else 18) + pad
        row_h = max(28, (f_sec.size if hasattr(f_sec, "size") else 18) + 12)
        for d in mijia[:6]:
            if y + row_h > h - pad:
                break
            st_lbl = "[开]" if d.get("on") else "[关]"
            draw.text((pad, y), f"{st_lbl} {d.get('name', '')}  {d.get('summary', '')}", fill=fg, font=f_sec)
            y += row_h

    out = io.BytesIO()
    if one_bit:
        img = img.convert("L").convert("1")
    img.save(out, format="PNG")
    return out.getvalue()
