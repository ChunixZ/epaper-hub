# 设备登记

管理请求沿用 X-Admin-Password。GET `/api/admin/devices` 返回 devices 数组及 device_token。POST 同一路径登记或按 id 更新，字段包括 name、kind、width、height、color_mode 和 theme，省略 id 时生成。宽高限制为 128 至 1920。DELETE `/api/admin/devices/{id}` 删除自定义设备。

内建设备为 esp32-s3-epaper-154、web-kiosk 和 xteink-x4。未配置 ID 的 X4 共用默认记录。配置后按 `xteink-x4:<device_id>` 区分，自动登记最多 32 个额外 ID。last_seen 是网关接收时间的 Unix 秒数，0 表示未报告。fw_ver、bat_pct 未报告时可以缺省。设备最近活动无法证明设备仍在线。

设备鉴权的 `GET /api/v1/devices/xteink-x4` 返回 devices 数组，字段限于 id、name、last_seen、fw_ver、fw_release 和 bat_pct，供 iPhone 只读展示。

## 资料与移除

管理员通过 PUT `/api/admin/devices/{id}/profile` 提交 name、room、group。名称为 1 到 48 个字符，房间和分组各最多 32 个字符。保留屏幕参数、上报状态及看板。GET 登记列表的 devices 返回活动设备，removed 返回已移除的独立 X4。DELETE 对内建记录返回 409，对独立 X4 保留记录并停止同步，对普通自定义设备删除登记。POST `/api/admin/devices/{id}/restore` 恢复已移除的 X4。已移除记录仍占用登记额度。携带其 ID 的快照及 X4 功能请求返回 403。此机制不撤销共享令牌。

## X4 中文字体

管理员 GET `/api/admin/x4-fonts` 查询缓存，POST `/api/admin/x4-fonts/{family}` 从固定的 CrossPoint 发行源缓存整套。网关按清单限制长度并核对 SHA-256 后逐文件原子替换。文件保存在数据目录 x4-fonts 下。GET `/api/v1/x4/fonts/{file}` 公开提供清单中的已缓存字体，支持范围请求。清单见 [x4fonts.json](../gateway/internal/hub/x4fonts.json)。固件在构建时嵌入文件名、大小与 CRC32。修改文件内容需同步考虑旧版固件的校验值。

## X4 独立凭据

管理端 GET `/api/admin/x4-pairing` 返回 enabled 和 readers，状态包含 bound、pending、revoked。对 `/api/admin/x4-pairing/{suffix}` 执行 POST 签发待激活凭据，DELETE 吊销该 ID 的凭据。suffix 只含独立 ID 后缀。两种写操作都要求已设置管理员密码且该 ID 已登记、未移除。签发响应只返回一次 device_token，管理页面组装本地配置，响应禁止缓存。

SQLite 表 x4_keys 保存 SHA-256 摘要和待激活过期时间。新密钥在 24 小时内首次通过看板快照鉴权时原子替换旧摘要。digest 为 NULL 时沿用共享鉴权，为空字符串时拒绝该 ID。通过 X-Device-Id 和 X-Device-Token 验证看板、推送、书库、卡片和在线更新。v0.9.20 起 X4 检查和下载 OTA 也会携带独立 ID。旧设备使用共享策略，配对不改变全局鉴权开关。

[锁屏与独立配对操作](../docs/products/xteink-x4/lock-and-pair.md)
