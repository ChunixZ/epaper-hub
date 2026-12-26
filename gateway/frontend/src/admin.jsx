import { createRoot } from "react-dom/client";
import { useCallback, useEffect, useState } from "react";
import { api, apiJson, toast } from "./api";
import ErrorBoundary from "./ErrorBoundary";
import ThemePicker from "./ThemePicker";
import Overview from "./Overview";
import Lan from "./Lan";
import Ai from "./Ai";
import Mijia from "./Mijia";
import Books from "./Books";
import Vocab from "./Vocab";
import Photos from "./Photos";
import Modes from "./Modes";
import Devices from "./Devices";
import Releases from "./Releases";

const pages = {
  overview: ["网关概览", Overview],
  devices: ["设备管理", Devices],
  ota: ["固件与诊断", Releases],
  lan: ["局域网主机", Lan],
  mijia: ["米家设备", Mijia],
  ai: ["AI 与语音", Ai],
  books: ["电子书与字体", Books],
  vocab: ["单词本", Vocab],
  photos: ["相框与封面", Photos],
  modes: ["显示与天气", Modes],
};
const current = () => (Object.hasOwn(pages, location.hash.slice(1)) ? location.hash.slice(1) : "overview");

function Toast() {
  const [msg, setMsg] = useState("");
  useEffect(() => {
    let timer;
    const onToast = (e) => {
      setMsg(e.detail?.message || "");
      clearTimeout(timer);
      timer = setTimeout(() => setMsg(""), 3000);
    };
    window.addEventListener("hub-toast", onToast);
    return () => {
      window.removeEventListener("hub-toast", onToast);
      clearTimeout(timer);
    };
  }, []);
  return (
    <div id="toast" className={"toast" + (msg ? "" : " hidden")} role="status">
      {msg}
    </div>
  );
}

