import { useState } from "react";
import { api, apiJson } from "./api";
import { useData } from "./resources";

export default function X4Pairing({ reader, epoch }) {
  const path = "/api/admin/x4-pairing";
  const id = reader.id.slice("xteink-x4:".length);
  const [data, reload, error] = useData(path, epoch);
  const [busy, setBusy] = useState(false);
  const [message, setMessage] = useState("");
  const [origin, setOrigin] = useState(location.origin);
  const status = data?.readers.find((r) => r.id === id);
  const state = status?.revoked ? "已吊销" : status?.bound ? "已配对" : "沿用共享配置";

  async function setup(e) {
    e.preventDefault();
    const form = e.currentTarget;
    const password = form.elements.password.value;
    if (!/^[!-~]{12,128}$/.test(password)) return setMessage("请使用 12 至 128 位英文、数字或符号，不含空格。");
    if (password !== form.elements.repeat.value) return setMessage("两次输入的密码不一致。");
    setBusy(true);
    try {
      await apiJson("/api/admin/secrets", "PUT", { admin_password: password });
      await apiJson("/api/admin/login", "POST", { password });
      form.reset();
      setMessage("管理员密码已设置，请妥善保管。");
      window.dispatchEvent(new Event("hub-session-changed"));
      reload();
    } catch (err) {
      setMessage(err.message);
    } finally {
      setBusy(false);
    }
  }

  async function change(revoke) {
    if (busy) return;
    if (revoke && !confirm("吊销 " + reader.name + " 的独立访问权限？此 ID 需重新配对才能同步。")) return;
    setBusy(true);
    setMessage("");
    try {
      let url;
      if (!revoke) {
        url = new URL(origin);
        if (url.protocol !== "http:" || url.username || url.password || url.pathname !== "/" ||
            url.search || url.hash || url.origin.length > 160 || ["localhost", "127.0.0.1", "[::1]"].includes(url.hostname))
          throw new Error("请填写 X4 能访问的局域网 HTTP 地址，仅含主机和端口。");
      }
      const result = await api(path + "/" + encodeURIComponent(id), { method: revoke ? "DELETE" : "POST" });
      if (!revoke) {
        const config = { gateway_url: url.origin, device_id: id, device_token: result.device_token, ota_channel: "latest" };
        const link = document.createElement("a");
        link.href = URL.createObjectURL(new Blob([JSON.stringify(config, null, 2)], { type: "application/json" }));
        link.download = "epaper-hub.json";
        link.click();
        setTimeout(() => URL.revokeObjectURL(link.href), 10000);
      }
      setMessage(revoke ? "已吊销该 ID 的凭据。" : "请备份原文件，再将新配置放入 SD 卡根目录。24 小时内重启 X4，在功能菜单长按确认同步。");
      reload();
    } catch (err) {
      setMessage(err.message);
    } finally {
      setBusy(false);
    }
  }

  return (
    <section className="stack" aria-label="独立配对">
      <strong>独立配对 · {reader.name}</strong>
      {error && <p role="alert">{error}</p>}
      {data && !data.enabled && <details>
        <summary>首次配对前，设置网关管理员密码</summary>
        <p>设置后整个管理后台都需要密码。请在可信局域网操作并保存密码。现有设备同步不受影响。</p>
        <form className="form-grid" onSubmit={setup}>
          <label>新管理员密码<input name="password" type="password" autoComplete="new-password" required minLength={12} maxLength={128} /></label>
          <label>再次输入<input name="repeat" type="password" autoComplete="new-password" required /></label>
          <button className="btn" disabled={busy}>启用后台密码保护</button>
        </form>
      </details>}
      {data?.enabled && <>
        <p>{state}{status?.pending && " · 新配置待同步"} · {id}</p>
        <label>阅读器访问地址<input value={origin} onChange={(e) => setOrigin(e.target.value)} /></label>
        <p className="muted">新文件包含本机密钥，默认使用稳定版。仅在可信局域网下载。重新生成会替换待同步文件，首次同步后旧密钥失效。</p>
        <div className="btn-group">
          <button className="btn btn-sm" disabled={busy} onClick={() => change(false)}>下载配对配置</button>
          <button className="btn btn-sm" disabled={busy} onClick={reload}>刷新状态</button>
          {(status?.pending || (status?.bound && !status.revoked)) &&
            <button className="btn btn-sm btn-danger" disabled={busy} onClick={() => change(true)}>吊销凭据</button>}
        </div>
      </>}
      <p role="status">{message}</p>
    </section>
  );
}
