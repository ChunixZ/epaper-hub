# 遥测与最近活动

微雪使用 POST `/api/v1/telemetry`。JSON 可含 `temp_c`、`hum_pct`、`bat_v`、`bat_pct`、`usb_powered`（布尔值，可选）、`mode`、`fw_ver`、`wdt`、`heap_kb`、`report_interval_minutes`。可用 `device_id` 查询参数指定已登记设备（指定未登记的 `device_id` 时返回 `404`）。网关在同一事务中记录传感器读数、更新设备状态，返回 `ok` 和 `ts`。

## 微雪定时上报

仅微雪增加 `GET /api/v1/devices/esp32-s3-epaper-154/reporting` 和 `PUT`，使用现有 `X-Device-Token` 鉴权。PUT JSON 为 `{"interval_minutes":60}`，允许 0、15、30、60、120、360、1440；0 表示关闭，默认 60。拒绝缺值、非整数和其他设备 ID。

响应示例：`{"interval_minutes":60,"applied_interval_minutes":null,"supported":false,"last_report":null}`。`interval_minutes` 是网关期望值；`applied_interval_minutes` 是设备最近一次确认的实际值，缺失时为空。两者一致且 `supported=true` 才表示设备已应用。保存配置不修改设备确认值。

支持此功能的微雪在遥测 JSON 中携带 `report_interval_minutes`，网关同时更新功能支持标记、应用周期和最近状态上报时间。旧固件省略该字段时清除旧的应用确认，不能继承升级前的设置。X4 不增加定时上报设置，也不接受该遥测字段。

设备用独立 NVS 命名空间持久化周期，不改变已有 Wi-Fi 配置布局。RTC 定时器与时钟、相框和自动锁屏共用，选择最近的截止时间。锁屏状态下定时上报保留画面；低电量保护和实体组合键关机不安排上报。关闭后重新开启须手动唤醒并同步一次。App 的“立即锁屏”改为可定时上报的深睡待机。

蓝牙遥控增加 `{"cmd":"sync_status"}`，唤醒并连接微雪后可主动领取网关周期并上报状态；沿用命令回执，App 最多等待 120 秒。定时 Wi-Fi 上报不依赖手机运行。详见[设置与验收](../docs/products/ios/status-reporting.md)。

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

iPhone 遥控一次等待一条命令。普通命令等待 15 秒，同步资源和状态同步等待 120 秒。旧设备未携带 phase 时只确认接收。未收到终态就断连或超时，显示结果未确认。升级携带期望版本，微雪 v0.9.6 仅在目标吻合且版本更高时允许远程自动确认。旧固件可能忽略期望版本。图片和配网仍使用接收回执。
