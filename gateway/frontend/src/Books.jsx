import { useEffect, useRef, useState } from "react";
import { api, apiJson, toast } from "./api";
import { date, useData } from "./resources";
import X4Fonts from "./X4Fonts";

function RssDigestCard({ epoch, onGenerated }) {
  const [open, setOpen] = useState(false);
  const [data, reload, error] = useData("/api/admin/rss", epoch, open);
  const [enabled, setEnabled] = useState(false);
  const [keepDays, setKeepDays] = useState(7);
  const [feeds, setFeeds] = useState([]);
  const [newName, setNewName] = useState("");
  const [newUrl, setNewUrl] = useState("");
  const [newMax, setNewMax] = useState(5);
  const [busy, setBusy] = useState(false);

  useEffect(() => {
    if (!data) return;
    setEnabled(!!data.enabled);
    setKeepDays(data.keep_days ?? 7);
    setFeeds(data.feeds || []);
  }, [data]);

  async function saveRss(nextEnabled = enabled, nextKeep = keepDays, nextFeeds = feeds) {
    setBusy(true);
    try {
      await apiJson("/api/admin/rss", "PUT", {
        enabled: nextEnabled,
        keep_days: Number(nextKeep || 7),
        feeds: nextFeeds,
      });
      toast("RSS 订阅配置已保存");
      reload();
    } catch (err) {
      toast("保存失败: " + err.message);
    } finally {
      setBusy(false);
    }
  }

  async function addFeed(e) {
    e.preventDefault();
    const url = newUrl.trim();
    if (!url) return;
    const next = [...feeds, { name: newName.trim() || url, url, max_items: Number(newMax || 5), enabled: true }];
    await saveRss(enabled, keepDays, next);
    setNewName("");
    setNewUrl("");
  }

  async function runNow() {
    setBusy(true);
    try {
      const res = await api("/api/admin/rss/run", { method: "POST", timeoutMs: 60000 });
      toast(`已生成《${res.title}》（${res.articles} 篇文章）`);
      reload();
      onGenerated?.();
    } catch (err) {
      toast("抓取失败: " + err.message);
    } finally {
      setBusy(false);
    }
  }

  return (
    <details className="card" onToggle={(e) => setOpen(e.currentTarget.open)}>
      <summary>RSS 每日自动推书（同步至 X4 无线书库与微雪）</summary>
      <p className="muted" style={{ marginTop: 8 }}>
        每天 07:30 自动抓取已启用的 RSS / Atom 订阅源，合并排版为《每日精选》入库，X4 无线书库与微雪书架可直接下载阅读。
      </p>
      {error && <p role="alert">{error}</p>}
      {data && (
        <div className="stack">
          <div className="btn-group" style={{ flexWrap: "wrap", alignItems: "center" }}>
            <label className="inline">
              <input type="checkbox" checked={enabled} onChange={(e) => setEnabled(e.target.checked)} /> 启用每日 07:30 自动生成
            </label>
            <label className="inline">
              保留天数{" "}
              <input
                type="number"
                min="1"
                max="30"
                style={{ width: 68 }}
                value={keepDays}
                onChange={(e) => setKeepDays(e.target.value)}
              />
            </label>
            <button type="button" className="btn btn-sm btn-primary" disabled={busy} onClick={() => saveRss()}>
              保存设置
            </button>
            <button type="button" className="btn btn-sm" disabled={busy || !feeds.length} onClick={runNow}>
              {busy ? "抓取中…" : "立即抓取生成今日精选"}
            </button>
          </div>
          {data.last_run_ts > 0 && (
            <div className="muted">
              最近抓取：{date(data.last_run_ts)}
              {data.last_result?.ok ? ` · 收录 ${data.last_result.articles} 篇` : data.last_result?.error ? ` · ${data.last_result.error}` : ""}
            </div>
          )}
          <form className="form-grid" onSubmit={addFeed}>
            <label>
              订阅名称
              <input value={newName} placeholder="如：阮一峰周刊 / Hacker News" onChange={(e) => setNewName(e.target.value)} />
            </label>
            <label>
              单源条数 (1-20)
              <input type="number" min="1" max="20" value={newMax} onChange={(e) => setNewMax(e.target.value)} />
            </label>
            <label className="span-2">
              RSS / Atom 地址
              <div className="btn-group" style={{ marginTop: 4 }}>
                <input
                  required
                  style={{ flex: 1 }}
                  value={newUrl}
                  placeholder="https://example.com/feed.xml"
                  onChange={(e) => setNewUrl(e.target.value)}
                />
                <button type="submit" className="btn" disabled={busy}>
                  + 添加订阅
                </button>
              </div>
            </label>
          </form>
          {feeds.map((f, idx) => (
            <div key={f.id || f.url} className="row-card">
              <div style={{ minWidth: 0, overflowWrap: "anywhere" }}>
                <label className="inline">
                  <input
                    type="checkbox"
                    checked={f.enabled !== false}
                    onChange={(e) => {
                      const next = feeds.map((item, i) => (i === idx ? { ...item, enabled: e.target.checked } : item));
                      setFeeds(next);
                      saveRss(enabled, keepDays, next);
                    }}
                  />
                  <strong>{f.name}</strong> <span className="muted">（最多 {f.max_items || 5} 篇）</span>
                </label>
                <div className="muted">{f.url}</div>
              </div>
              <button
                type="button"
                className="btn btn-sm btn-danger"
                disabled={busy}
                onClick={() => {
                  const next = feeds.filter((_, i) => i !== idx);
                  setFeeds(next);
                  saveRss(enabled, keepDays, next);
                }}
              >
                删除
              </button>
            </div>
          ))}
          {!feeds.length && <div className="muted">暂无 RSS 订阅源</div>}
        </div>
      )}
    </details>
  );
}

