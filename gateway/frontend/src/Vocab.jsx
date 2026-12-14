import { memo } from "react";
import { date, useData } from "./resources";

function X4Progress({ revision }) {
  const [data, reload, error] = useData("/api/admin/x4-study", revision);
  const stats = data
    ? [
        ["今日同步", data.today + " 次"],
        ["认识 / 复习", data.known + " / " + (data.today - data.known)],
        ["到期复习", data.due + " 词"],
        ["未学新词", data.new + " 词"],
      ]
    : [];
  return (
    <section className="card" aria-label="X4 学习进度" style={{ marginBottom: "16px" }}>
      <div className="card-header">
        <h3>X4 学习进度</h3>
        <button className="btn btn-sm" onClick={reload}>
          刷新进度
        </button>
      </div>
      {error && <p role="alert">{error}</p>}
      {data && (
        <>
          <p>
            {data.deck.toUpperCase()} · 共 {data.total} 词　
            <span className="muted">最近同步 · {date(data.last)}</span>
          </p>
          <div className="stat-grid">
            {stats.map(([label, value]) => (
              <div className="stat-box" key={label}>
                <div className="stat-label">{label}</div>
                <div className="stat-val">{value}</div>
              </div>
            ))}
          </div>
          <p className="muted">
            今日按北京时间统计本词库所有 X4
            已同步的作答。在阅读器翻面后选「复习」或「认识」，长按确认上传并获取下一批。
          </p>
        </>
      )}
    </section>
  );
}

export default memo(function Vocab({ active, overview, epoch }) {
  return (
    <>
      {active && <X4Progress revision={overview || epoch} />}
      <div className="card">
        <div className="card-header">
          <h3>📖 内置牛津中英双解词典（英查中 / 中查英）</h3>
          <div className="btn-group">
            <span id="dict-count-badge" className="muted" style={{ fontSize: "12px", alignSelf: "center" }}>
              词条：0
            </span>
            <button
              type="button"
              className="btn btn-sm"
              id="btn-install-dict"
              onClick={(event) => {
                installOxfordDict();
              }}
            >
              ⬇️ 更新牛津中英词典 &amp; 牛津3000
            </button>
          </div>
        </div>
        <div className="btn-group">
          <input
            id="dict-query"
            style={{ flex: "1" }}
            placeholder="输入英文单词或中文释义查牛津双解，如 ephemeral / 韧性..."
            onKeyDown={(event) => {
              if (event.key === "Enter") lookupOxfordDict();
            }}
          />
          <button
            type="button"
            className="btn btn-primary"
            onClick={(event) => {
              lookupOxfordDict();
            }}
          >
            查词
          </button>
        </div>
        <div id="dict-results" className="stack" style={{ marginTop: "12px" }}></div>
      </div>

      <div className="card" style={{ marginTop: "16px" }}>
        <div className="card-header">
          <h3>模式 5：单词本管理（牛津3000 / 四六级 / 考研 / 雅思 / 托福 / GRE / 常用词）</h3>
          <div className="btn-group">
            <select
              id="vocab-deck-sel"
              onChange={(event) => {
                switchVocabDeck(event.currentTarget.value);
              }}
            ></select>
            <button
              type="button"
              className="btn btn-primary btn-sm"
              id="btn-dl-vocab"
              onClick={(event) => {
                downloadStandardVocab("all");
              }}
            >
              ⬇️ 一键更新全套完整词库
            </button>
          </div>
        </div>
        <form
          className="form-grid"
          onSubmit={(event) => {
            addWord(event);
          }}
        >
          <label>
            英文单词
            <input id="vw-word" required placeholder="ephemeral" />
          </label>
          <label>
            音标
            <input id="vw-phon" placeholder="/ɪˈfem.ər.əl/" />
          </label>
          <label className="span-2">
            中文释义
            <input id="vw-mean" required placeholder="adj. 短暂的，转瞬即逝的" />
          </label>
          <label>
            英文例句
            <input id="vw-ex" placeholder="Fashion is by nature ephemeral." />
          </label>
          <label>
            例句翻译
            <input id="vw-tr" placeholder="时尚本质上是转瞬即逝的。" />
          </label>
          <div className="span-2 btn-group">
            <button type="submit" className="btn btn-primary">
              + 添加生词
            </button>
            <input type="file" id="vocab-file" accept=".csv,.json" />
            <button
              type="button"
              className="btn"
              onClick={(event) => {
                importVocab();
              }}
            >
              导入 CSV/JSON 词库
            </button>
          </div>
        </form>
        <div id="vocab-list" className="stack" style={{ marginTop: "14px" }}></div>
      </div>
    </>
  );
});
