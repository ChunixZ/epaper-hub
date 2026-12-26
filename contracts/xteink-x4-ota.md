# Xteink X4 固件更新接口

| 请求 | 返回 |
| --- | --- |
| `GET /api/v1/ota/xteink-x4/latest` | 最新的签名 JSON 清单。没有 X4 发布时返回 `404` |
| `GET /api/v1/ota/xteink-x4/beta` | r3 起可选的测试版清单，未发布时返回 404 |
| `GET /api/v1/ota/xteink-x4/{sha256}.bin` | SHA-256 对应的 X4 应用镜像。找不到镜像时返回 `404` |

设备请求使用网关的设备令牌规则，并可携带 `X-Device-Id` 请求头标识多台 X4。已启用独立配对密钥的阅读器必须使用本机独立 `device_token`；在设备管理中被移除的 `X-Device-Id` 经鉴权后返回 `403`。X4 从 `epaper-hub.json` 读取网关地址、设备 ID 与令牌，并从该地址直接下载。

清单字段为 `channel`、`release`、`size`、`sha256` 和 `signature`。`release` 是随固件嵌入的递增整数，`size` 以字节计，哈希为小写十六进制。签名为 ECDSA P-256 / SHA-256 的 DER 字节串，以小写十六进制表示。签名的内容是以下四行 ASCII 文本，每行以 LF 结尾。

```text
epaper-hub/xteink-x4/v1
<release>
<size>
<sha256>
```

设备先验证清单签名，再下载更高版本。镜像流写入备用分区，校验长度、SHA-256 和应用镜像后才切换启动目标。下载中断保留原启动目标。发布时先放入哈希命名的镜像，最后才替换 `latest.json`。[发布说明](../docs/operations/firmware-release.md)

## 管理接口

GET `/api/admin/ota/xteink-x4` 返回 history 和已发布的 latest、beta。POST 同一路径使用 multipart 表单，包含 target（latest 或 beta）、manifest（JSON 文本）和 file（应用镜像）。签名、板型、长度、发布号、镜像摘要不匹配返回 400，同渠道非递增或同号异包返回 409。共用原有管理员鉴权。

从 OTA 序号 4 开始，清单增加展示字段 version（例如 v0.9.5）。签名输入保持不变。网关发布时核对 version 与已验签镜像内的版本标记。设备依旧只依据签名覆盖的 release 判断能否升级，未获取展示字段时回退到 r 序号。
