import { useState } from "react";
import { mutate, useData } from "./resources";

const names = { NotoSerifSC: "宋体", NotoSansSC: "黑体", WenKaiSC: "霞鹜文楷" };
export default function X4Fonts({ epoch }) {
  const path = "/api/admin/x4-fonts";
  const [data, reload, error] = useData(path, epoch);
  const [pending, setPending] = useState("");
  async function cache(name) {
    setPending(name);
    await mutate(path + "/" + name, { method: "POST" }, reload);
    setPending("");
  }
  return (
    <section aria-label="X4 中文字体" className="card stack" style={{ marginTop: 16 }}>
      <div className="card-header"><h3>X4 中文阅读字体</h3><button className="btn btn-sm" onClick={reload}>刷新状态</button></div>
      <p>v0.9.18 起，在功能菜单长按下页，选「中文字体下载」。下载完成后，进入「阅读与字体选择」切换 Font Family。</p>
      {error && <p role="alert">{error}</p>}
      {!data && !error && <p>正在读取字体目录…</p>}
      <div className="card-grid">
        {data?.families.map(({ name, files }) => {
          const ready = files.every((f) => f.ready);
          return (
            <div key={name} className="card stack">
              <strong>{names[name]} · {name}</strong>
              <span className="muted">{ready ? "网关已缓存" : "需缓存到网关"} · {(files.reduce((n, f) => n + f.size, 0) / 1048576).toFixed(1)} MiB</span>
              <div className="btn-group">
                {files.map((f) => f.ready && (
                  <a key={f.name} className="btn btn-sm" download href={"/api/v1/x4/fonts/" + f.name}>
                    {f.name.split("_")[1].split(".")[0]} pt ↓
                  </a>
                ))}
                {!ready && <button className="btn btn-sm" disabled={!!pending} onClick={() => cache(name)}>
                  {pending === name ? "正在缓存…" : "缓存到网关"}
                </button>}
              </div>
            </div>
          );
        })}
      </div>
      <p className="muted">手动安装时，下载所需字号并放入 SD 卡的 /fonts/字体英文名/ 目录。网关缓存状态仅表示可下载。字体来自 <a href="https://github.com/crosspoint-reader/crosspoint-fonts/releases/tag/sd-fonts-m1-b4">CrossPoint</a>。</p>
    </section>
  );
}
