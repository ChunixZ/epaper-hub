import { useState } from "react";
import { toast } from "./api";
import { date } from "./resources";
import Devices from "./Devices";
import EpdPreview from "./EpdPreview";

function measure(v, unit) {
  return v == null ? "—" : v + unit;
}

export default function Overview({ epoch, overview: ov }) {
  const [visible, reveal] = useState(false);
  const t = ov?.latest_telemetry;
  const w = ov?.weather;
  const c = ov?.counts;
  const a = ov?.ai_usage;
  const hist = ov?.telemetry_24h || [];
  const temps = hist.map((p) => p.temp_c).filter((v) => v != null);
  const hums = hist.map((p) => p.hum_pct).filter((v) => v != null);
  const bats = hist.map((p) => p.bat_pct).filter((v) => v != null);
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
          <span className="muted">最近遥测 · {date(t?.ts)}</span>
        </div>
        <div className="stat-grid">
          {stats.map(([k, v]) => (
            <div className="stat-box" key={k}>
              <div className="stat-label">{k}</div>
              <div className="stat-val">{v}</div>
            </div>
          ))}
        </div>
        {hist.length > 0 && (
          <p className="muted" style={{ marginTop: 10, marginBottom: 0 }}>
            近 24 小时采样 {hist.length} 次
            {temps.length > 0 && ` · 温度 ${Math.min(...temps).toFixed(1)}–${Math.max(...temps).toFixed(1)} °C`}
            {hums.length > 0 && ` · 湿度 ${Math.min(...hums).toFixed(0)}–${Math.max(...hums).toFixed(0)}%`}
            {bats.length >= 2 && ` · 电量 ${bats[0]}% → ${bats[bats.length - 1]}%`}
          </p>
        )}
      </section>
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
