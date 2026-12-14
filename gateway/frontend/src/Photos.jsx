import { memo, useState } from "react";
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
    <section className="card" aria-label="X4 电子相框" style={{ marginBottom: 16 }}>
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

export default memo(function Photos({ active, overview, epoch }) {
  return (
    <>
      {active && <X4Frame revision={overview || epoch} />}
      <div className="card">
        <div className="card-header">
          <h3>共享照片库与微雪相框（200 × 200）</h3>
          <button
            type="button"
            className="btn btn-sm"
            id="btn-starter-photos"
            onClick={(event) => {
              installStarterPhotos();
            }}
          >
            ⬇️ 一键内置精选黑白封面 (9张)
          </button>
        </div>
        <div className="btn-group" style={{ flexWrap: "wrap" }}>
          <input type="file" id="photo-file" accept="image/*" multiple />
          <select id="photo-dither">
            <option value="atkinson">Atkinson 抖动（推荐，锐利清晰）</option>
            <option value="floyd">Floyd-Steinberg 抖动</option>
            <option value="threshold">纯阈值二值化（适合像素画/文字）</option>
          </select>
          <label className="inline">
            对比度{" "}
            <input
              id="photo-contrast"
              type="number"
              step="0.1"
              defaultValue="1.15"
              style={{ width: "70px" }}
            />
          </label>
          <button
            className="btn btn-primary"
            onClick={(event) => {
              uploadPhoto();
            }}
          >
            上传并生成 1-bit 图
          </button>
        </div>
        <div className="btn-group" style={{ flexWrap: "wrap", marginTop: "10px", alignItems: "center" }}>
          <label className="inline">
            微雪自动轮播
            <select
              id="photo-interval"
              onChange={(event) => {
                savePhotoInterval(event.currentTarget.value);
              }}
            >
              <option value="0">手动切换（最省电）</option>
              <option value="5">每 5 分钟轮换</option>
              <option value="15">每 15 分钟轮换</option>
              <option value="30">每 30 分钟轮换</option>
              <option value="60">每 60 分钟轮换</option>
            </select>
          </label>
          <span id="standby-count-badge" className="muted" style={{ fontSize: "12px" }}>
            微雪关机封面轮播池0 张（可多选，每次关机自动轮换）
          </span>
        </div>
        <div id="photos-list" className="card-grid" style={{ marginTop: "16px" }}></div>
      </div>
    </>
  );
});