function Shelf({ books, reload, onChanged }) {
  const [query, setQuery] = useState("");
  const results = books.filter((b) => b.title.toLowerCase().includes(query.toLowerCase().trim()));

  async function renameBook(b) {
    const title = prompt("请输入新的电子书名称：", b.title || "");
    if (title === null || !title.trim()) return;
    try {
      await apiJson(`/api/admin/books/${encodeURIComponent(b.id)}`, "PUT", { title: title.trim() });
      toast("书名已修改");
      reload();
      onChanged?.();
    } catch (err) {
      toast(err.message);
    }
  }

  async function deleteBook(b) {
    if (!confirm("从网关删除《" + b.title + "》？已下载的副本会保留。")) return;
    try {
      await api(`/api/admin/books/${encodeURIComponent(b.id)}`, { method: "DELETE" });
      toast("已删除");
      reload();
      onChanged?.();
    } catch (err) {
      toast(err.message);
    }
  }

  return (
    <section aria-label="X4 无线书库" className="stack" style={{ marginTop: 16 }}>
      <strong>X4 无线书库 · {books.length} 本</strong>
      <p className="muted">
        v0.9.19 起，在功能菜单长按下页，打开「无线书库」，选书下载。新上传的 EPUB 保留原文件，其余书籍提供文字版。
      </p>
      <input
        type="search"
        aria-label="搜索书名"
        placeholder="搜索书名"
        value={query}
        onChange={(e) => setQuery(e.target.value)}
      />
      {results.map((b) => (
        <div key={b.id} className="row-card">
          <div style={{ minWidth: 0, overflowWrap: "anywhere" }}>
            <strong>{b.title}</strong>
            <div className="muted">
              {b.epub_original ? "原版 EPUB" : "文字版 EPUB"} · {b.orig_ext} · 正文 {(b.size_bytes / 1024).toFixed(1)} KB
            </div>
          </div>
          <div className="btn-group">
            <button type="button" className="btn btn-sm" onClick={() => renameBook(b)}>
              改名
            </button>
            <button type="button" className="btn btn-sm btn-danger" onClick={() => deleteBook(b)}>
              删除
            </button>
          </div>
        </div>
      ))}
      {!results.length && <p className="muted">{books.length ? "没有匹配的书名" : "上传电子书后即可在 X4 下载"}</p>}
    </section>
  );
}