function Admin() {
  const [tab, select] = useState(current);
  const [authState, setAuthState] = useState("checking"); // "checking" | "locked" | "ready"
  const [passwordRequired, setPasswordRequired] = useState(false);
  const [loginError, setLoginError] = useState("");
  const [loggingIn, setLoggingIn] = useState(false);
  const [epoch, setEpoch] = useState(0);
  const [status, setStatus] = useState("同步中");
  const [overview, setOverview] = useState(null);

  const loadOverview = useCallback(async () => {
    try {
      const ov = await api("/api/admin/overview");
      setOverview(ov);
      setAuthState("ready");
      setStatus("同步于 " + new Date().toLocaleTimeString());
    } catch (err) {
      if (err.status === 401) {
        setAuthState("locked");
        setPasswordRequired(true);
      } else {
        setStatus("同步失败，数据可能过期");
        toast("加载失败: " + err.message);
      }
    }
  }, []);

  const checkSession = useCallback(async () => {
    try {
      const res = await fetch("/api/admin/session", { credentials: "same-origin" });
      if (!res.ok) {
        setAuthState("locked");
        setPasswordRequired(true);
        return;
      }
      const info = await res.json();
      setPasswordRequired(!!info.password_required);
      if (info.authenticated) {
        await loadOverview();
      } else {
        setAuthState("locked");
      }
    } catch {
      setStatus("同步失败，数据可能过期");
      setAuthState("ready");
    }
  }, [loadOverview]);

  const refresh = useCallback(() => {
    setEpoch((n) => n + 1);
    if (authState === "ready") loadOverview();
    else checkSession();
  }, [authState, loadOverview, checkSession]);

  useEffect(() => {
    const onRoute = () => select(current());
    const onAuth = () => {
      setAuthState("locked");
      setPasswordRequired(true);
    };
    const onSessionChanged = () => {
      checkSession();
    };
    window.addEventListener("hashchange", onRoute);
    window.addEventListener("hub-auth", onAuth);
    window.addEventListener("hub-session-changed", onSessionChanged);
    checkSession();
    return () => {
      window.removeEventListener("hashchange", onRoute);
      window.removeEventListener("hub-auth", onAuth);
      window.removeEventListener("hub-session-changed", onSessionChanged);
    };
  }, [checkSession]);

  async function handleLogin(e) {
    e.preventDefault();
    const password = e.currentTarget.elements.password.value;
    setLoggingIn(true);
    setLoginError("");
    try {
      const res = await apiJson("/api/admin/login", "POST", { password });
      setPasswordRequired(!!res.password_required);
      setEpoch((n) => n + 1);
      await loadOverview();
    } catch (err) {
      setLoginError(err.message || "登录失败");
    } finally {
      setLoggingIn(false);
    }
  }

  async function handleLogout() {
    try {
      await api("/api/admin/logout", { method: "POST" });
    } catch {}
    setOverview(null);
    setAuthState("locked");
    toast("已退出登录");
  }

  const ActiveView = pages[tab][1];
  const tel = overview?.latest_telemetry;
  const ai = overview?.ai_usage || {};
  const todayUsd = ai.official_today_usd ?? ai.today_usd ?? "—";
  const locked = authState === "locked";

  return (
    <div className="layout">
      <aside className="sidebar">
        <div className="brand">
          <img width="36" alt="" src="/favicon.svg" />
          <div>
            <div className="brand-title">ePaper Hub</div>
            <div className="brand-sub">家庭网关</div>
          </div>
        </div>
        <select
          aria-label="管理菜单"
          className="mobile-nav"
          value={tab}
          onChange={(e) => (location.hash = e.target.value)}
        >
          {Object.entries(pages).map(([id, [title]]) => (
            <option key={id} value={id}>
              {title}
            </option>
          ))}
        </select>
        <nav className="nav" id="nav-list">
          {Object.entries(pages).map(([id, [title]]) => (
            <a
              key={id}
              href={"#" + id}
              aria-current={id === tab ? "page" : undefined}
              className={"nav-item " + (id === tab ? "active" : "")}
            >
              {title}
            </a>
          ))}
        </nav>
        <div className="sidebar-footer">
          <strong>{location.host}</strong>
          <div className="muted">
            {tel ? `电量 ${tel.bat_pct ?? "—"}% · ${tel.temp_c ?? "—"}°C` : "等待设备上报..."}
          </div>
          <div className="muted">
            AI 今日: {ai.today_calls || 0}次 / ${todayUsd}
          </div>
        </div>
      </aside>
      <main className="main">
        <header className="topbar">
          <div className="topbar-title">{pages[tab][0]}</div>
          <div className="topbar-actions">
            <span role="status" className={"badge" + (locked || status.includes("失败") ? " pending" : "")}>
              {locked ? "需要登录" : authState === "checking" ? "检查登录…" : status}
            </span>
            <ThemePicker />
            <a className="btn" href="/kiosk" target="_blank" rel="noopener">
              全屏看板 ↗
            </a>
            <button type="button" className="btn" onClick={refresh}>
              刷新数据
            </button>
            {passwordRequired && authState === "ready" && (
              <button type="button" className="btn" onClick={handleLogout}>
                退出
              </button>
            )}
          </div>
        </header>
        <Toast />
        {authState === "checking" && (
          <section className="card">
            <p className="muted">正在检查登录状态…</p>
          </section>
        )}
        {locked && (
          <form className="card" onSubmit={handleLogin}>
            <div className="btn-group" style={{ flexWrap: "wrap" }}>
              <label>
                管理员密码{" "}
                <input name="password" required type="password" autoComplete="current-password" />
              </label>{" "}
              <button type="submit" className="btn btn-primary" disabled={loggingIn}>
                {loggingIn ? "登录中…" : "登录"}
              </button>
            </div>
            {loginError && (
              <p role="alert" style={{ marginTop: 8, marginBottom: 0 }}>
                {loginError}
              </p>
            )}
          </form>
        )}
        {authState === "ready" && (
          <section id={"page-" + tab}>
            <ErrorBoundary key={tab}>
              <ActiveView epoch={epoch} overview={overview} onChanged={loadOverview} />
            </ErrorBoundary>
          </section>
        )}
      </main>
    </div>
  );
}

createRoot(document.getElementById("root")).render(<Admin />);
