import ThemePicker from "./ThemePicker";
import { createRoot } from "react-dom/client";
import { useEffect, useState } from "react";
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

function Admin() {
  const [tab, select] = useState(current);
  const [locked, lock] = useState(false);
  const [epoch, reload] = useState(0);
  const [status, online] = useState("同步中");
  const [overview, setOverview] = useState();
  function refresh() {
    reload((n) => n + 1);
    reloadAll();
  }
  useEffect(() => {
    const route = () => select(current());
    const auth = () => lock(true);
    const ready = () => {
      online("同步于 " + new Date().toLocaleTimeString());
      setOverview(STATE.overview);
      lock(false);
    };
    const lost = () => online("同步失败，数据可能过期");
    addEventListener("hashchange", route);
    addEventListener("hub-auth", auth);
    addEventListener("hub-ready", ready);
    addEventListener("hub-error", lost);
    reloadAll();
    return () => {
      removeEventListener("hashchange", route);
      removeEventListener("hub-auth", auth);
      removeEventListener("hub-ready", ready);
      removeEventListener("hub-error", lost);
    };
  }, []);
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
          <div className="muted" id="sb-device" />
          <div className="muted" id="sb-ai" />
        </div>
      </aside>
      <main className="main">
        <header className="topbar">
          <div className="topbar-title">{pages[tab][0]}</div>
          <div className="topbar-actions">
            <span role="status" className={"badge" + (locked || status.includes("失败") ? " pending" : "")}>
              {locked ? "需要登录" : status}
            </span>
            <ThemePicker />
            <a className="btn" href="/kiosk" target="_blank" rel="noopener">
              全屏看板 ↗
            </a>
            <button className="btn" onClick={refresh}>
              刷新数据
            </button>
          </div>
        </header>
        <div id="toast" className="toast hidden" role="status" />
        {locked && (
          <form
            className="card"
            onSubmit={(e) => {
              e.preventDefault();
              setAdminPassword(e.target.elements.password.value);
              refresh();
            }}
          >
            <label>
              管理员密码 <input name="password" required type="password" autoComplete="current-password" />
            </label>{" "}
            <button className="btn">登录</button>
          </form>
        )}
        {Object.entries(pages).map(([id, [, View]]) => (
          <section key={id} id={"page-" + id} hidden={locked || id !== tab}>
            {["overview", "ota", "devices"].includes(id) ? (
              !locked && tab === id && <View epoch={epoch} overview={overview} />
            ) : (
              <View active={!locked && tab === id} epoch={epoch} overview={overview} />
            )}
          </section>
        ))}
      </main>
    </div>
  );
}
createRoot(document.getElementById("root")).render(<Admin />);
