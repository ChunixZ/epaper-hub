import { useRef, useState } from "react";
import { api, apiJson, toast } from "./api";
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
    <section className="card" aria-label="X4 学习进度">
      <div className="card-header">
        <h3>X4 学习进度</h3>
        <button type="button" className="btn btn-sm" onClick={reload}>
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
            今日按北京时间统计本词库所有 X4 已同步的作答。在阅读器翻面后选「复习」或「认识」，长按确认上传并获取下一批。
          </p>
        </>
      )}
    </section>
  );
}

export default function Vocab({ overview, epoch, onChanged }) {
  const [data, reload, error] = useData("/api/admin/vocab", epoch);
  const [dictQuery, setDictQuery] = useState("");
  const [dictResults, setDictResults] = useState(null);
  const [dictError, setDictError] = useState("");
  const [dictBusy, setDictBusy] = useState(false);
  const [dlBusy, setDlBusy] = useState(false);
  const [wordForm, setWordForm] = useState({ word: "", phonetic: "", meaning: "", example: "", translation: "" });
  const importRef = useRef(null);

  const words = data?.words || [];
  const decks = data?.decks || [];
  const activeDeck = data?.config?.active_deck || "oxford";
  const dictCount = data?.dict_count || 0;

  async function installOxfordDict() {
    setDictBusy(true);
    try {
      const res = await api("/api/admin/dict/install", { method: "POST", timeoutMs: 180000 });
      toast(`牛津中英词典已入库 ${res.dict_total} 词条，牛津 3000 词库 ${res.oxford_deck_count} 词！`);
      reload();
      onChanged?.();
    } catch (err) {
      toast("失败: " + err.message);
    } finally {
      setDictBusy(false);
    }
  }

  async function lookupDict() {
    const q = dictQuery.trim();
    if (!q) return;
    setDictError("");
    setDictResults(null);
    try {
      const res = await api("/api/admin/dict/lookup?q=" + encodeURIComponent(q));
      setDictResults(res.results || []);
    } catch (err) {
      setDictError("查询失败: " + err.message);
    }
  }

  async function addDictWord(item) {
    try {
      await apiJson("/api/admin/vocab/add", "POST", {
        word: item.word,
        phonetic: item.phonetic || "",
        meaning: item.translation || "",
        example: item.definition || "",
        translation: "牛津双解",
      });
      toast(`已将 ${item.word} 加入当前单词本`);
      reload();
      onChanged?.();
    } catch (err) {
      toast(err.message);
    }
  }

  async function switchDeck(deck) {
    try {
      await apiJson("/api/admin/vocab/active", "PUT", { deck });
      toast("已切换词库: " + deck);
      reload();
      onChanged?.();
    } catch (err) {
      toast(err.message);
    }
  }

  async function addWord(e) {
    e.preventDefault();
    try {
      await apiJson("/api/admin/vocab/add", "POST", wordForm);
      setWordForm({ word: "", phonetic: "", meaning: "", example: "", translation: "" });
      toast("已添加生词");
      reload();
      onChanged?.();
    } catch (err) {
      toast(err.message);
    }
  }

  async function importVocab() {
    const f = importRef.current?.files?.[0];
    if (!f) return toast("请先选择 CSV/JSON 文件");
    try {
      const fd = new FormData();
      fd.append("file", f);
      fd.append("deck", "custom");
      const res = await api("/api/admin/vocab/import", { method: "POST", body: fd, timeoutMs: 60000 });
      if (importRef.current) importRef.current.value = "";
      toast(`已导入 ${res.imported} 词`);
      reload();
      onChanged?.();
    } catch (err) {
      toast(err.message);
    }
  }

  async function downloadStandardVocab() {
    setDlBusy(true);
    try {
      const res = await apiJson("/api/admin/vocab/download", "POST", { deck: "all" }, { timeoutMs: 180000 });
      toast(`完整词库更新完成，总计 ${res.total_words || res.total} 词！`);
      reload();
      onChanged?.();
    } catch (err) {
      toast("下载失败: " + err.message);
    } finally {
      setDlBusy(false);
    }
  }

  return (
    <div className="stack">
      <X4Progress revision={overview || epoch} />

      <div className="card">
        <div className="card-header">
          <h3>📖 内置牛津中英双解词典（英查中 / 中查英）</h3>
          <div className="btn-group">
            <span className="muted" style={{ fontSize: 12, alignSelf: "center" }}>
              词条：{dictCount} 条
            </span>
            <button type="button" className="btn btn-sm" disabled={dictBusy} onClick={installOxfordDict}>
              {dictBusy ? "下载牛津词典中..." : "⬇️ 更新牛津中英词典 & 牛津3000"}
            </button>
          </div>
        </div>
        <div className="btn-group">
          <input
            style={{ flex: 1 }}
            value={dictQuery}
            placeholder="输入英文单词或中文释义查牛津双解，如 ephemeral / 韧性..."
            onChange={(e) => setDictQuery(e.target.value)}
            onKeyDown={(e) => {
              if (e.key === "Enter") lookupDict();
            }}
          />
          <button type="button" className="btn btn-primary" onClick={lookupDict}>
            查词
          </button>
        </div>
        {dictError && <p role="alert">{dictError}</p>}
        {dictResults && (
          <div className="stack" style={{ marginTop: 12 }}>
            {!dictResults.length ? (
              <div className="muted">未查到相关词条</div>
            ) : (
              dictResults.map((r) => (
                <div key={r.word} className="row-card">
                  <div>
                    <div>
                      <strong>{r.word}</strong> <span className="muted">{r.phonetic || ""}</span>{" "}
                      {r.oxford && (
                        <span className="badge" style={{ fontSize: 11 }}>
                          Oxford 3000
                        </span>
                      )}{" "}
                      {r.collins ? <span className="muted">★{r.collins}</span> : null}
                    </div>
                    <div style={{ marginTop: 4 }}>{r.translation || ""}</div>
                    {r.definition && (
                      <div className="muted" style={{ fontSize: 12, marginTop: 2 }}>
                        EN: {r.definition}
                      </div>
                    )}
                  </div>
                  <button type="button" className="btn btn-sm" onClick={() => addDictWord(r)}>
                    + 加生词
                  </button>
                </div>
              ))
            )}
          </div>
        )}
      </div>

      <div className="card">
        <div className="card-header">
          <h3>模式 5：单词本管理（牛津3000 / 四六级 / 考研 / 雅思 / 托福 / GRE / 常用词）</h3>
          <div className="btn-group">
            <select value={activeDeck} onChange={(e) => switchDeck(e.target.value)}>
              {decks.map((d) => (
                <option key={d.id} value={d.id}>
                  {d.name} ({d.count} 词)
                </option>
              ))}
            </select>
            <button type="button" className="btn btn-primary btn-sm" disabled={dlBusy} onClick={downloadStandardVocab}>
              {dlBusy ? "下载中..." : "⬇️ 一键更新全套完整词库"}
            </button>
          </div>
        </div>
        {error && <p role="alert">{error}</p>}
        <form className="form-grid" onSubmit={addWord}>
          <label>
            英文单词
            <input
              required
              value={wordForm.word}
              placeholder="ephemeral"
              onChange={(e) => setWordForm((f) => ({ ...f, word: e.target.value }))}
            />
          </label>
          <label>
            音标
            <input
              value={wordForm.phonetic}
              placeholder="/ɪˈfem.ər.əl/"
              onChange={(e) => setWordForm((f) => ({ ...f, phonetic: e.target.value }))}
            />
          </label>
          <label className="span-2">
            中文释义
            <input
              required
              value={wordForm.meaning}
              placeholder="adj. 短暂的，转瞬即逝的"
              onChange={(e) => setWordForm((f) => ({ ...f, meaning: e.target.value }))}
            />
          </label>
          <label>
            英文例句
            <input
              value={wordForm.example}
              placeholder="Fashion is by nature ephemeral."
              onChange={(e) => setWordForm((f) => ({ ...f, example: e.target.value }))}
            />
          </label>
          <label>
            例句翻译
            <input
              value={wordForm.translation}
              placeholder="时尚本质上是转瞬即逝的。"
              onChange={(e) => setWordForm((f) => ({ ...f, translation: e.target.value }))}
            />
          </label>
          <div className="span-2 btn-group">
            <button type="submit" className="btn btn-primary">
              + 添加生词
            </button>
            <input ref={importRef} type="file" accept=".csv,.json" />
            <button type="button" className="btn" onClick={importVocab}>
              导入 CSV/JSON 词库
            </button>
          </div>
        </form>
        <div className="stack" style={{ marginTop: 14 }}>
          {!words.length ? (
            <div className="muted">该词库暂无词条，可手动添加或导入 CSV/JSON</div>
          ) : (
            words.slice(0, 50).map((v) => (
              <div key={v.id ?? v.word} className="row-card">
                <div>
                  <strong>{v.word}</strong> <span className="muted">{v.phonetic || ""}</span> — {v.meaning}
                </div>
                <span className="muted">{v.example || ""}</span>
              </div>
            ))
          )}
        </div>
      </div>
    </div>
  );
}
