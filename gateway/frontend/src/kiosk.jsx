import { createRoot } from "react-dom/client";
import { useCallback, useEffect, useRef, useState } from "react";
import ErrorBoundary from "./ErrorBoundary";
import ThemePicker from "./ThemePicker";

const publicMode = new URLSearchParams(location.search).get("public") === "1";

function readStoredToken() {
  try {
    return sessionStorage.getItem("kiosk_device_token") || "";
  } catch {
    return "";
  }
}

function saveStoredToken(value) {
  try {
    if (value) sessionStorage.setItem("kiosk_device_token", value);
    else sessionStorage.removeItem("kiosk_device_token");
  } catch {}
}

async function request(path, body, timeoutMs = 12000) {
  const ctrl = new AbortController();
  const timer = setTimeout(() => ctrl.abort(), timeoutMs);
  const headers = {};
  if (body) headers["Content-Type"] = "application/json";
  const token = readStoredToken();
  if (token && path.startsWith("v1/")) headers["X-Device-Token"] = token;
  try {
    const r = await fetch("/api/" + path, {
      credentials: "same-origin",
      signal: ctrl.signal,
      ...(body ? { method: "POST", headers, body: JSON.stringify(body) } : { headers }),
    });
    if (r.status === 401) {
      const err = new Error("需要登录或设备令牌无效");
      err.status = 401;
      throw err;
    }
    if (!r.ok) {
      const err = new Error("HTTP " + r.status);
      err.status = r.status;
      throw err;
    }
    return await r.json();
  } finally {
    clearTimeout(timer);
  }
}

function Clock() {
  const [d, set] = useState(new Date());
  useEffect(() => {
    const timer = setInterval(() => set(new Date()), 1000);
    return () => clearInterval(timer);
  }, []);
  return (
    <div>
      <div className="clock-big">
        {d.toLocaleTimeString("zh-CN", { hour: "2-digit", minute: "2-digit", hour12: false })}
      </div>
      <div className="date-sub">
        {d.toLocaleDateString("zh-CN", { dateStyle: "full" })} · {String(d.getSeconds()).padStart(2, "0")}s
      </div>
    </div>
  );
}

function Host({ h }) {
  return (
    <div className={"host-row " + (h.alerts?.length ? "alert" : "")}>
      <div className="host-head">
        <span>
          {h.name} <small>{h.ip}</small>
        </span>
        <span>
          {h.online === false ? "离线" : (h.temp_c?.toFixed(1) ?? "—") + "°C"} · ↓{h.net_rx_mbps ?? "—"}M ↑
          {h.net_tx_mbps ?? "—"}M
        </span>
      </div>
      <div className="bars">
        {Object.entries({ CPU: h.cpu_pct, MEM: h.mem_pct, DSK: h.disk_pct }).map(([k, v]) => (
          <div key={k}>
            {k} {v == null ? "—" : Math.round(v) + "%"}
            <div className="bar-track">
              <div className="bar-fill" style={{ width: Math.max(0, Math.min(100, v || 0)) + "%" }} />
            </div>
          </div>
        ))}
      </div>
      <small>
        Docker {h.docker_ok ?? "-"} / {h.docker_total ?? "-"} · RX {h.net_rx_gb ?? "—"}G / TX{" "}
        {h.net_tx_gb ?? "—"}G · UP {h.uptime_str || "—"}
      </small>
    </div>
  );
}

