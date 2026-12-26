import { useState } from "react";
import { api, apiJson, toast } from "./api";
import { useData } from "./resources";

const emptyHost = () => ({
  id: null,
  name: "",
  ip: "",
  port: 22,
  host_type: "ssh_linux",
  username: "root",
  auth_type: "password",
  secret: "",
  net_iface: "eth0",
  disk_mount: "/",
  mihomo_url: "",
  sort_order: 0,
  cpu_warn: 85,
  temp_warn: 75,
  disk_warn: 90,
  check_docker: false,
  show_on_epd: true,
});

export default function Lan({ epoch, onChanged }) {
  const [data, reload, error] = useData("/api/admin/hosts", epoch);
  const [form, setForm] = useState(emptyHost);
  const [busy, setBusy] = useState(false);
  const [testOut, setTestOut] = useState("");
  const hosts = data?.hosts || [];

  const update = (patch) => setForm((f) => ({ ...f, ...patch }));

  function editHost(h) {
    setForm({
      id: h.id,
      name: h.name || "",
      ip: h.ip || "",
      port: h.port || 22,
      host_type: h.host_type || "ssh_linux",
      username: h.username || "root",
      auth_type: h.auth_type || "password",
      secret: "",
      net_iface: h.net_iface || "eth0",
      disk_mount: h.disk_mount || "/",
      mihomo_url: h.mihomo_url || "",
      sort_order: h.sort_order || 0,
      cpu_warn: h.cpu_warn || 85,
      temp_warn: h.temp_warn || 75,
      disk_warn: h.disk_warn || 90,
      check_docker: !!h.check_docker,
      show_on_epd: !!h.show_on_epd,
    });
    setTestOut("");
  }

  function payload() {
    return {
      id: form.id || undefined,
      name: form.name.trim(),
      ip: form.ip.trim(),
      port: Number(form.port || 22),
      host_type: form.host_type,
      username: form.username.trim(),
      auth_type: form.auth_type,
      secret: form.secret,
      net_iface: form.net_iface.trim(),
      disk_mount: form.disk_mount.trim(),
      mihomo_url: form.mihomo_url.trim(),
      sort_order: Number(form.sort_order || 0),
      cpu_warn: Number(form.cpu_warn || 85),
      temp_warn: Number(form.temp_warn || 75),
      disk_warn: Number(form.disk_warn || 90),
      check_docker: !!form.check_docker,
      show_on_epd: !!form.show_on_epd,
    };
  }

  async function saveHost(e) {
    e.preventDefault();
    setBusy(true);
    try {
      const body = payload();
      if (body.id) await apiJson(`/api/admin/hosts/${body.id}`, "PUT", body);
      else await apiJson("/api/admin/hosts", "POST", body);
      toast("主机已加密保存");
      setForm(emptyHost());
      reload();
      onChanged?.();
    } catch (err) {
      toast("保存失败: " + err.message);
    } finally {
      setBusy(false);
    }
  }

  async function deleteHost(id) {
    if (!confirm("确认删除此监控主机？")) return;
    setBusy(true);
    try {
      await api(`/api/admin/hosts/${id}`, { method: "DELETE" });
      toast("已删除");
      if (form.id === id) setForm(emptyHost());
      reload();
      onChanged?.();
    } catch (err) {
      toast("删除失败: " + err.message);
    } finally {
      setBusy(false);
    }
  }

  async function testHost() {
    setBusy(true);
    setTestOut("正在测试连接与采集指标...");
    try {
      const res = await apiJson("/api/admin/hosts/test", "POST", payload());
      setTestOut(JSON.stringify(res, null, 2));
    } catch (err) {
      setTestOut("测试失败: " + err.message);
    } finally {
      setBusy(false);
    }
  }

  async function refreshAll() {
    setBusy(true);
    try {
      await api("/api/admin/hosts/refresh", { method: "POST" });
      toast("已重新采集全部主机");
      reload();
      onChanged?.();
    } catch (err) {
      toast("采集失败: " + err.message);
    } finally {
      setBusy(false);
    }
  }

  return (
    <div className="stack">
      <div className="card">
        <div className="card-header">
          <h3>局域网监控主机（支持本机 / SSH 密码 / SSH 私钥 / Ping）</h3>
          <div className="btn-group">
            <button type="button" className="btn btn-sm" disabled={busy} onClick={refreshAll}>
              立即采集全部
            </button>
            <button type="button" className="btn btn-primary btn-sm" onClick={() => setForm(emptyHost())}>
              + 新增主机
            </button>
          </div>
        </div>
        {error && <p role="alert">{error}</p>}
        <div className="stack">
          {!hosts.length ? (
            <div className="muted">暂无监控主机</div>
          ) : (
            hosts.map((h) => {
              const lv = h.live || {};
              const hasAlert = (lv.alerts || []).length > 0;
              const stats = lv.online
                ? `CPU ${lv.cpu_pct ?? "-"}% (${lv.temp_c ?? "-"}°C) · MEM ${lv.mem_pct ?? "-"}% · DSK ${lv.disk_pct ?? "-"}% · ↓${lv.net_rx_mbps ?? 0}M ↑${lv.net_tx_mbps ?? 0}M · Docker ${lv.docker_ok ?? "-"}/${lv.docker_total ?? "-"}`
                : `离线 / ${lv.error || "等待采集"}`;
              return (
                <div key={h.id} className={"row-card" + (hasAlert ? " alert" : "")}>
                  <div>
                    <div>
                      <strong>{h.name}</strong> ({h.ip}:{h.port}){" "}
                      <span className="muted">
                        [{h.host_type} / {h.auth_type}] {h.show_on_epd ? "✓屏显" : ""}
                      </span>
                    </div>
                    <div className="muted" style={{ marginTop: 4 }}>
                      {stats}
                    </div>
                  </div>
                  <div className="btn-group">
                    <button type="button" className="btn btn-sm" onClick={() => editHost(h)}>
                      编辑
                    </button>
                    <button
                      type="button"
                      className="btn btn-sm btn-danger"
                      disabled={busy}
                      onClick={() => deleteHost(h.id)}
                    >
                      删除
                    </button>
                  </div>
                </div>
              );
            })
          )}
        </div>
      </div>

      <div className="card">
        <h3>{form.id ? `编辑主机: ${form.name}` : "新增监控主机"}</h3>
        <form className="form-grid" onSubmit={saveHost}>
          <label>
            名称
            <input required value={form.name} placeholder="如：主路由 / NAS" onChange={(e) => update({ name: e.target.value })} />
          </label>
          <label>
            IP 地址
            <input required value={form.ip} placeholder="192.0.2.20" onChange={(e) => update({ ip: e.target.value })} />
          </label>
          <label>
            SSH 端口
            <input type="number" value={form.port} onChange={(e) => update({ port: e.target.value })} />
          </label>
          <label>
            采集类型
            <select value={form.host_type} onChange={(e) => update({ host_type: e.target.value })}>
              <option value="ssh_linux">SSH (Linux / OpenWrt)</option>
              <option value="local">树莓派本机 (/proc)</option>
              <option value="ping">纯 Ping 延迟</option>
            </select>
          </label>
          <label>
            SSH 用户名
            <input value={form.username} onChange={(e) => update({ username: e.target.value })} />
          </label>
          <label>
            认证方式
            <select value={form.auth_type} onChange={(e) => update({ auth_type: e.target.value })}>
              <option value="password">SSH 密码</option>
              <option value="key">SSH 私钥 (PEM/Ed25519)</option>
              <option value="none">免认证 (本机/Ping)</option>
            </select>
          </label>
          {form.auth_type !== "none" && (
            <label className="span-2">
              密码或私钥（编辑时留空则保留原密文，Fernet 加密存储）
              <textarea
                rows="3"
                value={form.secret}
                placeholder="输入 SSH 密码，或粘贴 -----BEGIN OPENSSH PRIVATE KEY-----"
                onChange={(e) => update({ secret: e.target.value })}
              />
            </label>
          )}
          <label>
            监控网卡
            <input value={form.net_iface} placeholder="eth0 / br-lan / auto" onChange={(e) => update({ net_iface: e.target.value })} />
          </label>
          <label>
            磁盘挂载点
            <input value={form.disk_mount} placeholder="/ 或 /mnt/data" onChange={(e) => update({ disk_mount: e.target.value })} />
          </label>
          <label>
            mihomo API（选填）
            <input value={form.mihomo_url} placeholder="http://192.0.2.20:9090" onChange={(e) => update({ mihomo_url: e.target.value })} />
          </label>
          <label>
            排序
            <input type="number" value={form.sort_order} onChange={(e) => update({ sort_order: e.target.value })} />
          </label>
          <label>
            CPU 告警阈值 %
            <input type="number" value={form.cpu_warn} onChange={(e) => update({ cpu_warn: e.target.value })} />
          </label>
          <label>
            温度告警阈值 °C
            <input type="number" value={form.temp_warn} onChange={(e) => update({ temp_warn: e.target.value })} />
          </label>
          <label>
            磁盘告警阈值 %
            <input type="number" value={form.disk_warn} onChange={(e) => update({ disk_warn: e.target.value })} />
          </label>
          <div className="check-row">
            <label className="inline">
              <input type="checkbox" checked={form.check_docker} onChange={(e) => update({ check_docker: e.target.checked })} /> 采集 Docker 容器数
            </label>
            <label className="inline">
              <input type="checkbox" checked={form.show_on_epd} onChange={(e) => update({ show_on_epd: e.target.checked })} /> 显示到墨水屏
            </label>
          </div>
          <div className="span-2 btn-group">
            <button type="button" className="btn" disabled={busy} onClick={testHost}>
              测试 SSH 连接
            </button>
            <button type="submit" className="btn btn-primary" disabled={busy}>
              加密保存主机
            </button>
          </div>
        </form>
        {testOut && <pre className="code-out">{testOut}</pre>}
      </div>
    </div>
  );
}
