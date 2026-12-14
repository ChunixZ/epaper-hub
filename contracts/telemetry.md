# 遥测与最近活动

微雪使用 POST `/api/v1/telemetry`。JSON 可含 temp_c、hum_pct、bat_v、bat_pct、mode、fw_ver、wdt、heap_kb。可用 device_id 查询参数指定已登记设备。网关在同一事务中记录传感器读数、更新设备状态，返回 ok 和 ts。

X4 r3 起在 GET `/api/v1/kiosk/snapshot` 携带 X-Device-Model（xteink-x4）、X-Firmware-Release（正整数）及可选 X-Battery-Percent（0 至 100）。网关仅在响应 200 时更新登记信息，不写入微雪传感器历史。旧版或 Web 请求不携带这些字段时保持兼容。设备鉴权仍使用 X-Device-Token。

X4 v0.9.5 起携带 X-Firmware-Version（例如 v0.9.5），另保留 X-Firmware-Release（例如 4）。可选 X-Device-Id 对应 SD 配置中的 device_id，长度 1 至 32，允许英文字母、数字、下划线和连字符。空值沿用默认记录。last_seen 表示网关成功响应请求的时间，设备可能仍未完成解析、保存或显示。

## 微雪蓝牙回执

遥控命令帧 0x27 的请求编号与 0x26 回执一一对应。微雪 v0.9.6 增加 phase 字段。

| phase | 语义 |
| --- | --- |
| received | 指令已入队 |
| applied | 固件已执行操作，切换模式时在刷新调用完成后返回 |
| rejected / failed | 指令被拒绝或执行失败 |
| checking | 已开始处理 OTA 请求，须在重启后核对上报版本 |

iPhone 遥控一次等待一条命令。普通命令等待 15 秒，同步资源等待 120 秒。旧设备未携带 phase 时只确认接收。未收到终态就断连或超时，显示结果未确认。升级携带期望版本，微雪 v0.9.6 仅在目标吻合且版本更高时允许远程自动确认。旧固件可能忽略期望版本。图片和配网仍使用接收回执。
