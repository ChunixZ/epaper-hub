import X4Fonts from "./X4Fonts";
import { memo, useState, useEffect } from "react";
function Shelf() {
  const [books, setBooks] = useState(STATE.books);
  const [query, setQuery] = useState("");
  useEffect(() => {
    const update = () => setBooks(STATE.books);
    window.addEventListener("hub-ready", update);
    return () => window.removeEventListener("hub-ready", update);
  }, []);
  const results = books.filter((b) => b.title.toLowerCase().includes(query.toLowerCase().trim()));
  return (
    <section aria-label="X4 无线书库" className="stack" style={{ marginTop: 16 }}>
      <strong>X4 无线书库 · {books.length} 本</strong>
      <p className="muted">v0.9.19 起，在功能菜单长按下页，打开「无线书库」，选书下载。新上传的 EPUB 保留原文件，其余书籍提供文字版。</p>
      <input type="search" aria-label="搜索书名" placeholder="搜索书名" value={query} onChange={(e) => setQuery(e.target.value)} />
      {results.map((b) => (
        <div key={b.id} className="row-card">
          <div style={{ minWidth: 0, overflowWrap: "anywhere" }}>
            <strong>{b.title}</strong>
            <div className="muted">{b.epub_original ? "原版 EPUB" : "文字版 EPUB"} · {b.orig_ext} · 正文 {(b.size_bytes / 1024).toFixed(1)} KB</div>
          </div>
          <div className="btn-group">
            <button className="btn btn-sm" onClick={() => renameBook(b.id).catch((e) => toast(e.message))}>改名</button>
            <button className="btn btn-sm btn-danger" onClick={() => {
              if (confirm("从网关删除《" + b.title + "》？已下载的副本会保留。")) deleteBook(b.id).catch((e) => toast(e.message));
            }}>删除</button>
          </div>
        </div>
      ))}
      {!results.length && <p className="muted">{books.length ? "没有匹配的书名" : "上传电子书后即可在 X4 下载"}</p>}
    </section>
  );
}

export default memo(function Books({ epoch }) {
  return (
    <>
      <div className="card">
        <div className="card-header">
          <h3>电子书库（TXT / EPUB / MD / DOCX / PDF / 网页抓取）</h3>
          <button
            type="button"
            className="btn btn-sm"
            id="btn-starter-books"
            onClick={(event) => {
              installStarterBooks();
            }}
          >
            ⬇️ 内置四大名著 + 经典双语 (16本)
          </button>
        </div>
        <div className="btn-group" style={{ flexWrap: "wrap" }}>
          <input type="file" id="book-file" accept=".txt,.epub,.md,.markdown,.docx,.pdf" />
          <button
            className="btn btn-primary"
            onClick={(event) => {
              uploadBook();
            }}
          >
            上传并转换
          </button>
        </div>
        <div className="btn-group" style={{ marginTop: "10px" }}>
          <input
            id="book-url"
            style={{ flex: "1" }}
            placeholder="粘贴网页/博客/新闻 URL，自动抓取正文生成电子书..."
          />
          <button
            className="btn"
            onClick={(event) => {
              importBookUrl();
            }}
          >
            抓取网页
          </button>
        </div>
        <Shelf />
      </div>

      <X4Fonts epoch={epoch} />
      <div className="card" style={{ marginTop: "16px" }}>
        <div className="card-header">
          <h3>微雪自定义字体库（上传 .ttf/.otf/.ttc → 自动生成 16/20/24px 墨水屏 .epf 点阵）</h3>
          <button
            type="button"
            className="btn btn-sm"
            id="btn-starter-fonts"
            onClick={(event) => {
              installStarterFonts();
            }}
          >
            ⬇️ 内置全部 8 套常用字体
          </button>
        </div>
        <div className="btn-group">
          <input type="file" id="font-file" accept=".ttf,.otf,.ttc" />
          <button
            className="btn btn-primary"
            onClick={(event) => {
              uploadFont();
            }}
          >
            上传并构建点阵字库
          </button>
        </div>
        <div id="fonts-list" className="card-grid" style={{ marginTop: "14px" }}></div>
      </div>
    </>
  );
});
