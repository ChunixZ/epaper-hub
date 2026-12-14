import { useState } from "react";
import { date } from "./resources";
import Devices from "./Devices";
function measure(v, unit) {
  return v == null ? "—" : v + unit;
}
export default function Overview({ epoch, overview: ov }) {
  const [visible, reveal] = useState(false);
  const t = ov?.latest_telemetry,
    w = ov?.weather,
    c = ov?.counts,
    a = ov?.ai_usage;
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
            <button className="btn" onClick={() => reveal(!visible)}>
              {visible ? "隐藏" : "显示令牌"}
            </button>{" "}
            <button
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
      <details
        className="card"
        onToggle={(e) => {
          if (e.currentTarget.open) renderPreview(STATE.previewMode);
        }}
      >
        <summary>微雪 200 × 200 · 布局演示</summary>
        <p className="muted">示例数据 · 使用当前资源模拟屏幕布局，实际画面以设备为准。</p>
        <div className="epd-bezel">
          <canvas id="epd-canvas" width="200" height="200" style={{ transition: "transform 0.18s" }}></canvas>
        </div>
        <div className="pill-row">
          <button
            className="pill active"
            onClick={(event) => {
              renderPreview("1", event.currentTarget);
            }}
          >
            1 时钟
          </button>
          <button
            className="pill"
            onClick={(event) => {
              renderPreview("2a", event.currentTarget);
            }}
          >
            2A AI用量
          </button>
          <button
            className="pill"
            onClick={(event) => {
              renderPreview("2b", event.currentTarget);
            }}
          >
            2B 单机
          </button>
          <button
            className="pill"
            onClick={(event) => {
              renderPreview("2c", event.currentTarget);
            }}
          >
            2C 米家
          </button>
          <button
            className="pill"
            onClick={(event) => {
              renderPreview("2d", event.currentTarget);
            }}
          >
            2D 局域网
          </button>
          <button
            className="pill"
            onClick={(event) => {
              renderPreview("3", event.currentTarget);
            }}
          >
            3 语音
          </button>
          <button
            className="pill"
            onClick={(event) => {
              renderPreview("4", event.currentTarget);
            }}
          >
            4 电子书
          </button>
          <button
            className="pill"
            onClick={(event) => {
              renderPreview("5", event.currentTarget);
            }}
          >
            5 单词
          </button>
          <button
            className="pill"
            onClick={(event) => {
              renderPreview("6", event.currentTarget);
            }}
          >
            6 相框
          </button>
          <button
            className="pill"
            onClick={(event) => {
              renderPreview("7", event.currentTarget);
            }}
          >
            7 设置
          </button>
          <button
            className="pill"
            onClick={(event) => {
              renderPreview("7b", event.currentTarget);
            }}
          >
            7B 扫码
          </button>
        </div>
        <div className="pill-row" style={{ marginTop: "8px" }}>
          <button
            className="pill"
            id="pv-lang"
            onClick={(event) => {
              togglePv("lang");
            }}
          >
            语言: 中文
          </button>
          <button
            className="pill active"
            id="pv-topbar"
            onClick={(event) => {
              togglePv("topbar");
            }}
          >
            顶栏: 开
          </button>
          <button
            className="pill active"
            id="pv-net"
            onClick={(event) => {
              togglePv("net");
            }}
          >
            联网: Wi-Fi
          </button>
          <button
            className="pill"
            id="pv-chg"
            onClick={(event) => {
              togglePv("chg");
            }}
          >
            充电: 关
          </button>
          <button
            className="pill"
            id="pv-dark"
            onClick={(event) => {
              togglePv("dark");
            }}
          >
            外观: 浅色
          </button>
          <button
            className="pill"
            id="pv-rot"
            onClick={(event) => {
              togglePv("rot");
            }}
          >
            旋转: 0°
          </button>
        </div>
      </details>
    </div>
  );
}
