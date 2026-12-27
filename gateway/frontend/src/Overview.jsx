import { useEffect, useState } from "react";
import { api, apiJson, toast } from "./api";
import { date, useData } from "./resources";
import Devices from "./Devices";
import EpdPreview from "./EpdPreview";
import Sparkline, { estimateBatteryLife } from "./Sparkline";

function measure(v, unit) {
  return v == null ? "—" : v + unit;
}

function CalendarCard({ epoch }) {
  const [open, setOpen] = useState(false);
  const [data, reload, error] = useData("/api/admin/calendar", epoch, open);
  const [enabled, setEnabled] = useState(false);
  const [feeds, setFeeds] = useState([]);
  const [newName, setNewName] = useState("");
  const [newUrl, setNewUrl] = useState("");
  const [busy, setBusy] = useState(false);

  useEffect(() => {
    if (!data) return;
    setEnabled(!!data.enabled);
    setFeeds(data.feeds || []);
  }, [data]);

  async function save(nextEnabled = enabled, nextFeeds = feeds) {
    setBusy(true);
    try {
      await apiJson("/api/admin/calendar", "PUT", {
        enabled: nextEnabled,
        feeds: nextFeeds.map((f) => ({ id: f.id, name: f.name, enabled: f.enabled !== false, ...(f.url ? { url: f.url } : {}) })),
      });
      toast("日历订阅配置已保存");
      reload();
    } catch (err) {
      toast("保存失败: " + err.message);
    } finally {
      setBusy(false);
    }
  }

  async function addFeed(e) {
    e.preventDefault();
    const url = newUrl.trim();
    if (!url) return;
    const next = [...feeds, { name: newName.trim() || "家庭日历", url, enabled: true }];
    await save(enabled, next);
    setNewName("");
    setNewUrl("");
  }

  async function refreshNow() {
    setBusy(true);
    try {
      const res = await api("/api/admin/calendar/refresh", { method: "POST", timeoutMs: 30000 });
      toast(`已同步日程（未来 7 天共 ${res.events?.length || 0} 项）`);
      reload();
    } catch (err) {
      toast("同步失败: " + err.message);
    } finally {
      setBusy(false);
    }
  }

  return (
    <details className="card" onToggle={(e) => setOpen(e.currentTarget.open)}>
      <summary>日历订阅（iCal / ICS · 同步至全屏看板与早报）</summary>
      <p className="muted" style={{ marginTop: 8 }}>
        支持 Apple iCloud、Google 日历的只读 <code>.ics</code> / <code>webcal://</code> 订阅链接（Fernet 加密保存），每 30 分钟自动更新。
      </p>
      {error && <p role="alert">{error}</p>}
      {data && (
        <div className="stack">
          <div className="btn-group" style={{ flexWrap: "wrap", alignItems: "center" }}>
            <label className="inline">
              <input type="checkbox" checked={enabled} onChange={(e) => setEnabled(e.target.checked)} /> 启用日历自动同步
            </label>
            <button type="button" className="btn btn-sm btn-primary" disabled={busy} onClick={() => save()}>
              保存设置
            </button>
            <button type="button" className="btn btn-sm" disabled={busy || !feeds.length} onClick={refreshNow}>
              {busy ? "同步中…" : "立即同步日程"}
            </button>
          </div>
          {data.last_sync_ts > 0 && (
            <div className="muted">
              最近同步：{date(data.last_sync_ts)}
              {data.last_error ? ` · 错误：${data.last_error}` : ""}
            </div>
          )}
          <form className="form-grid" onSubmit={addFeed}>
            <label>
              日历名称
              <input value={newName} placeholder="如：家庭 / 工作" onChange={(e) => setNewName(e.target.value)} />
            </label>
            <label className="span-2">
              ICS / Webcal 订阅地址
              <div className="btn-group" style={{ marginTop: 4 }}>
                <input
                  required
                  style={{ flex: 1 }}
                  value={newUrl}
                  placeholder="https://.../*.ics 或 webcal://..."
                  onChange={(e) => setNewUrl(e.target.value)}
                />
                <button type="submit" className="btn" disabled={busy}>
                  + 添加日历
                </button>
              </div>
            </label>
          </form>
          {feeds.map((f, idx) => (
            <div key={f.id || idx} className="row-card">
              <div style={{ minWidth: 0, overflowWrap: "anywhere" }}>
                <label className="inline">
                  <input
                    type="checkbox"
                    checked={f.enabled !== false}
                    onChange={(e) => {
                      const next = feeds.map((item, i) => (i === idx ? { ...item, enabled: e.target.checked } : item));
                      setFeeds(next);
                      save(enabled, next);
                    }}
                  />
                  <strong>{f.name}</strong>
                </label>
                <div className="muted">{f.masked_url || "已加密保存"}</div>
              </div>
              <button
                type="button"
                className="btn btn-sm btn-danger"
                disabled={busy}
                onClick={() => {
                  const next = feeds.filter((_, i) => i !== idx);
                  setFeeds(next);
                  save(enabled, next);
                }}
              >
                删除
              </button>
            </div>
          ))}
          {data.events?.length > 0 && (
            <div>
              <strong>未来 7 天日程（{data.events.length}）</strong>
              <div className="stack" style={{ marginTop: 6 }}>
                {data.events.slice(0, 8).map((ev, i) => (
                  <div key={`${ev.date}-${ev.title}-${i}`} className="muted">
                    <strong>{ev.is_today ? "今日" : ev.date.slice(5)}</strong> {ev.all_day ? "全天" : ev.start_time} · {ev.title}
                    {ev.location ? ` (${ev.location})` : ""}
                  </div>
                ))}
              </div>
            </div>
          )}
        </div>
      )}
    </details>
  );
}

