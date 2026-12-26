import { memo, useState } from "react";
import { useData, mutate } from "./resources";

function ReaderPermissions() {
  const path = "/api/admin/x4-controls";
  const [data, reload, error] = useData(path, 0);
  const [draft, set] = useState(null);
  const [saving, busy] = useState(false);
  const devices = data?.devices || [];
  const selected = draft ?? devices.filter((d) => d.enabled && d.writable).map((d) => d.id);
  async function save() {
    busy(true);
    if (
      await mutate(
        path,
        {
          method: "PUT",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify({ ids: selected }),
        },
        reload,
      )
    )
      set(null);
    busy(false);
  }
  return (
    <>
      <p>所有 X4 默认只读。仅勾选可由阅读器控制开关的设备，授权适用于此网关的全部 X4。</p>
      <p className="muted">
        先在上方允许设备屏显。保存后在 X4 进入米家，长按确认刷新。更改开关前需在阅读器上再次确认。
      </p>
      {data && !data.ready && (
        <p role="status">
          请先在网关设置管理员密码和设备令牌，再把令牌填入 X4 的 epaper-hub.json。未配置时只能查看。
        </p>
      )}
      {error && <p role="alert">{error}</p>}
      {data && !devices.length && <p>暂无允许屏显的设备</p>}
      {devices.map((d) => (
        <label key={d.id} className="x4-toggle">
          <input
            type="checkbox"
            checked={selected.includes(d.id)}
            disabled={!d.writable || saving || (!data.ready && !selected.includes(d.id))}
            onChange={(e) =>
              set(e.target.checked ? [...selected, d.id] : selected.filter((id) => id !== d.id))
            }
          />
          {d.name} {!d.writable && " · 不支持开关"}
        </label>
      ))}
      <div className="btn-group">
        <button className="btn btn-primary" disabled={!draft || saving || !!error} onClick={save}>
          保存 X4 权限
        </button>
        <button
          className="btn"
          disabled={saving}
          onClick={() => {
            set(null);
            reload();
          }}
        >
          重新读取
        </button>
      </div>
    </>
  );
}
export default memo(function Mijia() {
  const [open, show] = useState(false);
  return (
    <>
      <div className="card">
        <div className="card-header">
          <h3>小米米家设备（展示 &amp; 语音控制安全白名单）</h3>
          <div className="btn-group">
            <button
              className="btn btn-sm"
              onClick={(event) => {
                startMijiaQR();
              }}
            >
              扫码登录米家
            </button>
            <button
              className="btn btn-primary btn-sm"
              onClick={(event) => {
                refreshMijia();
              }}
            >
              刷新设备
            </button>
          </div>
        </div>
        <div id="mijia-qr-box" className="info-box hidden"></div>
        <div id="mijia-table-wrap" className="scroll"></div>
      </div>
      <details className="card" onToggle={(e) => show(e.currentTarget.open)}>
        <summary>X4 开关权限</summary>
        {open && <ReaderPermissions />}
      </details>
    </>
  );
});
