# ePaper Hub 系统架构

[文档索引](README.md)

---

## 1. 网关与设备客户端

树莓派网关提供数据采集、存储和服务接口。各客户端根据屏幕、联网方式和输入能力选择展示内容与交互方式。

| 客户端 | 连接方式与职责 | 入口 |
| --- | --- | --- |
| 微雪 1.54 | Wi-Fi 直连，或通过 iPhone 的 BLE 和 ZeroTier 中转。支持传感器、语音、七种显示模式及微雪 OTA | [固件参考](products/waveshare-154/firmware-reference.md) |
| Xteink X4 | CrossPoint 提供阅读功能。通过局域网 Wi-Fi 刷新看板、从树莓派获取签名固件版本。看板、月历与晨报共享 microSD 快照，米家、词卡和照片独立分批下载到卡 | [X4 产品文档](products/xteink-x4/README.md) |
| iPhone | 网关管理及微雪 BLE 中转、遥控与小组件 | [iPhone 客户端指南](../clients/ios/README.md) |
| Web | 网关同容器提供管理页 `/` 和全屏看板 `/kiosk` | [网关运维说明](../gateway/README.md) |

```mermaid
flowchart LR
    WS["微雪 1.54"]
    X4["Xteink X4"]
    IOS["iPhone 伴侣 App"]
    WEB["浏览器"]
    subgraph PI["树莓派网关"]
        API["Go · HTTP、设备、遥测与 OTA"]
        PY["Python · FastAPI 内部服务"]
        DATA["SQLite 与媒体文件"]
        PAGES["React 管理页与全屏看板"]
        COLLECT["天气、局域网与米家采集"]
    end

    WS <-->|"Wi-Fi · API 与微雪 OTA"| API
    WS <-->|"BLE · 遥控与中转"| IOS
    IOS <-->|"局域网或 ZeroTier"| API
    X4 -->|"Wi-Fi · 看板快照与 X4 OTA"| API
    WEB --> PAGES
    PAGES --> API
    API <--> DATA
    API <-->|Unix socket| PY
    PY <--> DATA
    COLLECT --> PY
```

---

X4 看板配置由 Go 的 [dashboard.go](../gateway/internal/hub/dashboard.go) 按阅读器写入 SQLite。React [配置页](../gateway/frontend/src/X4Dashboard.jsx)管理偏好，Python 采集服务在构建[精简快照](../contracts/kiosk-snapshot.md)时应用。阅读器使用快照本地切换详情，不额外访问网关。

## 2. 仓库目录与数据归属

| 路径 | 用途 |
| --- | --- |
| `clients/` | 按设备或客户端平台组织代码、工具链和安装入口。微雪与 X4 各自生成应用镜像 |
| `gateway/cmd/hub/`、`gateway/internal/hub/` | Go 进程管理、HTTP 路由、设备登记、遥测、发布和下载 |
| `gateway/backend/` | Python 内部服务，api/ 按管理、快照、媒体和语音分组，runtime.py 管理共享实例及鉴权 |
| `gateway/frontend/` | React 组件和管理页脚本，构建后由 Go 提供静态文件 |
| `contracts/` | 客户端与网关共用的接口字段及语义 |
| `docs/` | 系统架构及索引。 operations/ 存放运维流程，decisions/ 记录设计决策。`products/` 下按产品存放指南、硬件实测和原型，`research/` 保留跨产品调研，`mockups/` 提供原型入口，`assets/` 存放共享素材 |
| `tools/` | 在开发机上手动执行的探测和字库工具。X4 专用构建脚本跟随 `clients/xteink-x4/` |
| `gateway/data/` | 网关部署环境的持久化目录，包括数据库、加密密钥、媒体和 OTA 文件。由 Git 忽略 |
| `backups/` | 本机的固件恢复镜像及设备备份。由 Git 忽略 |
| `clients/*/build/`、`clients/waveshare-154/build_*/` | 客户端生成的构建产物。由 Git 忽略 |
| `.venv/` | 开发机的 Python 虚拟环境。由 Git 忽略 |

微雪出厂启动日志归入硬件档案。网关运行日志通过 `docker compose logs` 查看。[硬件档案](products/waveshare-154/hardware.md) · [网关运维说明](../gateway/README.md)

