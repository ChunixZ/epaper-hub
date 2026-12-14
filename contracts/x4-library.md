# X4 无线书库接口

网关复用设备鉴权和独立 ID 的移除检查。X4 仅在进入无线书库时创建临时 OPDS 服务器配置，按需携带 X-Device-Token 和 X-Device-Id。两个字段均不写入目录链接。未强制令牌时，局域网内无令牌的请求也可访问共享书库。

| GET 路径 | 返回 |
| --- | --- |
| `/api/v1/x4/opds?page=1` | OPDS 1.x Atom 获取目录。按更新时间倒序，每页 10 本，含 OpenSearch 页码字段及相对站点根目录的上下页链接 |
| `/api/v1/x4/opds/{book_id}.epub` | application/epub+zip，支持 HTTP Range。无条目返回 404，无法生成正文返回 422 |

新上传的 EPUB 在原有图书目录中保留 original.epub，元数据 epub_original 为 true。其他图书根据 content.txt 和标题生成 x4-*.epub，先校验正文摘要，再通过临时文件原子替换。旧版微雪同步仍使用 content.txt、toc.json、meta.json。备份时保留整个 books 目录，特别是 original.epub。

[操作说明](../docs/products/xteink-x4/wireless-books.md)
