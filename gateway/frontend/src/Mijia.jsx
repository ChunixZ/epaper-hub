import { useEffect, useState } from "react";
import { api, apiJson, toast } from "./api";
import { useData, mutate } from "./resources";

function ReaderPermissions({ revision }) {
  const path = "/api/admin/x4-controls";
  const [data, reload, error] = useData(path, revision);
  const [draft, set] = useState(null);
  const [saving, busy] = useState(false);
  const devices = data?.devices || [];
  const selected = draft ?? devices.filter((d) => d.enabled && d.writable).map((d) => d.id);
  async function save() {
    busy(true);
    try {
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
      ) {
        set(null);
      }
    } finally {
      busy(false);
    }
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

function MijiaRow({ d, busy, onPref, onControl }) {
  const [bri, setBri] = useState(d.brightness ?? 50);
  const [ct, setCt] = useState(d.color_temp ?? 4000);
  useEffect(() => {
    setBri(d.brightness ?? 50);
  }, [d.brightness]);
  useEffect(() => {
    setCt(d.color_temp ?? 4000);
  }, [d.color_temp]);

  const canCtrl = d.controllable !== false;
  return (
    <tr>
      <td>
        <strong>{d.name}</strong>{" "}
        <span className="muted" style={{ fontSize: 11 }}>
          {d.online ? "🟢在线" : "⚪离线"}
        </span>
      </td>
      <td className="muted">
        {d.model || ""}
        {d.localip && <div style={{ fontSize: 11 }}>IP: {d.localip}</div>}
      </td>
      <td>{d.summary || ""}</td>
      <td>
        <input
          type="checkbox"
          aria-label={`${d.name} 屏显`}
          checked={!!d.show_on_epd}
          disabled={busy}
          onChange={(e) => onPref(d, e.target.checked, !!d.allow_voice_control)}
        />
      </td>
      <td>
        <input
          type="checkbox"
          aria-label={`${d.name} 语音白名单`}
          checked={!!d.allow_voice_control}
          disabled={busy}
          onChange={(e) => onPref(d, !!d.show_on_epd, e.target.checked)}
        />
      </td>
      <td>
        {!canCtrl ? (
          <span className="muted">不支持开关</span>
        ) : (
          <button
            type="button"
            className={"btn btn-sm" + (d.online && d.on ? " btn-primary" : "")}
            title={!d.online ? "设备当前离线" : undefined}
            disabled={busy}
            onClick={() => onControl(d.did, { power: !d.on })}
          >
            {!d.online ? (d.on ? "尝试关闭" : "尝试打开") : d.on ? "关闭" : "打开"}
          </button>
        )}
        {d.has_brightness && (
          <div style={{ display: "flex", alignItems: "center", gap: 6, marginTop: 4, fontSize: 12 }}>
            <span>☀️</span>
            <input
              type="range"
              min="1"
              max="100"
              value={bri}
              style={{ width: 92 }}
              onChange={(e) => setBri(Number(e.target.value))}
              onMouseUp={() => onControl(d.did, { brightness: bri })}
              onTouchEnd={() => onControl(d.did, { brightness: bri })}
            />
            <span style={{ minWidth: 34 }}>{bri}%</span>
          </div>
        )}
        {d.has_color_temp && (
          <div style={{ display: "flex", alignItems: "center", gap: 6, marginTop: 2, fontSize: 12 }}>
            <span>🌡</span>
            <input
              type="range"
              min={d.ct_min || 2700}
              max={d.ct_max || 6500}
              step="100"
              value={ct}
              style={{ width: 92 }}
              onChange={(e) => setCt(Number(e.target.value))}
              onMouseUp={() => onControl(d.did, { color_temp: ct })}
              onTouchEnd={() => onControl(d.did, { color_temp: ct })}
            />
            <span style={{ minWidth: 44 }}>{ct}K</span>
          </div>
        )}
      </td>
    </tr>
  );
}

export default function Mijia({ epoch, onChanged }) {
  const [data, reload, error] = useData("/api/admin/mijia", epoch);
  const [open, show] = useState(false);
  const [permRev, bumpPerm] = useState(0);
  const [busy, setBusy] = useState(false);
  const [qrState, setQrState] = useState(null); // { loading, img, statusText, polling }

  useEffect(() => {
    if (!qrState?.polling) return;
    const deadline = Date.now() + 180000;
    const timer = setInterval(async () => {
      if (Date.now() > deadline) {
        setQrState((prev) => (prev ? { ...prev, polling: false, statusText: "❌ 扫码超时，请重新点击扫码登录" } : null));
        return;
      }
      try {
        const st = await api("/api/admin/mijia");
        if (st.logged_in || st.login_status === "ok") {
          setQrState(null);
          toast("米家登录成功！正在加载设备列表");
          reload();
          bumpPerm((n) => n + 1);
          onChanged?.();
        } else if (st.login_status === "error") {
          setQrState((prev) =>
            prev ? { ...prev, polling: false, statusText: "❌ 扫码超时或失败：" + (st.last_error || "请重试") } : null,
          );
        }
      } catch {}
    }, 2000);
    return () => clearInterval(timer);
  }, [qrState?.polling, reload, onChanged]);

  async function startQR() {
    setQrState({ loading: true, img: "", statusText: "正在向小米服务器申请登录二维码，请稍候...", polling: false });
    try {
      const res = await api("/api/admin/mijia/qr", { method: "POST" });
      if (res.status === "ok") {
        setQrState(null);
        toast(res.message || "米家已登录");
        reload();
        bumpPerm((n) => n + 1);
        return;
      }
      if (res.qr_data_url) {
        setQrState({
          loading: false,
          img: res.qr_data_url,
          statusText: "⏳ 正在等待手机确认扫码...",
          polling: true,
        });
      } else {
        setQrState({ loading: false, img: "", statusText: res.message || res.error || "获取二维码失败", polling: false });
      }
    } catch (err) {
      setQrState({ loading: false, img: "", statusText: "请求失败: " + err.message, polling: false });
    }
  }

  async function refreshMijia() {
    setBusy(true);
    try {
      await api("/api/admin/mijia/refresh", { method: "POST" });
      toast("米家设备已刷新");
      reload();
      bumpPerm((n) => n + 1);
      onChanged?.();
    } catch (err) {
      toast("刷新失败: " + err.message);
    } finally {
      setBusy(false);
    }
  }

  async function updatePref(d, showOnEpd, allowVoice) {
    setBusy(true);
    try {
      await apiJson("/api/admin/mijia/prefs", "PUT", {
        did: d.did,
        name: d.name,
        model: d.model || "",
        show_on_epd: showOnEpd,
        allow_voice_control: allowVoice,
      });
      toast("米家权限已更新");
      reload();
      bumpPerm((n) => n + 1);
      onChanged?.();
    } catch (err) {
      toast("更新失败: " + err.message);
    } finally {
      setBusy(false);
    }
  }

  async function controlMijia(did, params) {
    setBusy(true);
    try {
      const res = await apiJson("/api/admin/mijia/control", "POST", { did, ...params });
      toast(res.ok ? "已执行控制" : "失败: " + (res.error || "设备未响应"));
      reload();
    } catch (err) {
      toast("控制失败: " + err.message);
    } finally {
      setBusy(false);
    }
  }

  const devs = data?.devices || [];

  return (
    <div className="stack">
      <div className="card">
        <div className="card-header">
          <h3>小米米家设备（展示 &amp; 语音控制安全白名单）</h3>
          <div className="btn-group">
            <button type="button" className="btn btn-sm" disabled={busy} onClick={startQR}>
              扫码登录米家
            </button>
            <button type="button" className="btn btn-primary btn-sm" disabled={busy} onClick={refreshMijia}>
              刷新设备
            </button>
          </div>
        </div>
        {error && <p role="alert">{error}</p>}
        {qrState && (
          <div className="info-box" style={{ marginBottom: 12 }}>
            {qrState.img ? (
              <div style={{ display: "flex", gap: 16, alignItems: "center", flexWrap: "wrap" }}>
                <img
                  src={qrState.img}
                  alt="米家登录二维码"
                  style={{ width: 190, height: 190, border: "1px solid var(--border)", borderRadius: 8, background: "#fff", padding: 6 }}
                />
                <div>
                  <div style={{ fontWeight: 700, fontSize: 15 }}>请打开手机「米家 App」扫码登录</div>
                  <div className="muted" style={{ marginTop: 6 }}>
                    打开米家 App → 右上角「+」→ 扫一扫 → 手机上点击确认登录。
                  </div>
                  <div style={{ marginTop: 10, fontWeight: 600, color: "var(--link)" }}>{qrState.statusText}</div>
                </div>
              </div>
            ) : (
              <div>{qrState.statusText}</div>
            )}
          </div>
        )}
        <div className="scroll">
          {!data ? (
            <div className="muted">正在加载米家状态…</div>
          ) : !data.logged_in ? (
            <div className="info-box">
              尚未登录小米米家账号。点击右上角「扫码登录米家」，或在树莓派执行{" "}
              <code>sudo docker exec -it epaper-hub python3 -m backend.collectors.mijia_collector</code> 完成扫码。
            </div>
          ) : (
            <table>
              <thead>
                <tr>
                  <th>设备名</th>
                  <th>型号</th>
                  <th>状态</th>
                  <th>屏显(2C)</th>
                  <th>语音白名单</th>
                  <th>开关 / 亮度 / 色温</th>
                </tr>
              </thead>
              <tbody>
                {devs.map((d) => (
                  <MijiaRow key={d.did} d={d} busy={busy} onPref={updatePref} onControl={controlMijia} />
                ))}
              </tbody>
            </table>
          )}
        </div>
      </div>
      <details className="card" onToggle={(e) => show(e.currentTarget.open)}>
        <summary>X4 开关权限</summary>
        {open && <ReaderPermissions revision={epoch + permRev} />}
      </details>
    </div>
  );
}
