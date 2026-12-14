# 技术调研报告（ESP32-S3-ePaper-1.54 + 树莓派 Docker 网关）

> 调研日期：2026-12-09  
> 目标：在动手编码前，确认 V1 硬件深度休眠与局刷机制、OpenAI 语音与用量接口、米家无 HA 接入方式以及局域网主机状态采集方案。
>
> 本文保留当时的选型、候选方案与待核对项。现行部署和系统结构请查阅网关运维说明和系统架构。[网关运维说明](../../gateway/README.md) · [系统架构](../architecture.md)

---

## 1. 硬件关键坑与解法（Waveshare V1 + 黑白 1.54" 墨水屏）

### 1.1 电池供电与 Deep Sleep 自锁（`GPIO17`）
- **硬件机制**：本板电池供电没有机械自锁开关，由软件通过 `GPIO17`（`PWR_HOLD` / `BAT_Control`）控制供电锁存；`GPIO18`（`PWR`）负责按键检测。
- **常见坑**：进入 ESP32-S3 Deep Sleep 时，普通 GPIO 会复位/浮空，导致 `GPIO17` 拉低并直接物理断电，定时唤醒失效。
- **解法**：
  - 开机入口第一时间拉高 `GPIO17`；
  - 进入 Deep Sleep 前必须调用 `gpio_hold_en(GPIO_NUM_17)` + `gpio_deep_sleep_hold_en()` 锁定输出电平；
  - 长按 `PWR` 3 秒执行“彻底关机”时，主动释放 hold 并拉低 `GPIO17` 即可实现硬件断电。

### 1.2 墨水屏（SSD1681 / GDEY0154D67）跨 Deep Sleep 无闪烁局刷
- **控制器**：黑白双色 1.54"（200×200）采用 `SSD1681`（面板 `GDEY0154D67`），支持约 `0.3s` 局部快刷。
- **常见坑**：SSD1681 的局部刷新依赖内部 **旧帧 RAM (`0x26`)** 与 **新帧 RAM (`0x24`)** 做差分；如果在 Deep Sleep 期间切断墨水屏 3.3V 电源（`GPIO6`），SSD1681 内部旧帧 RAM 会清空，下次醒来直接局刷会出现发灰、残影或花屏。
- **最佳工程解法（RTC RAM 缓存旧帧）**：
  - 200×200 1-bit 显存仅占 **`5,000 字节`（~4.88 KB）**；
  - 实测本板启动日志中 **RTCRAM 可用空间为 `7 KiB`（`0x1FCC = 8,140 字节`）**，完全放得下完整上一帧缓冲区（`RTC_DATA_ATTR uint8_t prev_fb[5000]`）！
  - 每次 1 分钟唤醒流程：打开 `GPIO6` 供电 → 初始化 SSD1681 → 将 RTC RAM 中的 `prev_fb` 写回旧帧 RAM (`0x26`) → 将新画面写入新帧 RAM (`0x24`) → 执行 **无闪烁局刷（~0.3s）** → 更新 `prev_fb` → 关 `GPIO6` 电源 → 立刻回 Deep Sleep。
  - **效果**：既能在睡眠期间彻底切断墨水屏供电（省电），又能保证每分钟醒来都实现无闪烁局部快刷；每 `15~30` 次局刷穿插 1 次全刷清除残影。
- **待实测核对项（Phase 0 验证）**：
  - 社区资料对 `GPIO6`（`EPD3V3_EN`）的使能极性存在高/低电平两种说法，需在 Phase 0 拉取微雪官方 `waveshareteam/ESP32-S3-ePaper-1.54` 源码并结合实板确认；
  - 同时核对 `GPIO5`（`PCF85063 INT`）是否支持作为 `EXT0/EXT1` 唤醒源，配合 `GPIO18`（`PWR`）与 `GPIO0`（`BOOT`）实现“定时 + 按键”双唤醒。

### 1.3 存储空间分配（4 MB Flash + 2 MB Quad PSRAM + TF 卡）
- **4 MB Flash**：单应用分区约 `3.5 MB`（或双 OTA 分区各 `1.8 MB`，若功能较多建议优先单大分区 + USB 烧录，或精简后评估 OTA）。
- **TF 卡（FAT32，1-bit SDMMC `GPIO39/40/41`）**：
  - 存放 **中文字库**（16px / 20px / 24px 点阵，供时钟、天气、状态屏、AI 中文回答、电子书共用）；
  - 存放 **电子书 `/books/*.txt`**（UTF-8）及每本书的阅读偏移进度；
  - 存放可选的短提示音 WAV。
- **2 MB Quad PSRAM**：用于语音录制缓冲（16 kHz 16-bit 单声道 = `32 KB/s`，15 秒语音仅占 `480 KB`）、HTTP/JSON 缓冲与音频解码播放缓冲。

---

## 2. OpenAI（ChatGPT）语音链路与用量 API 调研

### 2.1 语音交互链路选型（运行于树莓派 `epaper-hub.local` Docker）
由于树莓派可自由访问外网，且 ESP32 只通过局域网 HTTP 与树莓派通信，网关端有两种推荐组合：

