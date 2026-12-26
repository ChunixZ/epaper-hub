import { useRef, useState } from "react";
import { api, apiJson, toast } from "./api";
import { useData, mutate } from "./resources";

function X4Frame({ revision }) {
  const endpoint = "/api/admin/x4-frame";
  const [data, reload, error] = useData(endpoint, revision);
  const [draft, setDraft] = useState(null);
  const [saving, busy] = useState(false);
  const [saved, show] = useState(false);
  const config = draft ?? data?.config;
  function change(fields) {
    setDraft({ ...config, ...fields });
    show(false);
  }
  async function save() {
    busy(true);
    try {
      if (
        await mutate(
          endpoint,
          { method: "PUT", headers: { "Content-Type": "application/json" }, body: JSON.stringify(config) },
          reload,
        )
      ) {
        show(true);
        setDraft(null);
      }
    } finally {
      busy(false);
    }
  }
  return (
    <section className="card" aria-label="X4 电子相框">
      <div className="card-header">
        <h3>X4 电子相框</h3>
        <span className="muted">480 × 800 · 适用于全部 X4</span>
      </div>
      {error && <p role="alert">{error}</p>}
      {data && (
        <>
          <div
            style={{
              display: "grid",
              gridTemplateColumns: "repeat(auto-fit, minmax(min(100%, 180px), 1fr))",
              gap: "12px",
            }}
          >
            <label>
              全屏轮播
              <select
                style={{ width: "100%" }}
                disabled={saving}
                value={config.minutes}
                onChange={(e) => change({ minutes: Number(e.target.value) })}
              >
                {[0, 1, 5, 15, 30, 60].map((n) => (
                  <option key={n} value={n}>
                    {n ? "每 " + n + " 分钟" : "手动翻页"}
                  </option>
                ))}
              </select>
            </label>
            <label>
              画面适配
              <select
                style={{ width: "100%" }}
                disabled={saving}
                value={config.fit}
                onChange={(e) => change({ fit: e.target.value })}
              >
                <option value="contain">保留整张照片，留白</option>
                <option value="cover">铺满屏幕，居中裁切</option>
              </select>
            </label>
            <label>
              待机壁纸
              <select
                style={{ width: "100%" }}
                disabled={saving}
                value={config.wallpaper}
                onChange={(e) => change({ wallpaper: e.target.value })}
              >
                <option value="">沿用 CrossPoint 设置</option>
                {data.photos.map((p) => (
                  <option key={p.id} value={p.id}>
                    {p.title}
                  </option>
                ))}
              </select>
            </label>
          </div>
          <p className="muted">
            保存后在 X4 的电子相框预览页长按确认同步。短按确认全屏，按返回退出。长时间轮播建议接入 USB。
          </p>
          {config.wallpaper && (
            <p>待机时照片会留在屏幕上。关闭或换图后需再次同步，快速恢复和透明模式优先。</p>
          )}
          <div className="btn-group">
            <button
              type="button"
              className="btn btn-primary"
              disabled={!draft || saving || !!error}
              onClick={save}
            >
              保存相框设置
            </button>
            <button
              type="button"
              className="btn"
              disabled={saving}
              onClick={() => {
                setDraft(null);
                show(false);
                reload();
              }}
            >
              重新读取
            </button>
          </div>
          {saved && <p role="status">已保存，请在 X4 相框页长按确认同步。</p>}
        </>
      )}
    </section>
  );
}