export default function Books({ epoch, overview, onChanged }) {
  const [booksData, reloadBooks, booksErr] = useData("/api/admin/books", epoch);
  const [fontsData, reloadFonts, fontsErr] = useData("/api/admin/fonts", epoch);
  const [bookUrl, setBookUrl] = useState("");
  const [bookTitle, setBookTitle] = useState("");
  const [busyBook, setBusyBook] = useState(false);
  const [starterBooksBusy, setStarterBooksBusy] = useState(false);
  const [busyFont, setBusyFont] = useState(false);
  const [starterFontsBusy, setStarterFontsBusy] = useState(false);
  const bookFileRef = useRef(null);
  const fontFileRef = useRef(null);

  const books = booksData?.books || [];
  const fonts = fontsData?.fonts || [];
  const activeFont = fontsData?.active || overview?.settings?.display?.active_font || "default";

  async function uploadBook() {
    const f = bookFileRef.current?.files?.[0];
    if (!f) return toast("请先选择电子书文件");
    setBusyBook(true);
    try {
      const fd = new FormData();
      fd.append("file", f);
      await api("/api/admin/books/upload", { method: "POST", body: fd, timeoutMs: 120000 });
      toast("已入库，请在 X4 无线书库中下载");
      if (bookFileRef.current) bookFileRef.current.value = "";
      reloadBooks();
      onChanged?.();
    } catch (err) {
      toast(err.message);
    } finally {
      setBusyBook(false);
    }
  }

  async function importBookUrl() {
    const url = bookUrl.trim();
    if (!url) return;
    setBusyBook(true);
    try {
      const res = await apiJson(
        "/api/admin/books/url",
        "POST",
        { url, ...(bookTitle.trim() ? { title: bookTitle.trim() } : {}) },
        { timeoutMs: 60000 },
      );
      setBookUrl("");
      setBookTitle("");
      toast(`《${res.book?.title || "网页文章"}》已抓取入库，X4 无线书库可直接下载`);
      reloadBooks();
      onChanged?.();
    } catch (err) {
      toast(err.message);
    } finally {
      setBusyBook(false);
    }
  }

  async function installStarterBooks() {
    setStarterBooksBusy(true);
    try {
      const res = await api("/api/admin/books/starter", { method: "POST", timeoutMs: 120000 });
      toast(`已内置 ${res.total_books} 本名著与中英双语书！`);
      reloadBooks();
      onChanged?.();
    } catch (err) {
      toast("失败: " + err.message);
    } finally {
      setStarterBooksBusy(false);
    }
  }

  async function uploadFont() {
    const f = fontFileRef.current?.files?.[0];
    if (!f) return toast("请先选择 .ttf/.otf/.ttc 字体");
    setBusyFont(true);
    toast("正在生成 16/20/24px 点阵字库，请稍候...");
    try {
      const fd = new FormData();
      fd.append("file", f);
      await api("/api/admin/fonts/upload", { method: "POST", body: fd, timeoutMs: 180000 });
      if (fontFileRef.current) fontFileRef.current.value = "";
      toast("点阵字库构建完成！");
      reloadFonts();
      onChanged?.();
    } catch (err) {
      toast(err.message);
    } finally {
      setBusyFont(false);
    }
  }

  async function installStarterFonts() {
    setStarterFontsBusy(true);
    try {
      const res = await api("/api/admin/fonts/starter", { method: "POST", timeoutMs: 300000 });
      toast(`常用字体构建完成，共 ${res.total_fonts} 套字体！`);
      reloadFonts();
      onChanged?.();
    } catch (err) {
      toast("失败: " + err.message);
    } finally {
      setStarterFontsBusy(false);
    }
  }

  async function setDefaultFont(id) {
    try {
      await apiJson("/api/admin/fonts/active", "PUT", { font_id: id });
      toast("已设为默认阅读字体");
      reloadFonts();
      onChanged?.();
    } catch (err) {
      toast(err.message);
    }
  }

  async function deleteFont(id) {
    if (!confirm("确认删除该自定义字体？")) return;
    try {
      await api(`/api/admin/fonts/${encodeURIComponent(id)}`, { method: "DELETE" });
      toast("已删除");
      reloadFonts();
      onChanged?.();
    } catch (err) {
      toast(err.message);
    }
  }

  return (
    <div className="stack">
      <div className="card">
        <div className="card-header">
          <h3>电子书库（TXT / EPUB / MD / DOCX / PDF / 网页抓取）</h3>
          <button type="button" className="btn btn-sm" disabled={starterBooksBusy} onClick={installStarterBooks}>
            {starterBooksBusy ? "下载四大名著中(约20秒)..." : "⬇️ 内置四大名著 + 经典双语 (16本)"}
          </button>
        </div>
        {booksErr && <p role="alert">{booksErr}</p>}
        <div className="btn-group" style={{ flexWrap: "wrap" }}>
          <input ref={bookFileRef} type="file" accept=".txt,.epub,.md,.markdown,.docx,.pdf" />
          <button type="button" className="btn btn-primary" disabled={busyBook} onClick={uploadBook}>
            {busyBook ? "处理中..." : "上传并转换"}
          </button>
        </div>
        <div className="btn-group" style={{ marginTop: 10, flexWrap: "wrap" }}>
          <input
            style={{ flex: 2, minWidth: 200 }}
            value={bookUrl}
            placeholder="稍后阅读：粘贴文章 / 博客 URL 自动抓取正文入库..."
            onChange={(e) => setBookUrl(e.target.value)}
          />
          <input
            style={{ flex: 1, minWidth: 140 }}
            value={bookTitle}
            placeholder="自定义书名（选填）"
            onChange={(e) => setBookTitle(e.target.value)}
          />
          <button type="button" className="btn" disabled={busyBook || !bookUrl.trim()} onClick={importBookUrl}>
            {busyBook ? "抓取中..." : "抓取网页入库"}
          </button>
        </div>
        <Shelf books={books} reload={reloadBooks} onChanged={onChanged} />
      </div>

      <RssDigestCard
        epoch={epoch}
        onGenerated={() => {
          reloadBooks();
          onChanged?.();
        }}
      />

      <X4Fonts epoch={epoch} />

      <div className="card">
        <div className="card-header">
          <h3>微雪自定义字体库（上传 .ttf/.otf/.ttc → 自动生成 16/20/24px 墨水屏 .epf 点阵）</h3>
          <button type="button" className="btn btn-sm" disabled={starterFontsBusy} onClick={installStarterFonts}>
            {starterFontsBusy ? "构建 8 套字库中(约60秒)..." : "⬇️ 内置全部 8 套常用字体"}
          </button>
        </div>
        {fontsErr && <p role="alert">{fontsErr}</p>}
        <div className="btn-group">
          <input ref={fontFileRef} type="file" accept=".ttf,.otf,.ttc" />
          <button type="button" className="btn btn-primary" disabled={busyFont} onClick={uploadFont}>
            {busyFont ? "构建中..." : "上传并构建点阵字库"}
          </button>
        </div>
        <div className="card-grid" style={{ marginTop: 14 }}>
          {!fonts.length ? (
            <div className="muted">暂无自定义字体（可上传 .ttf/.otf）</div>
          ) : (
            fonts.map((f) => (
              <div key={f.id} className="media-card">
                <img src={`/api/admin/fonts/${encodeURIComponent(f.id)}/preview.png`} alt={f.name} />
                <div style={{ marginTop: 6 }}>
                  <strong>{f.name}</strong>
                </div>
                <div className="muted">{(f.sizes || []).map((s) => s.size + "px").join(" / ")}</div>
                <div className="btn-group" style={{ justifyContent: "center", marginTop: 8 }}>
                  <button
                    type="button"
                    className={"btn btn-sm" + (activeFont === f.id ? " btn-primary" : "")}
                    onClick={() => setDefaultFont(f.id)}
                  >
                    {activeFont === f.id ? "★ 默认字体" : "设为默认"}
                  </button>
                  <button type="button" className="btn btn-sm btn-danger" onClick={() => deleteFont(f.id)}>
                    删
                  </button>
                </div>
              </div>
            ))
          )}
        </div>
      </div>
    </div>
  );
}
