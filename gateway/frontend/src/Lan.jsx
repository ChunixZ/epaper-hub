import { memo } from "react";
export default memo(function Lan() {
  return (
    <>
      <div className="card">
        <div className="card-header">
          <h3>局域网监控主机（支持本机 / SSH 密码 / SSH 私钥 / Ping）</h3>
          <div className="btn-group">
            <button
              className="btn btn-sm"
              onClick={(event) => {
                refreshHosts();
              }}
            >
              立即采集全部
            </button>
            <button
              className="btn btn-primary btn-sm"
              onClick={(event) => {
                resetHostForm();
              }}
            >
              + 新增主机
            </button>
          </div>
        </div>
        <div id="hosts-list" className="stack"></div>
      </div>

      <div className="card" style={{ marginTop: "16px" }}>
        <h3 id="host-form-title">新增 / 编辑监控主机</h3>
        <form
          id="host-form"
          className="form-grid"
          onSubmit={(event) => {
            saveHost(event);
          }}
        >
          <input type="hidden" id="hf-id" />
          <label>
            名称
            <input id="hf-name" required placeholder="如：主路由 / NAS" />
          </label>
          <label>
            IP 地址
            <input id="hf-ip" required placeholder="192.0.2.20" />
          </label>
          <label>
            SSH 端口
            <input id="hf-port" type="number" defaultValue="22" />
          </label>
          <label>
            采集类型
            <select id="hf-type">
              <option value="ssh_linux">SSH (Linux / OpenWrt)</option>
              <option value="local">树莓派本机 (/proc)</option>
              <option value="ping">纯 Ping 延迟</option>
            </select>
          </label>
          <label>
            SSH 用户名
            <input id="hf-user" defaultValue="root" />
          </label>
          <label>
            认证方式
            <select
              id="hf-auth"
              onChange={(event) => {
                toggleSecretInput();
              }}
            >
              <option value="password">SSH 密码</option>
              <option value="key">SSH 私钥 (PEM/Ed25519)</option>
              <option value="none">免认证 (本机/Ping)</option>
            </select>
          </label>
          <label className="span-2" id="hf-secret-wrap">
            密码或私钥（编辑时留空则保留原密文，Fernet 加密存储）
            <textarea
              id="hf-secret"
              rows="3"
              placeholder="输入 SSH 密码，或粘贴 -----BEGIN OPENSSH PRIVATE KEY-----"
            ></textarea>
          </label>
          <label>
            监控网卡
            <input id="hf-iface" defaultValue="eth0" placeholder="eth0 / br-lan / auto" />
          </label>
          <label>
            磁盘挂载点
            <input id="hf-mount" defaultValue="/" placeholder="/ 或 /mnt/data" />
          </label>
          <label>
            mihomo API（选填）
            <input id="hf-mihomo" placeholder="http://192.0.2.20:9090" />
          </label>
          <label>
            排序
            <input id="hf-order" type="number" defaultValue="0" />
          </label>
          <label>
            CPU 告警阈值 %<input id="hf-cpuw" type="number" defaultValue="85" />
          </label>
          <label>
            温度告警阈值 °C
            <input id="hf-tempw" type="number" defaultValue="75" />
          </label>
          <label>
            磁盘告警阈值 %<input id="hf-dskw" type="number" defaultValue="90" />
          </label>
          <div className="check-row">
            <label className="inline">
              <input type="checkbox" id="hf-docker" /> 采集 Docker 容器数
            </label>
            <label className="inline">
              <input type="checkbox" id="hf-epd" defaultChecked /> 显示到墨水屏
            </label>
          </div>
          <div className="span-2 btn-group">
            <button
              type="button"
              className="btn"
              onClick={(event) => {
                testHostForm();
              }}
            >
              测试 SSH 连接
            </button>
            <button type="submit" className="btn btn-primary">
              加密保存主机
            </button>
          </div>
        </form>
        <pre id="host-test-out" className="code-out hidden"></pre>
      </div>
    </>
  );
});