| 方案 | 链路 | 优点 | 缺点 |
| --- | --- | --- | --- |
| **方案 1（推荐，模块化）** | `gpt-4o-mini-transcribe` (STT) → `gpt-4o-mini` / `gpt-4o` (LLM + Tool Call) → `gpt-4o-mini-tts` 或免费 `edge-tts` | 1. 稳定支持 Function Calling（未来可直接语音控小米灯泡/插排）<br>2. 保留完整问答文本，适合同步显示在墨水屏<br>3. 后续平滑切换 Gemini / DeepSeek<br>4. 可选免费 `edge-tts` 省 TTS 费用 | 串行 3 步，总延迟约 `2~4s` |
| **方案 2（端到端单跳）** | `gpt-4o-mini-audio-preview` / `gpt-4o-audio-preview`（音频入 → 文本+音频出） | 单次调用延迟最低、保留语气情绪 | 音频 token 成本相对较高，切其他厂商模型不够统一 |

**建议**：网关默认采用 **方案 1**（`gpt-4o-mini-transcribe` + `gpt-4o-mini` + 可配置 `edge-tts` / `gpt-4o-mini-tts`），并在配置项里预留模型与 TTS 切换能力。

### 2.2 ChatGPT / OpenAI 用量查询机制
- **官方组织费用接口**：
  - `GET https://api.openai.com/v1/organization/costs?start_time=<ts>&bucket_width=1d`（按日统计美元花费，支持 `group_by=line_item`）
  - `GET https://api.openai.com/v1/organization/usage/completions`（按模型统计 token 用量）
- **关键权限限制**：
  - ⚠️ `/v1/organization/costs` 和 `/v1/organization/usage/*` **必须使用 Organization Admin Key（`sk-admin-...`）**，普通 Project API Key（`sk-proj-...`）会返回 `401/403`。
  - ⚠️ **ChatGPT Plus / Pro 网页订阅**没有官方公开的剩余额度查询 API。
- **网关双轨统计策略**：
  1. 若配置了 `OPENAI_ADMIN_KEY`：树莓派每 15~30 分钟拉取并缓存官方 `/v1/organization/costs`，在墨水屏显示 **今日花费 / 本月花费（USD）** 与调用量；
  2. 无论是否配置 Admin Key：网关同时在本地 SQLite 精确统计经由网关发出的每次请求的 **请求次数、Token 数与估算费用**，保证屏幕始终有准确数据。

---

## 3. 小米（米家）无 Home Assistant 接入方案

调研结论：在树莓派 Docker 中接入小米灯泡、插排等设备，**不依赖 Home Assistant**，首选开源 Python SDK **`Do1e/mijia-api`**（`pip install mijiaAPI`）。

- **能力覆盖**：
  - 支持读取米家全品类设备属性：灯泡（开关、亮度、色温）、智能插排/插座（总开关/分控开关、实时功率 W、当日电量）等；
  - 也支持反向控制（后续可直接注册为 ChatGPT Tool，实现语音开关灯/插排）。
- **认证与 Docker 持久化**：
  - 首次使用通过米家 App 扫码登录，认证凭据（JSON）持久化挂载到 Docker volume（如 `/data/mijia_auth.json`）；
  - 网关提供一个简易 Web 页面展示登录二维码，若数月后登录态过期，手机扫码即可无痛续期；
  - 网关后台按 `60~180 秒` 频率低频轮询并缓存设备状态，避免频繁请求云端触发限流。
- **可选补充**：对支持局域网协议的老款 Wi-Fi 插排/灯泡，可按需结合 `python-miio` 实现纯本地读取。

---

## 4. 局域网设备状态采集方案（树莓派 `epaper-hub.local` 聚合）

树莓派位于局域网核心位置，适合用 **插件化采集器** 统一抓取各类设备指标（CPU%、内存%、温度、在线状态、网速），再裁剪为极简 JSON（`< 1 KB`）供 ESP32 秒级拉取：

| 设备类型 | 推荐采集方式 | 优点 |
| --- | --- | --- |
| **树莓派本机 (`epaper-hub.local`)** | 容器内读 `/proc` / `psutil`（挂载宿主机 `/proc` 只读） | 零依赖，实时获取 CPU/RAM/SoC 温度/磁盘 |
| **OpenWrt / GL.iNet 路由器** | OpenWrt `ubus` JSON-RPC / `prometheus-node-exporter-lua` / SSH 只读命令；代理状态可直读 `mihomo` REST API | 无需重型组件，轻量准确 |
| **Linux 服务器 / NAS / Mac** | **优先**：`node_exporter` (`:9100`) 或 `Glances` Web API；**免安装备选**：SSH 免密执行单行轻量脚本 | 跨平台统一，支持只读安全隔离 |
| **无系统设备（AP/交换机等）** | ICMP Ping / TCP 端口探测 | 显示在线状态与延迟（ms） |

---

## 5. 参考开源项目

- 微雪官方硬件例程：<https://github.com/waveshareteam/ESP32-S3-ePaper-1.54>
- ESP-IDF SSD1681 / GDEY0154D67 驱动参考：<https://github.com/tuanpmt/esp_epaper>
- 小米米家 Python SDK：<https://github.com/Do1e/mijia-api>
- OpenAI Organization Costs API 文档：<https://platform.openai.com/docs/api-reference/usage>
