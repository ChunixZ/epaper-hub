# 看板快照

Web 看板和 X4 共用 `GET /api/v1/kiosk/snapshot` 返回的 JSON。开启设备令牌鉴权时，请求需携带 `X-Device-Token`。X4 使用以下字段。

| 字段 | 类型 | 用途 |
| --- | --- | --- |
| `ts` | 整数 | Unix 时间戳（秒），用于标记所显示的快照时间 |
| `alert_banner` | 字符串 | 主机告警摘要，空字符串表示无摘要 |
| `weather` | 对象 | `ok` 为真时，使用 `city`、`weather_text` 和摄氏温度 `temp_c` |
| `hosts` | 数组 | 每台主机使用 `name`、`online`、`show_on_epd`、`cpu_pct`、`mem_pct` |

CPU 和内存使用率为 0–100 的数值。字段缺失或为空时，X4 显示 `--`。r3 及更早版本最多显示五台主机。响应可增加其他字段，X4 会忽略它们。

v0.9.5 请求 `?view=x4`。网关先排除禁止屏显的主机，再生成告警，按异常优先、原始顺序次之排序。返回 ts、weather、alert_banner、host_total 和最多 24 条 hosts，主机增加布尔字段 alert。host_total 是过滤后截断前的数量。省略米家、AI 和词库以节约带宽。X4 保持 24 KiB 上限，旧网关返回完整快照时仍会尝试解析。

## v0.9.9 看板配置与主机详情

带 view=x4 时新增 dashboard 对象。weather 默认 true，关闭时天气对象的字段为空，阅读器在顶部统计已加载主机的在线数。refresh_on_open 默认 false，设备从最近一次保存的快照读取，决定下次进入时是否主动联网。老固件忽略新增字段。未升级的网关和旧缓存仍可用于基础列表。

在线主机可带 disk_pct、temp_c、docker_ok、docker_total，依次为磁盘使用率、摄氏温度、运行容器数、容器总数。零是有效读数。未采集时省略，不下发凭据和主机管理字段。

管理员通过 GET 或 PUT /api/admin/x4-dashboard/{reader} 操作已登记的阅读器。reader 是 xteink-x4 或 xteink-x4:desk 等完整设备 ID。GET 返回 config 和 hosts，后者仅包含允许屏显的主机 id 与 name。PUT 提交完整的 config 对象，例如下列数据。

~~~json
{"weather":true,"refresh_on_open":false,"order":[3,1,2],"hidden":[2]}
~~~

order 指定允许屏显主机的优先顺序，hidden 给出该阅读器排除的主机 ID。两个数组各自不可重复，隐藏的主机可保留排序位置。未排序的新主机沿用网关顺序，排在同组已有排序项后。先过滤再生成告警，最后按异常优先稳定排序并截取 24 台。管理接口按注册 ID 选择配置。设备请求用 X-Device-Id 传入后缀，省略时使用默认配置。该标识用于选择布局，设备鉴权仍依赖令牌。

## v0.9.10 推送与便签

配置增加 push（默认 true）和 note（默认空字符串，最多 32 个 Unicode 码点，空白合并）。设备快照中 dashboard.push 控制连接。非空便签会带 dashboard.note_1bpp，采用 Base64 编码的 416 × 56 单色位图，每行 52 字节，高位在前，1 为黑色。解码后严格为 2,912 字节。原来的 weather 字段保留，清空便签后恢复显示。推送和手动刷新共用 24 KiB 上限。

| 接口 | 鉴权 | 用途 |
| --- | --- | --- |
| GET /api/v1/x4/stream | 设备 | 看板建立 SSE 连接，X-Device-Id 只传后缀，缺省为默认阅读器。固件使用 HTTP/1.0 直连网关，避免分块传输 |
| POST /api/v1/x4/ack | 设备 | 提交 id 和 result，支持 applied、uncached、failed。过期、错设备或已被替换的回执返回 409 |
| GET /api/admin/x4-dashboard/{reader}/push | 管理员 | 获取 online、state 和 confirmed_at。后者是上次收到已绘制回执的 Unix 时间，0 表示暂无记录 |
| POST /api/admin/x4-dashboard/{reader}/push | 管理员 | 为完整注册 ID 排队下发最新已保存快照。成功响应只表示已受理 |

连接使用每 15 秒一次的注释心跳。每条事件的 id 是本次下发标识，data 是单行 JSON 快照。连接中的网关每 5 分钟以及在保存配置时触发推送。设备在看板列表处理事件，详情页暂缓处理。Wi-Fi 仍连接时，流中断后间隔 15 秒重试。失去 Wi-Fi 后手动刷新重连。

同一设备仅保留最新请求，排队或等待确认超过 10 分钟过期。连接、队列和回执状态保存在网关内存中，网关重启后清空。便签和偏好保存在 SQLite。状态为 idle、queued、sent、applied、uncached、failed 或 expired。applied 表示固件完成绘制流程并写入缓存，uncached 表示绘制完成但卡写入未成功。回执无法判断屏幕残影或用户是否看过内容。

使用受信局域网，按现有方式配置设备令牌和管理员密码。设备 ID 只用于选择配置和匹配回执。便签会存入网关及阅读器的轮换缓存，避免写入敏感信息。

## v0.9.11 每日数据

view=x4 的手动刷新和推送均带可选 daily 对象。月历、晨报和主机列表共用同一份快照。网关按北京时间从 ts 推导日期，固件据此计算公历网格。旧缓存没有 daily 时仍可翻月和查看基础天气、主机数据。

| 字段 | 规则 |
| --- | --- |
| lunar、zodiac | 快照日的农历日期、干支和生肖。其他月份仅展示公历网格 |
| temp_min、temp_max | 摄氏温度范围。天气关闭或采集失败时省略 |
| indoor_ts、indoor_c、indoor_hum | 最近一次遥测的时间戳、室内摄氏温度和相对湿度百分比。上报时间超过两小时或晚于快照时省略。单项缺值保留为空，零值有效 |
| online、attention | 可见主机中的在线数和告警主机数。先排除全局禁止和本阅读器隐藏项，再统计，最后才截取 24 台明细。在线主机也可能有告警 |

## 分批内容

v0.9.12 的米家、背单词与电子相框通过[独立接口](x4-cards.md)按需下载。推送不携带照片、单词批次或米家控制命令。

## v0.9.17 功能菜单

设备管理接口的 `config.menu` 有 `order`、`hidden` 和 `selected` 三个字段。`order` 是六个固定 ID 的完整排列，默认顺序是 `brief`、`dashboard`、`calendar`、`mijia`、`words`、`photos`。`hidden` 可为空，ID 不可重复且至少保留一项。`selected` 必须可见，默认是 `brief`。旧客户端 PUT 省略 `menu` 时保留已保存的菜单。

设置随精简快照的 `dashboard.menu` 下发，按当前阅读器 ID 读取，沿用手动刷新、推送和 SD 缓存。较旧固件忽略该字段。v0.9.17 会检查完整性，缺失或无效时使用内置顺序。读取与下发均沿用 24 KiB 限制。