---

## 3. 核心网关 API

[设备登记](../contracts/device-registration.md) · [遥测与最近活动](../contracts/telemetry.md) · [发布操作](operations/firmware-release.md)

| 接口 | 方法 | 说明 |
| :--- | :--- | :--- |
| `/api/v1/health` | `GET` | 网关健康检查、版本与服务器时间戳 |
| `/api/v1/kiosk/snapshot` | `GET` | Web 看板和 X4 共用的天气、告警及主机快照。[接口约定](../contracts/kiosk-snapshot.md) |
| `/api/v1/x4/cards/{kind}` | `GET` | 米家、单词和照片，按批生成单色位图。[数据格式与权限](../contracts/x4-cards.md) |
| `/api/v1/x4/frame` | `GET` | 按批获取 X4 预览、两种全屏图与可选待机壁纸。[相框格式](../contracts/x4-cards.md) |
| `/api/admin/x4-frame` | `GET`、`PUT` | 全部 X4 共用的相框设置，与微雪独立 |
| `/api/v1/x4/reviews` | `POST` | 提交离线作答，收据与复习排程同一事务写入。[协议](../contracts/x4-cards.md) |
| `/api/admin/x4-study` | `GET` | 查看当前词库今日同步量及到期词数 |
| `/api/admin/x4-controls` | `GET`、`PUT` | X4 可操作的米家开关名单，默认空 |
| `/api/v1/x4/power` | `POST` | 核对设备令牌、一次性操作码和开关状态，202 代表指令已发送 |
| `/api/v1/weather` | `GET` | 城市实时天气、天气图标码与高低温 |
| `/api/v1/dashboard/lan` | `GET` | 局域网主机监控 + AI 用量统计汇总 |
| `/api/v1/dashboard/mijia` | `GET` | 防抖稳定排序后的米家设备状态列表 |
| `/api/v1/voice/ask` | `POST` | 语音/文本对话（4 轮 10 分钟记忆 + 米家控制 + TTS 音频 ID） |
| `/api/v1/voice/audio/{audio_id}` | `GET` | `16kHz 16-bit mono PCM` 流式音频下发 |
| `/api/v1/daily/calendar.epimg`、`/api/v1/daily/brief.epimg` | `GET` | 每日农历撕页日历与 08:00 晨间早报 200×200 1-bit 图包 |
| `/api/v1/ota/latest` & `/api/v1/ota/firmware.bin` | `GET` | 微雪固件版本、大小、SHA-256 与二进制流 |
| `/api/v1/ota/xteink-x4/latest`、`/api/v1/ota/xteink-x4/{filename}` | `GET` | X4 签名发布清单与镜像。[接口约定](../contracts/xteink-x4-ota.md) |
| `/api/v1/sync/manifest` | `GET` | 书库、字体、相册和设备配置的同步清单 |
| `/api/v1/sync/book/{book_id}/{filename}`、`/api/v1/sync/font/{font_id}/{filename}`、`/api/v1/sync/photo/{filename}` | `GET` | 下载电子书、字体与相册文件 |
| `/api/v1/vocab/deck` | `GET` | 词库词条下载 |
| `/api/v1/telemetry` | `POST` | 上报室内温湿度、电池电压与充电状态（自动保留 30 天） |
| `/api/admin/ai/overview` & `/api/admin/usage/stats` | `GET` | 7 日分天/分模型 AI 调用与费用分析（供 Web 与 iPhone AI 栏） |
| `/api/admin/ai/model` | `PUT` | 切换当前 AI 模型 |
| `/api/admin/voice/reset` | `POST` | 清空多轮对话记忆 |

## 4. 后续客户端

| 平台 | 规划 |
| --- | --- |
| Kindle Paperwhite 2（2013） | 完成 X4 实机验收后，再评估可运行的客户端形式、显示效果和恢复路径。确定实现后放在 `clients/kindle-pw2/` |
| macOS / Windows / Linux | 三个平台目前共用 `/kiosk` 网页。独立桌面应用确定需求后放在 `clients/desktop/`，复用现有网关和看板接口 |
