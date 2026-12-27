import { useEffect, useState } from "react";
import { api, apiJson, toast } from "./api";
import { date, useData } from "./resources";
import Sparkline from "./Sparkline";

function AlertNotifierCard({ epoch }) {
  const [open, setOpen] = useState(false);
  const [data, reload, error] = useData("/api/admin/notifications", epoch, open);
  const [cfg, setCfg] = useState({
    enabled: false,
    notify_recovery: true,
    cooldown_min: 30,
    low_battery_pct: 20,
    bark_group: "ePaperHub",
    telegram_chat_id: "",
    bark_url: "",
    telegram_bot_token: "",
    webhook_url: "",
  });
  const [busy, setBusy] = useState(false);
  const [testResult, setTestResult] = useState("");

  useEffect(() => {
    if (!data) return;
    setCfg((prev) => ({
      ...prev,
      enabled: !!data.enabled,
      notify_recovery: data.notify_recovery !== false,
      cooldown_min: data.cooldown_min ?? 30,
      low_battery_pct: data.low_battery_pct ?? 20,
      bark_group: data.bark_group || "ePaperHub",
      telegram_chat_id: data.telegram_chat_id || "",
    }));
  }, [data]);

  async function save(e) {
    e.preventDefault();
    setBusy(true);
    try {
      await apiJson("/api/admin/notifications", "PUT", {
        enabled: cfg.enabled,
        notify_recovery: cfg.notify_recovery,
        cooldown_min: Number(cfg.cooldown_min || 30),
        low_battery_pct: Number(cfg.low_battery_pct || 0),
        bark_group: cfg.bark_group,
        telegram_chat_id: cfg.telegram_chat_id,
        bark_url: cfg.bark_url.trim() || undefined,
        telegram_bot_token: cfg.telegram_bot_token.trim() || undefined,
        webhook_url: cfg.webhook_url.trim() || undefined,
      });
      setCfg((prev) => ({ ...prev, bark_url: "", telegram_bot_token: "", webhook_url: "" }));
      toast("告警推送配置已加密保存");
      reload();
    } catch (err) {
      toast("保存失败: " + err.message);
    } finally {
      setBusy(false);
    }
  }

  async function clearSecret(field) {
    setBusy(true);
    try {
      await apiJson("/api/admin/notifications", "PUT", { [field]: true });
      toast("已清除该推送渠道");
      reload();
    } catch (err) {
      toast(err.message);
    } finally {
      setBusy(false);
    }
  }

  async function sendTest() {
    setBusy(true);
    setTestResult("正在发送测试推送…");
    try {
      const res = await api("/api/admin/notifications/test", { method: "POST" });
      setTestResult(JSON.stringify(res, null, 2));
      toast(res.ok ? "测试推送已发送" : res.error || "推送未成功");
      reload();
    } catch (err) {
      setTestResult("发送失败: " + err.message);
    } finally {
      setBusy(false);
    }
  }

  return (
    <details className="card" onToggle={(e) => setOpen(e.currentTarget.open)}>
      <summary>主动告警推送（Bark / Telegram / Webhook）</summary>
      <p className="muted" style={{ marginTop: 8 }}>
        主机离线/高负载/容器异常，以及微雪/X4 低电量时由树莓派直接推送通知，无需手机打开 App。密钥采用 Fernet 加密存储。
      </p>
      {error && <p role="alert">{error}</p>}
      {data && (
        <form className="form-grid" onSubmit={save}>
          <div className="span-2 check-row">
            <label className="inline">
              <input
                type="checkbox"
                checked={cfg.enabled}
                onChange={(e) => setCfg((c) => ({ ...c, enabled: e.target.checked }))}
              />{" "}
              启用后台主动推送
            </label>
            <label className="inline">
              <input
                type="checkbox"
                checked={cfg.notify_recovery}
                onChange={(e) => setCfg((c) => ({ ...c, notify_recovery: e.target.checked }))}
              />{" "}
              故障恢复后发送恢复通知
            </label>
          </div>
          <label>
            防抖冷却时长 (分)
            <input
              type="number"
              min="5"
              max="1440"
              value={cfg.cooldown_min}
              onChange={(e) => setCfg((c) => ({ ...c, cooldown_min: e.target.value }))}
            />
          </label>
          <label>
            墨水屏低电量提醒阈值 %（0 关闭）
            <input
              type="number"
              min="0"
              max="50"
              value={cfg.low_battery_pct}
              onChange={(e) => setCfg((c) => ({ ...c, low_battery_pct: e.target.value }))}
            />
          </label>
          <label>
            Bark 推送地址 <span className="muted">{data.has_bark_url ? "(已配置 ✓)" : "(未配置)"}</span>
            <input
              type="password"
              value={cfg.bark_url}
              placeholder="https://api.day.app/你的Key（留空保持原配置）"
              onChange={(e) => setCfg((c) => ({ ...c, bark_url: e.target.value }))}
            />
          </label>
          <label>
            Bark 分组名
            <input
              value={cfg.bark_group}
              placeholder="ePaperHub"
              onChange={(e) => setCfg((c) => ({ ...c, bark_group: e.target.value }))}
            />
          </label>
          <label>
            Telegram Bot Token <span className="muted">{data.has_telegram_token ? "(已配置 ✓)" : "(未配置)"}</span>
            <input
              type="password"
              value={cfg.telegram_bot_token}
              placeholder="123456:ABC...（留空保持原配置）"
              onChange={(e) => setCfg((c) => ({ ...c, telegram_bot_token: e.target.value }))}
            />
          </label>
          <label>
            Telegram Chat ID
            <input
              value={cfg.telegram_chat_id}
              placeholder="如 123456789"
              onChange={(e) => setCfg((c) => ({ ...c, telegram_chat_id: e.target.value }))}
            />
          </label>
          <label className="span-2">
            通用 Webhook URL <span className="muted">{data.has_webhook_url ? "(已配置 ✓)" : "(未配置)"}</span>
            <input
              type="password"
              value={cfg.webhook_url}
              placeholder="飞书 / 钉钉 / 企业微信 / ntfy / Home Assistant Webhook（留空保持）"
              onChange={(e) => setCfg((c) => ({ ...c, webhook_url: e.target.value }))}
            />
          </label>
          <div className="span-2 btn-group" style={{ flexWrap: "wrap" }}>
            <button type="submit" className="btn btn-primary" disabled={busy}>
              保存推送配置
            </button>
            <button type="button" className="btn" disabled={busy} onClick={sendTest}>
              发送测试通知
            </button>
            {data.has_bark_url && (
              <button type="button" className="btn btn-sm btn-danger" disabled={busy} onClick={() => clearSecret("clear_bark_url")}>
                清除 Bark
              </button>
            )}
            {data.has_telegram_token && (
              <button type="button" className="btn btn-sm btn-danger" disabled={busy} onClick={() => clearSecret("clear_telegram_token")}>
                清除 Telegram
              </button>
            )}
            {data.has_webhook_url && (
              <button type="button" className="btn btn-sm btn-danger" disabled={busy} onClick={() => clearSecret("clear_webhook_url")}>
                清除 Webhook
              </button>
            )}
          </div>
        </form>
      )}
      {testResult && <pre className="code-out">{testResult}</pre>}
      {!!data?.history?.length && (
        <div className="stack" style={{ marginTop: 12 }}>
          <strong>最近推送记录</strong>
          {data.history.slice(0, 6).map((item, idx) => (
            <div key={`${item.ts}-${idx}`} className="row-card">
              <div>
                <strong>{item.title}</strong> <span className="muted">{date(item.ts)}</span>
                <div className="muted" style={{ marginTop: 2 }}>{item.body}</div>
              </div>
              <span className={"badge" + (item.ok ? "" : " pending")}>{item.ok ? "成功" : "失败"}</span>
            </div>
          ))}
        </div>
      )}
    </details>
  );
}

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
  const [histHostId, setHistHostId] = useState(0);
  const [histData, , histErr] = useData(histHostId ? `/api/admin/hosts/${histHostId}/history?hours=24` : "", epoch, !!histHostId);
  const [eventsOpen, setEventsOpen] = useState(false);
  const [eventsData, reloadEvents] = useData("/api/admin/hosts/events?limit=30", epoch, eventsOpen);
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
                    <button
                      type="button"
                      className="btn btn-sm"
                      onClick={() => setHistHostId(histHostId === h.id ? 0 : h.id)}
                    >
                      {histHostId === h.id ? "收起曲线" : "24h 曲线"}
                    </button>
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
        {histHostId > 0 && (
          <div style={{ marginTop: 12 }}>
            <div className="muted" style={{ marginBottom: 6 }}>
              主机 #{histHostId} 近 24 小时采样曲线（每 5 分钟记录 1 次）
            </div>
            {histErr && <p role="alert">{histErr}</p>}
            <div className="stat-grid">
              <Sparkline title="CPU 使用率" points={histData?.points || []} valueKey="cpu_pct" unit="%" color="#2563eb" decimals={1} />
              <Sparkline title="主机温度" points={histData?.points || []} valueKey="temp_c" unit="°C" color="#d97706" decimals={1} />
              <Sparkline title="内存使用率" points={histData?.points || []} valueKey="mem_pct" unit="%" color="#16a34a" decimals={1} />
            </div>
          </div>
        )}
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

      <details className="card" onToggle={(e) => setEventsOpen(e.currentTarget.open)}>
        <summary>主机状态与告警事件时间线</summary>
        <div className="btn-group" style={{ marginTop: 8, marginBottom: 8 }}>
          <button type="button" className="btn btn-sm" onClick={reloadEvents}>
            刷新记录
          </button>
        </div>
        {eventsData?.events?.length ? (
          <div className="stack">
            {eventsData.events.map((ev) => (
              <div key={ev.id} className="muted">
                {date(ev.ts)} · <strong>[{ev.kind}]</strong> {ev.message}
              </div>
            ))}
          </div>
        ) : (
          <div className="muted">暂无上下线或指标告警变更记录</div>
        )}
      </details>

      <AlertNotifierCard epoch={epoch} />
    </div>
  );
}