export default function Overview({ epoch, overview: ov }) {
  const [visible, reveal] = useState(false);
  const t = ov?.latest_telemetry;
  const w = ov?.weather;
  const c = ov?.counts;
  const a = ov?.ai_usage;
  const hist = ov?.telemetry_24h || [];
  const calEvents = ov?.calendar_events || [];
  const batEst = estimateBatteryLife(hist);
  const stats = [
    ["室内温度", measure(t?.temp_c, " °C")],
    ["相对湿度", measure(t?.hum_pct, "%")],
    ["微雪电量", measure(t?.bat_pct, "%") + (t?.bat_v != null ? " · " + t.bat_v + " V" : "")],
    ["室外天气", w?.ok ? [w.city, w.weather_text, measure(w.temp_c, " °C")].join(" ") : "—"],
    ["监控主机", measure(ov?.hosts?.length, " 台")],
    ["电子书 / 字体", c ? c.books + " / " + c.fonts : "—"],
    ["相框 / 单词", c ? c.photos + " / " + c.vocab : "—"],
    ["今日 AI 调用", a ? a.today_calls + " 次 · $" + (a.official_today_usd ?? a.today_usd ?? "—") : "—"],
  ];

  return (
    <div className="stack">
      <Devices compact epoch={epoch} />
      <section className="card">
        <div className="card-header">
          <h3>环境与资源</h3>
          <span className="muted">
            最近遥测 · {date(t?.ts)}
            {batEst?.label ? ` · ${batEst.label}` : ""}
          </span>
        </div>
        <div className="stat-grid">
          {stats.map(([k, v]) => (
            <div className="stat-box" key={k}>
              <div className="stat-label">{k}</div>
              <div className="stat-val">{v}</div>
            </div>
          ))}
        </div>
        {hist.length >= 2 && (
          <div className="stat-grid" style={{ marginTop: 12 }}>
            <Sparkline title="24h 室内温度" points={hist} valueKey="temp_c" unit="°C" color="#d97706" decimals={1} subtitle={`${hist.length} 点`} />
            <Sparkline title="24h 相对湿度" points={hist} valueKey="hum_pct" unit="%" color="#2563eb" decimals={0} />
            <Sparkline
              title="24h 微雪电量"
              points={hist}
              valueKey="bat_pct"
              unit="%"
              color="#16a34a"
              decimals={0}
              subtitle={batEst?.label || ""}
            />
          </div>
        )}
        {calEvents.length > 0 && (
          <div style={{ marginTop: 12 }}>
            <strong>近期日程</strong>
            <div className="muted" style={{ marginTop: 4 }}>
              {calEvents.slice(0, 4).map((ev, i) => (
                <div key={`${ev.date}-${i}`}>
                  {ev.is_today ? "今日" : ev.date.slice(5)} {ev.all_day ? "全天" : ev.start_time} · {ev.title}
                </div>
              ))}
            </div>
          </div>
        )}
      </section>
      <CalendarCard epoch={epoch} />
      <details
        className="card"
        onToggle={(e) => {
          if (!e.currentTarget.open) reveal(false);
        }}
      >
        <summary>设备配网</summary>
        <p>
          网关地址　<code>{location.origin}</code>
        </p>
        设备令牌　<code>{ov?.device_token ? (visible ? ov.device_token : "••••••••") : "—"}</code>{" "}
        {ov?.device_token && (
          <>
            <button type="button" className="btn" onClick={() => reveal(!visible)}>
              {visible ? "隐藏" : "显示令牌"}
            </button>{" "}
            <button
              type="button"
              className="btn"
              onClick={async () => {
                try {
                  await navigator.clipboard.writeText(ov.device_token);
                  toast("已复制");
                } catch {
                  toast("浏览器限制复制，请显示令牌后手动复制");
                }
              }}
            >
              复制
            </button>
          </>
        )}
      </details>
      <EpdPreview overview={ov} />
    </div>
  );
}