export default function Photos({ overview, epoch, onChanged }) {
  const [data, reload, error] = useData("/api/admin/photos", epoch);
  const [dither, setDither] = useState("atkinson");
  const [contrast, setContrast] = useState("1.15");
  const [busy, setBusy] = useState(false);
  const [starterBusy, setStarterBusy] = useState(false);
  const [frameRev, bumpFrame] = useState(0);
  const [orderOverride, setOrderOverride] = useState(null);
  const fileRef = useRef(null);

  const photos = orderOverride ?? data?.photos ?? [];
  const standbyPhotos = data?.standby_photos || (data?.standby_photo ? [data.standby_photo] : []);
  const intervalMin = Number(data?.photo_interval_min ?? overview?.settings?.display?.photo_interval_min ?? 0);

  function refreshAll() {
    setOrderOverride(null);
    reload();
    bumpFrame((n) => n + 1);
    onChanged?.();
  }

  async function savePhotoInterval(val) {
    const mins = Number(val || 0);
    try {
      const d = { ...(overview?.settings?.display || {}), photo_interval_min: mins };
      await apiJson("/api/admin/settings/display", "PUT", { value: d });
      toast(mins ? `相框自动轮播已设为每 ${mins} 分钟（设备同步后生效）` : "相框已改为手动切换");
      refreshAll();
    } catch (err) {
      toast(err.message);
    }
  }

  async function toggleStandby(file) {
    const list = [...standbyPhotos];
    const idx = list.indexOf(file);
    if (idx >= 0) list.splice(idx, 1);
    else list.push(file);
    try {
      const d = {
        ...(overview?.settings?.display || {}),
        standby_photos: list,
        standby_photo: list[0] || "",
      };
      await apiJson("/api/admin/settings/display", "PUT", { value: d });
      toast(
        idx >= 0
          ? `已移出关机轮播（剩余 ${list.length} 张）`
          : `已加入关机轮播（共 ${list.length} 张，每次关机自动轮换）`,
      );
      refreshAll();
    } catch (err) {
      toast(err.message);
    }
  }

  async function uploadPhotos() {
    const files = Array.from(fileRef.current?.files || []);
    if (!files.length) return toast("请先选择图片");
    setBusy(true);
    try {
      for (const f of files) {
        const fd = new FormData();
        fd.append("file", f);
        fd.append("dither", dither);
        fd.append("contrast", contrast);
        await api("/api/admin/photos/upload", { method: "POST", body: fd, timeoutMs: 60000 });
      }
      if (fileRef.current) fileRef.current.value = "";
      toast(`已生成 ${files.length} 张 1-bit 相框图片`);
      refreshAll();
    } catch (err) {
      toast(err.message);
    } finally {
      setBusy(false);
    }
  }

  async function installStarter() {
    setStarterBusy(true);
    try {
      const res = await api("/api/admin/photos/starter", { method: "POST", timeoutMs: 60000 });
      toast(`精选黑白封面已就绪，共 ${res.total_photos} 张图片！`);
      refreshAll();
    } catch (err) {
      toast("失败: " + err.message);
    } finally {
      setStarterBusy(false);
    }
  }

  async function renamePhoto(p) {
    const title = prompt("请输入新的图片名称：", p.title || "");
    if (title === null || !title.trim()) return;
    try {
      await apiJson(`/api/admin/photos/${encodeURIComponent(p.id)}`, "PUT", { title: title.trim() });
      toast("图片已重命名");
      refreshAll();
    } catch (err) {
      toast(err.message);
    }
  }

  async function movePhoto(idx, delta) {
    const nextIdx = idx + delta;
    if (nextIdx < 0 || nextIdx >= photos.length) return;
    const prev = photos;
    const arr = [...photos];
    [arr[idx], arr[nextIdx]] = [arr[nextIdx], arr[idx]];
    setOrderOverride(arr);
    try {
      await apiJson("/api/admin/photos/reorder", "PUT", { ids: arr.map((p) => p.id) });
      toast("相框顺序已更新");
      reload();
      bumpFrame((n) => n + 1);
    } catch (err) {
      setOrderOverride(prev);
      toast("排序保存失败: " + err.message);
    }
  }

  async function deletePhoto(id) {
    if (!confirm("确认删除这张照片？")) return;
    try {
      await api(`/api/admin/photos/${encodeURIComponent(id)}`, { method: "DELETE" });
      toast("已删除");
      refreshAll();
    } catch (err) {
      toast(err.message);
    }
  }

  return (
    <div className="stack">
      <X4Frame revision={(overview || epoch) + "-" + frameRev} />
      <div className="card">
        <div className="card-header">
          <h3>共享照片库与微雪相框（200 × 200）</h3>
          <button type="button" className="btn btn-sm" disabled={starterBusy} onClick={installStarter}>
            {starterBusy ? "生成中..." : "⬇️ 一键内置精选黑白封面 (9张)"}
          </button>
        </div>
        {error && <p role="alert">{error}</p>}
        <div className="btn-group" style={{ flexWrap: "wrap" }}>
          <input ref={fileRef} type="file" accept="image/*" multiple />
          <select value={dither} onChange={(e) => setDither(e.target.value)}>
            <option value="atkinson">Atkinson 抖动（推荐，锐利清晰）</option>
            <option value="floyd">Floyd-Steinberg 抖动</option>
            <option value="threshold">纯阈值二值化（适合像素画/文字）</option>
          </select>
          <label className="inline">
            对比度{" "}
            <input
              type="number"
              step="0.1"
              value={contrast}
              style={{ width: 70 }}
              onChange={(e) => setContrast(e.target.value)}
            />
          </label>
          <button type="button" className="btn btn-primary" disabled={busy} onClick={uploadPhotos}>
            {busy ? "上传中..." : "上传并生成 1-bit 图"}
          </button>
        </div>
        <div className="btn-group" style={{ flexWrap: "wrap", marginTop: 10, alignItems: "center" }}>
          <label className="inline">
            微雪自动轮播
            <select value={String(intervalMin)} onChange={(e) => savePhotoInterval(e.target.value)}>
              <option value="0">手动切换（最省电）</option>
              <option value="5">每 5 分钟轮换</option>
              <option value="15">每 15 分钟轮换</option>
              <option value="30">每 30 分钟轮换</option>
              <option value="60">每 60 分钟轮换</option>
            </select>
          </label>
          <span className="muted" style={{ fontSize: 12 }}>
            关机封面轮播池：{standbyPhotos.length} 张（可多选，每次关机自动轮换）
          </span>
        </div>
        <div className="card-grid" style={{ marginTop: 16 }}>
          {!photos.length ? (
            <div className="muted">暂无照片，请上传图片或点击右上角一键内置精选黑白封面</div>
          ) : (
            photos.map((p, idx) => {
              const sbIdx = standbyPhotos.indexOf(p.file);
              const isSb = sbIdx >= 0;
              return (
                <div key={p.id} className="media-card">
                  <div
                    style={{
                      display: "flex",
                      justifyContent: "space-between",
                      alignItems: "center",
                      marginBottom: 4,
                      fontSize: 12,
                    }}
                  >
                    <span className="muted">#{idx + 1}</span>
                    <div className="btn-group" style={{ gap: 4 }}>
                      <button
                        type="button"
                        className="btn btn-sm"
                        style={{ padding: "2px 6px" }}
                        disabled={idx === 0}
                        title="前移"
                        onClick={() => movePhoto(idx, -1)}
                      >
                        ←
                      </button>
                      <button
                        type="button"
                        className="btn btn-sm"
                        style={{ padding: "2px 6px" }}
                        disabled={idx === photos.length - 1}
                        title="后移"
                        onClick={() => movePhoto(idx, 1)}
                      >
                        →
                      </button>
                    </div>
                  </div>
                  <img src={`/api/admin/photos/${encodeURIComponent(p.preview)}`} alt={p.title} />
                  <div
                    style={{ marginTop: 6, wordBreak: "break-all", cursor: "pointer" }}
                    title="点击改名"
                    onClick={() => renamePhoto(p)}
                  >
                    <strong>{p.title}</strong>
                  </div>
                  <div className="muted">
                    {p.dither} · {p.size_bytes}B
                  </div>
                  <div className="btn-group" style={{ justifyContent: "center", marginTop: 8, flexWrap: "wrap", gap: 4 }}>
                    <button
                      type="button"
                      className={"btn btn-sm" + (isSb ? " btn-primary" : "")}
                      onClick={() => toggleStandby(p.file)}
                    >
                      {isSb ? `★ 封面 #${sbIdx + 1}` : "+ 关机轮播"}
                    </button>
                    <button type="button" className="btn btn-sm" onClick={() => renamePhoto(p)}>
                      ✏️ 改名
                    </button>
                    <button type="button" className="btn btn-sm btn-danger" onClick={() => deletePhoto(p.id)}>
                      删
                    </button>
                  </div>
                </div>
              );
            })
          )}
        </div>
      </div>
    </div>
  );
}
