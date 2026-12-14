import X4Pairing from "./X4Pairing";
import X4Dashboard from "./X4Dashboard";
import { useState } from "react";
import { useData, mutate, date } from "./resources";
const builtin = ["web-kiosk", "esp32-s3-epaper-154", "xteink-x4"];
function screen(d) {
  const q = new URLSearchParams({
    w: d.width,
    h: d.height,
    mode: "summary",
    theme: d.theme,
    dither: d.color_mode === "1bit" ? 1 : 0,
  });
  return "/api/v1/render/screen.png?" + q;
}
function values(form) {
  const d = Object.fromEntries(new FormData(form));
  return { ...d, width: Number(d.width), height: Number(d.height) };
}
const isX4 = (d) => d.id === builtin[2] || d.id.startsWith(builtin[2] + ":");
function comparison(current, latest) {
  if (!current || !latest || !/^([rv])?\d+(\.\d+)*$/.test(current) || !/^([rv])?\d+(\.\d+)*$/.test(latest))
    return "";
  if (current[0] !== latest[0]) return "";
  const diff = current.localeCompare(latest, "en", { numeric: true });
  return diff > 0 ? "设备领先" : diff < 0 ? "可更新" : "版本一致";
}
export default function Devices({ epoch, compact = false }) {
  const path = "/api/admin/devices";
  const [data, reload, error] = useData(path, epoch);
  const [x4, , x4Error] = useData("/api/admin/ota/xteink-x4", epoch);
  const [wave, , waveError] = useData("/api/admin/ota", epoch);
  const [edit, setEdit] = useState("");
  const [filter, setFilter] = useState("");
  const current = data?.devices.find((d) => d.id === edit);
  async function saveProfile(e) {
    e.preventDefault();
    const profile = Object.fromEntries(new FormData(e.currentTarget));
    if (await mutate(path + "/" + encodeURIComponent(edit) + "/profile", {
      method: "PUT", headers: { "Content-Type": "application/json" }, body: JSON.stringify(profile),
    }, reload)) setEdit("");
  }
  const [selected, select] = useState("");
  const reader = data?.devices.find((d) => isX4(d) && d.id === selected);
  const [preview, show] = useState("");
  async function save(e) {
    e.preventDefault();
    const form = e.currentTarget;
    if (
      await mutate(
        path,
        {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify(values(form)),
        },
        reload,
      )
    )
      form.reset();
  }
  return (
    <div className="stack">
      <div className="card">
        <div className="card-header">
          <h3>设备状态</h3>
          {compact ? <a href="#devices">全部设备 →</a> : <a href="#ota">管理固件 →</a>}
        </div>
        {!compact && <input type="search" aria-label="查找设备" style={{ width: "100%", marginBottom: 12 }}
          placeholder="搜索名称、设备 ID、房间或分组" value={filter} onChange={(e) => setFilter(e.target.value)} />}
        {error && <p role="alert">设备列表读取失败，已有记录可能过期 · {error}</p>}
        {!data && !error && <p>正在读取设备…</p>}
        <div className="scroll registry">
          <table>
            <thead>
              <tr>
                {["设备", "已上报版本", "电量", "最近通信", "稳定版", "操作"].map((s) => (
                  <th key={s}>{s}</th>
                ))}
              </tr>
            </thead>
            <tbody>
              {data?.devices
                .filter((d) => !compact || isX4(d) || d.id === builtin[1])
                .filter((d) => [d.name, d.id, d.room, d.group].join(" ").toLowerCase().includes(filter.trim().toLowerCase()))
                .map((d) => {
                  const latest =
                    isX4(d) && x4?.latest
                      ? x4.latest.version || "r" + x4.latest.release
                      : d.id === builtin[1]
                        ? wave?.version
                        : null;
                  const serial = d.fw_release || (/^r\d+$/.test(d.fw_ver) ? Number(d.fw_ver.slice(1)) : null);
                  const relation =
                    isX4(d) && serial && x4?.latest
                      ? comparison("r" + serial, "r" + x4.latest.release)
                      : comparison(d.fw_ver, latest);
                  const err = isX4(d) ? x4Error : d.id === builtin[1] ? waveError : null;
                  const channel = isX4(d) ? x4 : d.id === builtin[1] ? wave : null;
                  return (
                    <tr key={d.id}>
                      <td>
                        <strong>{d.name}</strong>
                        {!compact && <div className="muted" style={{ overflowWrap: "anywhere" }}>{d.id}</div>}
                        <div>{[d.room, d.group].filter(Boolean).join(" · ")}</div>
                        <div className="muted">
                          {d.width} × {d.height} · {d.color_mode}
                        </div>
                      </td>
                      <td data-label="上报版本">{d.fw_ver || "—"}</td>
                      <td data-label="电量">{d.bat_pct != null ? d.bat_pct + "%" : "—"}</td>
                      <td data-label="">
                        <span className="muted">{isX4(d) ? "最近请求" : "最近上报"} </span>
                        {d.last_seen ? date(d.last_seen) : "暂无记录"}
                      </td>
                      <td data-label="稳定版">
                        {err ? "读取失败" : latest || (channel ? "未发布" : "—")}{" "}
                        {!err && relation && (
                          <span
                            className={
                              "badge" +
                              (relation === "可更新" ? " pending" : relation === "设备领先" ? " ahead" : "")
                            }
                          >
                            {relation}
                          </span>
                        )}
                      </td>
                      <td>
                        <div className="btn-group">
                          {d.kind === "web" ? (
                            <a href="/kiosk">打开</a>
                          ) : isX4(d) ? (
                            compact ? (
                              <a href="#devices">管理</a>
                            ) : (
                              <button
                                className="btn btn-sm"
                                aria-expanded={selected === d.id}
                                onClick={() => select(selected === d.id ? "" : d.id)}
                              >
                                {selected === d.id ? "收起看板" : "配置看板"}
                              </button>
                            )
                          ) : (
                            <button className="btn btn-sm" onClick={() => show(screen(d))}>
                              预览
                            </button>
                          )}
                          {!compact && <button className="btn btn-sm" aria-expanded={edit === d.id}
                            onClick={() => setEdit(edit === d.id ? "" : d.id)}>编辑资料</button>}
                          {!compact && !builtin.includes(d.id) && (
                            <button
                              className="btn btn-sm btn-danger"
                              onClick={() =>
                                confirm(isX4(d) ? "移除 " + d.name + "（" + d.id + "）？将停止此 ID 的同步，保留配置，可随时恢复。" : "删除 " + d.name + "？") &&
                                mutate(path + "/" + encodeURIComponent(d.id), { method: "DELETE" }, reload)
                              }
                            >
                              {isX4(d) ? "移除" : "删除"}
                            </button>
                          )}
                        </div>
                      </td>
                    </tr>
                  );
                })}
            </tbody>
          </table>
        </div>
        {!compact && <p className="muted">默认 X4、微雪和网页看板是内建记录。多台 X4 可在功能菜单长按下页，选择「独立设备 ID」并同步。</p>}
        {!compact && current && (
          <form className="form-grid" key={current.id} onSubmit={saveProfile}>
            <strong style={{ overflowWrap: "anywhere" }}>{current.id}</strong>
            <label>显示名称<input name="name" required maxLength={48} defaultValue={current.name} /></label>
            <label>房间<input name="room" maxLength={32} defaultValue={current.room} /></label>
            <label>分组<input name="group" maxLength={32} defaultValue={current.group} /></label>
            <div className="btn-group">
              <button className="btn btn-primary">保存资料</button>
              <button type="button" className="btn" onClick={() => setEdit("")}>取消</button>
            </div>
          </form>
        )}
        {!compact && current && isX4(current) && current.id !== builtin[2] &&
          <X4Pairing key={current.id} reader={current} epoch={epoch} />}
        {!compact && !!data?.removed?.length && (
          <details>
            <summary>已移除的阅读器（{data.removed.length}）</summary>
            {data.removed.map((d) => <p key={d.id} style={{ overflowWrap: "anywhere" }}>
              {d.name} · {d.id}{" "}
              <button className="btn btn-sm" onClick={() => mutate(path + "/" + encodeURIComponent(d.id) + "/restore", { method: "POST" }, reload)}>恢复</button>
            </p>)}
          </details>
        )}
      </div>
      {!compact && reader && <X4Dashboard key={reader.id} reader={reader} epoch={epoch} />}
      {!compact && (
        <details className="card">
          <summary>注册屏幕</summary>
          <form className="form-grid" onSubmit={save}>
            <label>
              设备名称
              <input name="name" required />
            </label>
            <label>
              设备类型
              <select name="kind">
                <option value="epaper">墨水屏</option>
                <option value="lcd">LCD 彩屏</option>
                <option value="web">Web 看板</option>
                <option value="kindle">Kindle</option>
              </select>
            </label>
            <label>
              宽度 (px)
              <input name="width" type="number" required min="128" max="1920" defaultValue="400" />
            </label>
            <label>
              高度 (px)
              <input name="height" type="number" required min="128" max="1920" defaultValue="300" />
            </label>
            <label>
              色彩模式
              <select name="color_mode">
                <option value="1bit">黑白</option>
                <option value="rgb">彩色</option>
              </select>
            </label>
            <label>
              主题
              <select name="theme">
                <option value="light">浅色</option>
                <option value="dark">深色</option>
              </select>
            </label>
            <div className="btn-group">
              <button className="btn btn-primary">注册屏幕</button>
              <button
                className="btn"
                type="button"
                onClick={(e) => show(screen(values(e.currentTarget.form)))}
              >
                预览渲染图
              </button>
            </div>
          </form>
        </details>
      )}
      {preview && (
        <div className="card">
          <p>
            <code>{location.origin + preview}</code>
          </p>
          <img alt="渲染预览" style={{ maxWidth: "100%" }} src={preview} />
        </div>
      )}
    </div>
  );
}
