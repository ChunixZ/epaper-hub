import { useState } from "react";
import { toast } from "./api";
import { date, mutate, useData } from "./resources";

const versionLabel = (m) => m?.version || (m ? "r" + m.release : "未发布");
function Publish({ x4, reload, path, current }) {
  const [busy, set] = useState(false);
  async function publish(e) {
    e.preventDefault();
    const form = e.currentTarget,
      fd = new FormData(form);
    set(true);
    try {
      let version;
      const image = fd.get("file");
      if (image.size < 65536 || image.size > (x4 ? 0x640000 : 0x1f0000)) throw Error("镜像大小不符合要求");
      const bytes = await image.arrayBuffer();
      const header = new DataView(bytes);
      if (header.getUint8(0) !== 233 || header.getUint16(12, true) !== (x4 ? 5 : 9))
        throw Error("镜像芯片与目标机型不符");
      let digest = "";
      if (crypto.subtle)
        digest = Array.from(new Uint8Array(await crypto.subtle.digest("SHA-256", bytes)), (b) =>
          b.toString(16).padStart(2, "0"),
        ).join("");
      const target = fd.get("target");
      const from = x4 ? versionLabel(current?.[target]) : current?.version;
      if (x4) {
        const file = fd.get("manifest");
        if (file.size > 4096) throw Error("清单过大");
        const raw = await file.text();
        const m = JSON.parse(raw);
        if (m.size !== image.size || (digest && digest !== m.sha256))
          throw Error("镜像与清单的大小或 SHA-256 不一致");
        version = versionLabel(m);
        fd.set("manifest", raw);
      }
      if (!x4) {
        const field = (offset) => new TextDecoder().decode(bytes.slice(offset, offset + 32)).split("\0")[0];
        version = field(48);
        if (!/^v\d+\.\d+\.\d+$/.test(version) || field(80) !== "epaper_hub_v1")
          throw Error("无法识别微雪固件版本或项目名");
        fd.set("version", version);
      }
      const review = [
        x4 ? "X4 · ESP32-C3" : "微雪 1.54 · ESP32-S3",
        target === "beta" ? "测试版" : "稳定版",
        (from || "未发布") + " → " + version,
        image.name + " · " + image.size + " B",
        "芯片匹配 · " + (digest ? "SHA-256 " + digest : "等待网关计算 SHA-256"),
        x4 ? "网关验签通过后发布，继续吗？" : "确认发布？",
      ];
      if (!confirm(review.join("\n"))) return;
      if (await mutate(path, { method: "POST", body: fd }, reload)) form.reset();
    } catch (err) {
      toast(err.message);
    } finally {
      set(false);
    }
  }
  return (
    <form className="form-grid" onSubmit={publish}>
      {x4 ? (
        <>
          <label>
            发布渠道
            <select name="target">
              <option value="beta">测试版</option>
              <option value="latest">稳定版</option>
            </select>
          </label>
          <label>
            签名清单 (latest.json)
            <input name="manifest" type="file" accept=".json" required />
          </label>
        </>
      ) : (
        <>
          <p className="muted">从镜像自动读取固件版本，发布前核对版本和机型。</p>
          <label>
            更新说明
            <input name="notes" maxLength={160} />
          </label>
        </>
      )}
      <label className="span-2">
        应用镜像 (.bin)
        <input type="file" name="file" accept=".bin" required />
      </label>
      <div>
        <button className="btn btn-primary" disabled={busy}>
          {busy ? "正在校验…" : x4 ? "验签并发布 X4 固件" : "发布微雪固件"}
        </button>
      </div>
    </form>
  );
}
export default function Releases({ epoch }) {
  const base = "/api/admin/ota",
    path = base + "/xteink-x4";
  const [wave, refreshWave, wErr] = useData(base, epoch);
  const [x4, refreshX4, xErr] = useData(path, epoch);
  const [diag, refreshDiag, dErr] = useData("/api/admin/diag/logs", epoch);
  const [backups, refreshBackups, bErr] = useData("/api/admin/backups", epoch);
  const [backingUp, setBackingUp] = useState(false);

  async function runBackupNow() {
    setBackingUp(true);
    try {
      await mutate("/api/admin/backups/run", { method: "POST" }, refreshBackups, "已生成新备份");
    } finally {
      setBackingUp(false);
    }
  }
  return (
    <div className="stack">
      <section className="card">
        <div className="card-header">
          <h3>Xteink X4</h3>
          <span className="muted">ESP32-C3 · ECDSA P-256</span>
        </div>
        <p>
          稳定版 <strong>{x4 ? versionLabel(x4.latest) : "—"}</strong>　测试版{" "}
          <strong>{x4 ? versionLabel(x4.beta) : "—"}</strong>
        </p>
        <details>
          <summary>发布记录 ({x4?.history.length || 0})</summary>
          {x4?.history.map((m) => (
            <p key={m.release}>
              {versionLabel(m)} · {m.size} B · SHA-256 <code>{m.sha256}</code>
            </p>
          ))}
        </details>
        <p className="muted">选择同一次打包生成的清单和镜像。r1 和 r2 只检查稳定版。私钥保留在开发机。</p>
        {xErr ? (
          <p role="alert">读取失败 · {xErr}</p>
        ) : (
          x4 && <Publish x4 current={x4} path={path} reload={refreshX4} />
        )}
      </section>
      <section className="card">
        <div className="card-header">
          <h3>微雪 1.54</h3>
          {wave?.available && (
            <button
              className="btn btn-danger"
              onClick={() => confirm("清除微雪固件？") && mutate(base, { method: "DELETE" }, refreshWave)}
            >
              清除微雪固件
            </button>
          )}
        </div>
        {wave?.available ? (
          <p>
            {wave.version} · {wave.filename} · {wave.size} B · {date(wave.uploaded_at)}
            <br />
            <code>{wave.sha256}</code>
            <br />
            {wave.notes}
          </p>
        ) : (
          <p className="muted">ESP32-S3 · 单槽最大 1.94 MiB</p>
        )}
        {wErr ? (
          <p role="alert">读取失败 · {wErr}</p>
        ) : (
          wave && <Publish current={wave} path={base + "/upload"} reload={refreshWave} />
        )}
      </section>
      <section className="card">
        <div className="card-header">
          <h3>自动备份（SQLite 与 OTA 台账）</h3>
          <button type="button" className="btn btn-sm" disabled={backingUp} onClick={runBackupNow}>
            {backingUp ? "备份中…" : "立即备份"}
          </button>
        </div>
        <p className="muted">每日 03:15 自动执行 SQLite 一致性在线备份并打包 OTA 版本台账与签名清单，滚动保留最近 7 份。</p>
        {bErr ? (
          <p role="alert">读取失败 · {bErr}</p>
        ) : backups && !backups.backups.length ? (
          <span className="muted">暂无备份记录</span>
        ) : (
          backups?.backups.map((b) => (
            <div key={b.filename} className="row-card">
              <strong style={{ overflowWrap: "anywhere" }}>{b.filename}</strong>
              <span className="muted">
                {(b.size_bytes / 1048576).toFixed(2)} MiB · {date(b.mtime)}
              </span>
            </div>
          ))
        )}
      </section>
      <section className="card">
        <div className="card-header">
          <h3>微雪诊断日志</h3>
          <button
            className="btn btn-sm"
            onClick={() =>
              confirm("清空诊断日志？") && mutate("/api/admin/diag/logs", { method: "DELETE" }, refreshDiag)
            }
          >
            清空日志
          </button>
        </div>
        {dErr ? (
          <p role="alert">读取失败 · {dErr}</p>
        ) : (
          diag && !diag.logs.length && <span className="muted">暂无诊断记录</span>
        )}
        {diag?.logs.map((d) => (
          <details key={d.id}>
            <summary>
              {date(d.ts)} · {d.fw_ver} · {d.rst_name} · {d.crash_stage} · WDT {d.wdt_count} / Panic{" "}
              {d.panic_count}
            </summary>
            <p>
              boot #{d.boot_seq} · mode {d.mode} · {d.bat_v}V ({d.bat_pct}%) · Heap {d.heap_free} / PSRAM{" "}
              {d.psram_free}
            </p>
            <pre className="code-out">{d.events?.join("\n")}</pre>
          </details>
        ))}
      </section>
    </div>
  );
}
