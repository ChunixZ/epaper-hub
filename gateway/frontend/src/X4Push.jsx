import { useEffect, useState } from "react";
import { api } from "./api";
import { date, useData } from "./resources";

const states = {
  idle: "暂无下发记录",
  queued: "等待连接，最多保留 10 分钟",
  sent: "已发送，等待 X4 确认",
  applied: "X4 已确认刷新",
  uncached: "已刷新，缓存写入失败",
  failed: "本次更新失败，请在 X4 手动刷新",
  expired: "未收到确认，已超时",
};

export default function X4Push({ reader, path, epoch, disabled }) {
  const [data, reload, error] = useData(path, epoch);
  const [pending, wait] = useState(false);
  const [failure, fail] = useState("");
  useEffect(() => {
    const timer = setInterval(() => {
      if (!document.hidden) reload();
    }, 4000);
    return () => clearInterval(timer);
  }, [path]);
  async function send() {
    wait(true);
    fail("");
    try {
      await api(path, { method: "POST" });
      reload();
    } catch (err) {
      fail(err.message);
    } finally {
      wait(false);
    }
  }
  const outdated = !data?.online && reader.fw_release && reader.fw_release < 8;
  return (
    <div className="info-box x4-push">
      <div>
        <strong>
          {error ? "连接状态未知" : !data ? "正在读取…" : data.online ? "推送已连接" : "推送未连接"}
        </strong>
        <div aria-live="polite">
          {failure || error || (outdated ? "请升级至 v0.9.10 再刷新看板" : states[data?.state])}
        </div>
        {data?.confirmed_at > 0 && <span className="muted">上次确认 {date(data.confirmed_at)}</span>}
      </div>
      <button
        className="btn btn-sm"
        disabled={pending || disabled || !!outdated || !data || !!error}
        onClick={send}
      >
        {pending ? "请求中…" : "立即下发"}
      </button>
    </div>
  );
}
