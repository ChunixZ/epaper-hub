import { useRef, useState } from "react";
import { api, apiJson, toast } from "./api";
import { useData } from "./resources";
import X4Fonts from "./X4Fonts";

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
      await apiJson("/api/admin/books/url", "POST", { url }, { timeoutMs: 60000 });
      setBookUrl("");
      toast("网页正文已抓取并入库");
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
        <div className="btn-group" style={{ marginTop: 10 }}>
          <input
            style={{ flex: 1 }}
            value={bookUrl}
            placeholder="粘贴网页/博客/新闻 URL，自动抓取正文生成电子书..."
            onChange={(e) => setBookUrl(e.target.value)}
          />
          <button type="button" className="btn" disabled={busyBook} onClick={importBookUrl}>
            抓取网页
          </button>
        </div>
        <Shelf books={books} reload={reloadBooks} onChanged={onChanged} />
      </div>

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
