import { useEffect, useRef, useState } from "react";
import { api, apiJson, toast } from "./api";

const DEFAULT_MODES = [
  { id: "clock", name: "时钟天气", enabled: true },
  { id: "dashboard", name: "状态监控", enabled: true },
  { id: "voice", name: "语音助手", enabled: true },
  { id: "book", name: "电子书", enabled: true },
  { id: "vocab", name: "背单词", enabled: true },
  { id: "photo", name: "电子相框", enabled: true },
  { id: "settings", name: "系统设置", enabled: true, locked: true },
];

export default function Modes({ overview, onChanged }) {
  const [cityQuery, setCityQuery] = useState("");
  const [cityResults, setCityResults] = useState(null);
  const [weather, setWeather] = useState({ city: "上海", timezone: "Asia/Shanghai", lat: 31.2304, lon: 121.4737 });
  const [refresh, setRefresh] = useState({
    clock_interval_min: 1,
    full_refresh_every: 30,
    sync_interval_min: 30,
    night_interval_min: 15,
    night_saver_enabled: true,
  });
  const [display, setDisplay] = useState({
    lang: "zh",
    dark_mode: false,
    rotation: 0,
    book_font_size: 20,
    sleep_sec: 10,
    volume: 70,
    topbar_on: true,
    led_en: true,
  });
  const [modes, setModes] = useState(DEFAULT_MODES);
  const [dragIdx, setDragIdx] = useState(-1);
  const [busy, setBusy] = useState(false);
  const hydrated = useRef(false);

  useEffect(() => {
    if (!overview || hydrated.current) return;
    hydrated.current = true;
    const w = overview.settings?.weather || {};
    const r = overview.settings?.refresh || {};
    const d = overview.settings?.display || {};
    const m = overview.settings?.modes;
    setWeather({
      city: w.city || "上海",
      timezone: w.timezone || "Asia/Shanghai",
      lat: w.lat ?? 31.2304,
      lon: w.lon ?? 121.4737,
    });
    setRefresh({
      clock_interval_min: r.clock_interval_min ?? 1,
      full_refresh_every: r.full_refresh_every ?? 30,
      sync_interval_min: r.sync_interval_min ?? 30,
      night_interval_min: r.night_interval_min ?? 15,
      night_saver_enabled: r.night_saver_enabled !== false,
    });
    setDisplay({
      lang: d.lang || "zh",
      dark_mode: !!d.dark_mode,
      rotation: Number(d.rotation ?? 0),
      book_font_size: Number(d.book_font_size ?? 20),
      sleep_sec: Number(d.sleep_sec ?? 10),
      volume: Number(d.volume ?? 70),
      topbar_on: d.topbar_on !== false,
      led_en: d.led_en !== false,
    });
    if (Array.isArray(m) && m.length) setModes(m.map((item) => ({ ...item })));
  }, [overview]);

  async function searchCity() {
    const q = cityQuery.trim();
    if (!q) return;
    try {
      const res = await api("/api/admin/weather/search?q=" + encodeURIComponent(q));
      setCityResults(res.results || []);
    } catch (err) {
      toast("搜索失败: " + err.message);
    }
  }

  function pickCity(c) {
    setWeather({ city: c.name, lat: c.lat, lon: c.lon, timezone: c.timezone });
    toast(`已选中 ${c.name}`);
  }

  async function saveWeatherAndRefresh(e) {
    e.preventDefault();
    setBusy(true);
    try {
      await apiJson("/api/admin/settings/weather", "PUT", {
        value: {
          city: weather.city,
          lat: Number(weather.lat),
          lon: Number(weather.lon),
          timezone: weather.timezone,
        },
      });
      await apiJson("/api/admin/settings/refresh", "PUT", {
        value: {
          clock_interval_min: Number(refresh.clock_interval_min),
          full_refresh_every: Number(refresh.full_refresh_every),
          sync_interval_min: Number(refresh.sync_interval_min),
          night_saver_enabled: !!refresh.night_saver_enabled,
          night_start_hour: 0,
          night_end_hour: 7,
          night_interval_min: Number(refresh.night_interval_min),
        },
      });
      toast("天气与刷新策略已保存");
      onChanged?.();
    } catch (err) {
      toast("保存失败: " + err.message);
    } finally {
      setBusy(false);
    }
  }

  async function saveDisplayPrefs(e) {
    e.preventDefault();
    setBusy(true);
    try {
      const cur = overview?.settings?.display || {};
      await apiJson("/api/admin/settings/display", "PUT", {
        value: {
          ...cur,
          lang: display.lang,
          dark_mode: !!display.dark_mode,
          rotation: Number(display.rotation),
          book_font_size: Number(display.book_font_size),
          sleep_sec: Number(display.sleep_sec),
          volume: Number(display.volume),
          topbar_on: !!display.topbar_on,
          led_en: !!display.led_en,
        },
      });
      toast("v3 屏幕显示偏好已保存");
      onChanged?.();
    } catch (err) {
      toast("保存失败: " + err.message);
    } finally {
      setBusy(false);
    }
  }

  function moveMode(idx, delta) {
    const next = idx + delta;
    if (next < 0 || next >= modes.length) return;
    setModes((arr) => {
      const copy = [...arr];
      [copy[idx], copy[next]] = [copy[next], copy[idx]];
      return copy;
    });
  }

  function dropMode(targetIdx) {
    if (dragIdx < 0 || dragIdx === targetIdx || dragIdx >= modes.length) return;
    setModes((arr) => {
      const copy = [...arr];
      const [moved] = copy.splice(dragIdx, 1);
      copy.splice(targetIdx, 0, moved);
      return copy;
    });
    setDragIdx(-1);
  }

  async function saveModes() {
    setBusy(true);
    try {
      const next = modes.map((m) => ({ ...m, enabled: m.locked ? true : !!m.enabled }));
      await apiJson("/api/admin/settings/modes", "PUT", { value: next });
      toast("模式编排与顺序已保存（设备点「同步资源」即生效）");
      onChanged?.();
    } catch (err) {
      toast("保存失败: " + err.message);
    } finally {
      setBusy(false);
    }
  }

  return (
    <div className="stack">
      <div className="card">
        <h3>免费天气源（Open-Meteo）与刷新省电策略</h3>
        <div className="btn-group">
          <input
            value={cityQuery}
            placeholder="搜索城市名（如：上海 / 北京 / 深圳）"
            style={{ flex: 1 }}
            onChange={(e) => setCityQuery(e.target.value)}
            onKeyDown={(e) => {
              if (e.key === "Enter") searchCity();
            }}
          />
          <button type="button" className="btn" onClick={searchCity}>
            搜索城市
          </button>
        </div>
        {cityResults && (
          <div className="pill-row" style={{ marginTop: 8 }}>
            {!cityResults.length ? (
              <span className="muted">未找到城市</span>
            ) : (
              cityResults.map((c, i) => (
                <button key={`${c.name}-${i}`} type="button" className="pill" onClick={() => pickCity(c)}>
                  {c.name} ({c.admin1 || c.country || ""})
                </button>
              ))
            )}
          </div>
        )}
        <form className="form-grid" style={{ marginTop: 12 }} onSubmit={saveWeatherAndRefresh}>
          <label>
            城市
            <input value={weather.city} onChange={(e) => setWeather((w) => ({ ...w, city: e.target.value }))} />
          </label>
          <label>
            时区
            <input value={weather.timezone} onChange={(e) => setWeather((w) => ({ ...w, timezone: e.target.value }))} />
          </label>
          <label>
            纬度
            <input
              type="number"
              step="0.0001"
              value={weather.lat}
              onChange={(e) => setWeather((w) => ({ ...w, lat: e.target.value }))}
            />
          </label>
          <label>
            经度
            <input
              type="number"
              step="0.0001"
              value={weather.lon}
              onChange={(e) => setWeather((w) => ({ ...w, lon: e.target.value }))}
            />
          </label>
          <label>
            时钟局刷间隔 (分)
            <input
              type="number"
              value={refresh.clock_interval_min}
              onChange={(e) => setRefresh((r) => ({ ...r, clock_interval_min: e.target.value }))}
            />
          </label>
          <label>
            全刷消残影周期 (次)
            <input
              type="number"
              value={refresh.full_refresh_every}
              onChange={(e) => setRefresh((r) => ({ ...r, full_refresh_every: e.target.value }))}
            />
          </label>
          <label>
            联网同步周期 (分)
            <input
              type="number"
              value={refresh.sync_interval_min}
              onChange={(e) => setRefresh((r) => ({ ...r, sync_interval_min: e.target.value }))}
            />
          </label>
          <label>
            夜间降频间隔 (分)
            <input
              type="number"
              value={refresh.night_interval_min}
              onChange={(e) => setRefresh((r) => ({ ...r, night_interval_min: e.target.value }))}
            />
          </label>
          <div className="span-2 check-row">
            <label className="inline">
              <input
                type="checkbox"
                checked={refresh.night_saver_enabled}
                onChange={(e) => setRefresh((r) => ({ ...r, night_saver_enabled: e.target.checked }))}
              />{" "}
              启用夜间省电（00:00 - 07:00）
            </label>
          </div>
          <div className="span-2">
            <button type="submit" className="btn btn-primary" disabled={busy}>
              保存天气与刷新策略
            </button>
          </div>
        </form>
      </div>

      <div className="card">
        <h3>v3 墨水屏显示与交互偏好（同步下发给设备）</h3>
        <form className="form-grid" onSubmit={saveDisplayPrefs}>
          <label>
            系统语言
            <select value={display.lang} onChange={(e) => setDisplay((d) => ({ ...d, lang: e.target.value }))}>
              <option value="zh">中文（默认）</option>
              <option value="en">English</option>
            </select>
          </label>
          <label>
            屏幕外观（替代无背光亮度调节）
            <select
              value={display.dark_mode ? "1" : "0"}
              onChange={(e) => setDisplay((d) => ({ ...d, dark_mode: e.target.value === "1" }))}
            >
              <option value="0">浅色（白底黑字）</option>
              <option value="1">深色（黑底白字反色）</option>
            </select>
          </label>
          <label>
            屏幕旋转
            <select
              value={String(display.rotation)}
              onChange={(e) => setDisplay((d) => ({ ...d, rotation: Number(e.target.value) }))}
            >
              <option value="0">0°（标准）</option>
              <option value="1">90°</option>
              <option value="2">180°</option>
              <option value="3">270°</option>
            </select>
          </label>
          <label>
            系统字号（全局生效）
            <select
              value={String(display.book_font_size)}
              onChange={(e) => setDisplay((d) => ({ ...d, book_font_size: Number(e.target.value) }))}
            >
              <option value="16">16px（紧凑）</option>
              <option value="20">20px（标准推荐）</option>
              <option value="24">24px（护眼大字）</option>
            </select>
          </label>
          <label>
            自动休眠时长
            <select
              value={String(display.sleep_sec)}
              onChange={(e) => setDisplay((d) => ({ ...d, sleep_sec: Number(e.target.value) }))}
            >
              <option value="10">10 秒</option>
              <option value="30">30 秒</option>
              <option value="60">60 秒</option>
            </select>
          </label>
          <label>
            语音音量
            <select
              value={String(display.volume)}
              onChange={(e) => setDisplay((d) => ({ ...d, volume: Number(e.target.value) }))}
            >
              <option value="0">静音</option>
              <option value="40">40%</option>
              <option value="70">70%</option>
              <option value="100">100%</option>
            </select>
          </label>
          <div className="span-2 check-row">
            <label className="inline">
              <input
                type="checkbox"
                checked={display.topbar_on}
                onChange={(e) => setDisplay((d) => ({ ...d, topbar_on: e.target.checked }))}
              />{" "}
              显示顶部 18px 常驻状态栏（时间 · 日期 · 天气 · 电量）
            </label>
            <label className="inline">
              <input
                type="checkbox"
                checked={display.led_en}
                onChange={(e) => setDisplay((d) => ({ ...d, led_en: e.target.checked }))}
              />{" "}
              启用板载状态指示灯 (GPIO3)
            </label>
          </div>
          <div className="span-2">
            <button type="submit" className="btn btn-primary" disabled={busy}>
              保存 v3 屏幕显示偏好
            </button>
          </div>
        </form>
      </div>

      <div className="card">
        <div className="card-header">
          <h3>7 大模式编排（支持拖拽或 ↑/↓ 自定义排序与开关）</h3>
          <button
            type="button"
            className="btn btn-sm"
            onClick={() => {
              setModes(DEFAULT_MODES.map((m) => ({ ...m })));
              toast("已恢复默认顺序，点击「保存模式编排」生效");
            }}
          >
            恢复默认顺序
          </button>
        </div>
        <div className="muted" style={{ marginBottom: 10, fontSize: 12 }}>
          调整顺序并保存后，在墨水屏「设置 → 同步资源」即可同步新的 PWR 按键切换顺序（系统设置始终保留防误锁）。
        </div>
        <div className="stack">
          {modes.map((m, idx) => (
            <div
              key={m.id}
              className="row-card"
              draggable
              style={{ opacity: dragIdx === idx ? 0.5 : 1 }}
              onDragStart={() => setDragIdx(idx)}
              onDragEnd={() => setDragIdx(-1)}
              onDragOver={(e) => e.preventDefault()}
              onDrop={() => dropMode(idx)}
            >
              <label className="inline" style={{ cursor: "grab" }}>
                <span className="muted" style={{ marginRight: 6 }}>
                  ☰
                </span>
                <input
                  type="checkbox"
                  checked={!!m.enabled}
                  disabled={!!m.locked}
                  onChange={(e) => {
                    if (m.locked) return;
                    const checked = e.target.checked;
                    setModes((arr) => arr.map((item, i) => (i === idx ? { ...item, enabled: checked } : item)));
                  }}
                />
                <strong>
                  {idx + 1}. {m.name}
                </strong>{" "}
                <span className="muted">
                  ({m.id}
                  {m.locked ? " · 必选" : ""})
                </span>
              </label>
              <div className="btn-group" style={{ gap: 4 }}>
                <button type="button" className="btn btn-sm" disabled={idx === 0} onClick={() => moveMode(idx, -1)}>
                  ↑ 上移
                </button>
                <button
                  type="button"
                  className="btn btn-sm"
                  disabled={idx === modes.length - 1}
                  onClick={() => moveMode(idx, 1)}
                >
                  ↓ 下移
                </button>
              </div>
            </div>
          ))}
        </div>
        <button type="button" className="btn btn-primary" style={{ marginTop: 12 }} disabled={busy} onClick={saveModes}>
          保存模式编排
        </button>
      </div>
    </div>
  );
}