function Kiosk() {
  const [data, set] = useState({});
  const [status, info] = useState("连接中…");
  const [needsAuth, setNeedsAuth] = useState(false);
  const [authError, setAuthError] = useState("");
  const [busyDid, setBusyDid] = useState("");
  const [asking, setAsking] = useState(false);
  const [answer, say] = useState("输入问题或指令，通过家庭网关调用 AI。");
  const seqRef = useRef(0);
  const failuresRef = useRef(0);
  const timerRef = useRef(null);

  const scheduleNext = useCallback((fn) => {
    clearTimeout(timerRef.current);
    const delay = failuresRef.current <= 1 ? 15000 : failuresRef.current === 2 ? 30000 : 60000;
    timerRef.current = setTimeout(fn, delay);
  }, []);

  const refresh = useCallback(async () => {
    const seq = ++seqRef.current;
    try {
      const d = await request("v1/kiosk/snapshot");
      if (seq !== seqRef.current) return;
      failuresRef.current = 0;
      set(d);
      setNeedsAuth(false);
      setAuthError("");
      info("已同步");
    } catch (e) {
      if (seq !== seqRef.current) return;
      failuresRef.current += 1;
      if (e.status === 401 || e.message.startsWith("需要登录")) {
        setNeedsAuth(true);
        info(e.message);
      } else {
        info("连接中断，正在重试");
      }
    } finally {
      if (seq === seqRef.current) scheduleNext(refresh);
    }
  }, [scheduleNext]);

  useEffect(() => {
    refresh();
    const wake = () => {
      if (!document.hidden) {
        failuresRef.current = 0;
        refresh();
      }
    };
    window.addEventListener("online", wake);
    document.addEventListener("visibilitychange", wake);
    return () => {
      clearTimeout(timerRef.current);
      window.removeEventListener("online", wake);
      document.removeEventListener("visibilitychange", wake);
    };
  }, [refresh]);

  useEffect(() => {
    let lock = null;
    async function acquire() {
      try {
        if ("wakeLock" in navigator && !document.hidden) {
          lock = await navigator.wakeLock.request("screen");
        }
      } catch {}
    }
    acquire();
    const onVis = () => {
      if (!document.hidden) acquire();
    };
    document.addEventListener("visibilitychange", onVis);
    return () => {
      document.removeEventListener("visibilitychange", onVis);
      lock?.release?.().catch(() => {});
    };
  }, []);

  async function handleUnlock(e) {
    e.preventDefault();
    const fd = new FormData(e.currentTarget);
    const mode = fd.get("mode");
    const secret = String(fd.get("secret") || "").trim();
    if (!secret) return;
    setAuthError("");
    if (mode === "token") {
      saveStoredToken(secret);
      failuresRef.current = 0;
      await refresh();
      return;
    }
    try {
      await request("admin/login", { password: secret });
      failuresRef.current = 0;
      await refresh();
    } catch (err) {
      setAuthError(err.message || "登录失败");
    }
  }

  async function toggle(d) {
    if (d.controllable === false || busyDid) return;
    setBusyDid(d.did);
    try {
      const res = await request("admin/mijia/control", { did: d.did, power: !d.on });
      if (res && res.ok === false) throw Error(res.error || "设备未响应");
      setTimeout(refresh, 400);
    } catch (e) {
      info("控制失败 · " + e.message);
    } finally {
      setBusyDid("");
    }
  }

  async function ask(e) {
    e.preventDefault();
    if (asking) return;
    const input = e.currentTarget.elements.question;
    const text = input.value.trim();
    if (!text) return;
    setAsking(true);
    say("思考中…");
    try {
      const result = await request("admin/ai/test", { text, need_audio: false }, 60000);
      say([...(result.tool_actions || []), result.reply_text || "完成"].join("\n"));
      input.value = "";
      refresh();
    } catch (err) {
      say("请求失败 · " + err.message);
    } finally {
      setAsking(false);
    }
  }

  const t = data.telemetry || {};
  const w = data.weather || {};
  const v = data.vocab_word || {};
  const ai = data.ai_usage || {};
  const devices = data.mijia || [];
  const c = w.weather_code;
  const icon =
    c === 0
      ? "☀️"
      : c <= 2
        ? "⛅"
        : c === 3
          ? "☁️"
          : c === 45 || c === 48
            ? "🌫️"
            : c >= 71 && c <= 86
              ? "❄️"
              : c >= 95
                ? "⛈️"
                : "🌧️";

  return (
    <ErrorBoundary>
      <header className="topbar">
        <div className="brand">
          <img src="/favicon.svg" alt="" />
          ePaper Hub · 全屏看板{" "}
          <small role="status">
            {publicMode ? "只读 · " : ""}
            {status}
            {data.ts ? " · 最近同步 " + new Date(data.ts * 1000).toLocaleString() : ""}
          </small>
        </div>
        <div className="actions">
          <ThemePicker />
          <button
            type="button"
            className="btn"
            onClick={() => {
              if (document.fullscreenElement) document.exitFullscreen?.().catch(() => {});
              else document.documentElement.requestFullscreen?.().catch(() => {});
            }}
          >
            全屏
          </button>
          {!publicMode && (
            <a className="btn" href="/">
              返回管理后台
            </a>
          )}
        </div>
      </header>
      {needsAuth && !publicMode && (
        <form className="card" onSubmit={handleUnlock} style={{ flexDirection: "row", flexWrap: "wrap", alignItems: "center" }}>
          <strong>看板需要身份验证</strong>
          <select name="mode" defaultValue="password" aria-label="验证方式">
            <option value="password">管理员密码</option>
            <option value="token">设备令牌</option>
          </select>
          <input name="secret" type="password" required placeholder="输入密码或设备令牌" style={{ flex: 1, minWidth: 180 }} />
          <button type="submit" className="btn">
            解锁看板
          </button>
          {authError && <span role="alert">{authError}</span>}
        </form>
      )}
      <main className={"grid" + (!devices.length ? " no-devices" : "")}>
        <section className="card">
          <h2>
            时钟与环境<span>{t.bat_pct == null ? "等待上报" : "微雪电量 " + t.bat_pct + "%"}</span>
          </h2>
          <Clock />
          <div className="split-2">
            <div className="metric-box">
              <div className="metric-lbl">室内环境</div>
              <div className="metric-val">{t.temp_c ?? "—"}°C</div>
              <div className="metric-sub">湿度 {t.hum_pct ?? "—"}%</div>
            </div>
            <div className="metric-box">
              <div className="metric-lbl">
                {w.ok ? icon + " " + w.city + " · " + w.weather_text : "室外天气"}
              </div>
              <div className="metric-val">{w.ok ? w.temp_c : "—"}°C</div>
              <div className="metric-sub">
                {w.ok ? w.temp_min + "° ~ " + w.temp_max + "° · 湿度 " + w.hum_pct + "%" : "等待获取"}
              </div>
            </div>
          </div>
          {data.alert_banner && <div role="alert">{data.alert_banner}</div>}
          {data.calendar_events?.length > 0 && (
            <div className="metric-box">
              <div className="metric-lbl">近期日程</div>
              {data.calendar_events.slice(0, 3).map((ev, idx) => (
                <div key={`${ev.date}-${idx}`} className="metric-sub" style={{ marginTop: 4 }}>
                  <strong>{ev.is_today ? "今日" : ev.date.slice(5)}</strong> {ev.all_day ? "全天" : ev.start_time} · {ev.title}
                </div>
              ))}
            </div>
          )}
          <div className="metric-box" style={{ marginTop: "auto" }}>
            <div className="metric-lbl">每小时一词</div>
            <div className="vocab-word">{v.word || "—"}</div>
            <div className="vocab-phon">{v.phonetic}</div>
            <div className="vocab-mean">{v.meaning}</div>
          </div>
        </section>
        <section className="card">
          <h2>
            局域网主机监控
            <span>
              AI 今日 {ai.today_calls || 0} 次 / ${Number(ai.today_usd || 0).toFixed(2)}
            </span>
          </h2>
          {data.hosts?.length ? data.hosts.map((h, i) => <Host key={h.id ?? i} h={h} />) : "暂未配置监控主机"}
        </section>
        {(!publicMode || devices.length > 0) && (
          <section className="card">
            <h2>
              米家设备<span>{data.mijia_logged_in ? devices.length + " 台" : "未登录"}</span>
            </h2>
            <div className="dev-grid">
              {devices.length
                ? devices.map((d) => {
                    const readonly = publicMode || d.controllable === false;
                    return (
                      <button
                        type="button"
                        disabled={readonly || busyDid === d.did}
                        key={d.did}
                        className={"dev-card " + (d.on ? "on" : "")}
                        onClick={readonly ? undefined : () => toggle(d)}
                      >
                        <span className="dev-badge">
                          {d.controllable === false ? "◎ 只读" : d.on ? "● 开启" : "○ 关闭"}
                        </span>
                        <strong>{d.name}</strong>
                        <small>{d.summary}</small>
                      </button>
                    );
                  })
                : "请在管理后台登录米家并勾选设备"}
            </div>
            {!publicMode && (
              <>
                <h2 style={{ marginTop: "auto" }}>AI 快捷助手</h2>
                <form className="ai-form" onSubmit={ask}>
                  <input name="question" aria-label="提问" placeholder="问点什么，或说把书房灯关掉…" disabled={asking} />
                  <button type="submit" className="btn" disabled={asking}>
                    {asking ? "…" : "发送"}
                  </button>
                </form>
                <div className="ai-reply" role="status">
                  {answer}
                </div>
              </>
            )}
          </section>
        )}
      </main>
    </ErrorBoundary>
  );
}

createRoot(document.getElementById("root")).render(<Kiosk />);
