import X4Push from "./X4Push";
import X4MenuSettings, { defaultMenu } from "./X4MenuSettings";
import { useState } from "react";
import { api } from "./api";
import { useData } from "./resources";

function preferences({ config, hosts }) {
  const ids = hosts.map((host) => host.id);
  return {
    menu: config.menu ?? defaultMenu,
    push: config.push ?? true,
    note: config.note || "",
    weather: config.weather,
    refresh_on_open: config.refresh_on_open,
    order: [...new Set([...config.order.filter((id) => ids.includes(id)), ...ids])],
    hidden: config.hidden.filter((id) => ids.includes(id)),
  };
}

export default function X4Dashboard({ reader, epoch }) {
  const path = "/api/admin/x4-dashboard/" + encodeURIComponent(reader.id);
  const [data, reload, error] = useData(path, epoch);
  const [draft, setDraft] = useState(null);
  const [busy, setBusy] = useState(false);
  const [message, notify] = useState("");
  if (error)
    return (
      <div className="card" role="alert">
        读取 X4 看板失败 · {error}{" "}
        <button className="btn" onClick={reload}>
          重试
        </button>
      </div>
    );
  if (!data) return <p>正在读取看板配置…</p>;
  const current = draft || preferences(data);
  const { order, hidden } = current;
  const names = new Map(data.hosts.map((host) => [host.id, host.name]));
  const count = order.length - hidden.length;
  function change(patch) {
    setDraft({ ...current, ...patch });
    notify("");
  }
  function move(from, to) {
    const next = [...order];
    [next[from], next[to]] = [next[to], next[from]];
    change({ order: next });
  }
  async function save() {
    setBusy(true);
    try {
      await api(path, {
        method: "PUT",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify(current),
      });
      setDraft(null);
      notify("已保存，已连接的看板将自动接收。离线时可在 X4 功能菜单长按确认同步。");
      reload();
    } catch (err) {
      notify("保存失败 · " + err.message);
    } finally {
      setBusy(false);
    }
  }
  return (
    <div className="card x4-settings">
      <div className="card-header">
        <h3>X4 看板 · {reader.name}</h3>
        <span className="badge">
          {count} 台主机 · 竖屏 {Math.max(1, Math.ceil(Math.min(count, 24) / 7))} 页
        </span>
      </div>
      <p className="muted">仅影响此阅读器。异常主机优先，同组按下方顺序显示，最多 24 台。</p>
      <X4Push
        path={path + "/push"}
        reader={reader}
        epoch={data}
        disabled={busy || !!draft || !current.push}
      />
      <fieldset disabled={busy}>
        <label className="x4-toggle">
          <input
            type="checkbox"
            checked={current.push}
            onChange={(e) => change({ push: e.target.checked })}
          />
          看板联网后接收网关推送
        </label>
        <p className="muted">
          v0.9.10 起，保存配置时和每 5 分钟更新一次。保持 Wi-Fi
          会增加耗电，休眠或退出后断开。仅下发已保存的数据。
        </p>
        <label className="x4-note">
          <span>顶部便签 · {Array.from(current.note).length}/32</span>
          <input
            value={current.note}
            placeholder="留空显示下方选择的内容"
            onChange={(e) => change({ note: Array.from(e.target.value).slice(0, 32).join("") })}
          />
        </label>
        {current.note && <p className="muted">便签优先显示，每行 16 个字。清空后保存可恢复天气或在线数。</p>}

        <div className="x4-options">
          <label>
            顶部内容
            <select
              value={current.weather ? "weather" : "summary"}
              onChange={(e) => change({ weather: e.target.value === "weather" })}
            >
              <option value="weather">天气与温度</option>
              <option value="summary">主机在线数</option>
            </select>
          </label>
          <label>
            打开看板时
            <select
              value={current.refresh_on_open ? "auto" : "manual"}
              onChange={(e) => change({ refresh_on_open: e.target.value === "auto" })}
            >
              <option value="manual">先读缓存，手动刷新</option>
              <option value="auto">每次进入都联网刷新</option>
            </select>
          </label>
        </div>
        <p className="muted">
          顶部切换与进入时联网需要 v0.9.9。自动刷新会增加耗电，首次保存后请手动刷新一次。
        </p>
        <X4MenuSettings menu={current.menu} onChange={(menu) => change({ menu })} />
        <h4>看板主机</h4>
        {order.length === 0 && (
          <p>
            请先在<a href="#lan">局域网主机</a>允许主机在墨水屏显示。
          </p>
        )}
        {order.map((id, i) => {
          const name = names.get(id) || "主机 #" + id;
          const checked = !hidden.includes(id);
          return (
            <div className="x4-host" key={id}>
              <label>
                <input
                  type="checkbox"
                  checked={checked}
                  onChange={() =>
                    change({ hidden: checked ? [...hidden, id] : hidden.filter((item) => item !== id) })
                  }
                />
                <span>{name}</span>
              </label>
              <button
                className="btn btn-sm"
                aria-label={"上移 " + name}
                disabled={!i}
                onClick={() => move(i, i - 1)}
              >
                ↑
              </button>
              <button
                className="btn btn-sm"
                aria-label={"下移 " + name}
                disabled={i === order.length - 1}
                onClick={() => move(i, i + 1)}
              >
                ↓
              </button>
            </div>
          );
        })}
        {!count && order.length > 0 && <p>当前选择会隐藏全部主机及其告警。</p>}
        <div className="btn-group">
          <button className="btn btn-primary" disabled={!draft || busy} onClick={save}>
            {busy ? "保存中…" : "保存看板"}
          </button>
          <button
            className="btn"
            onClick={() => {
              setDraft(null);
              notify("");
              reload();
            }}
          >
            撤销修改
          </button>
          {reader.id === "xteink-x4" && (
            <a href="/api/v1/kiosk/snapshot?view=x4" target="_blank" rel="noopener">
              当前快照 ↗
            </a>
          )}
        </div>
      </fieldset>
      {message && <p role="status">{message}</p>}
    </div>
  );
}
