# iPhone 伴侣 App 的早期 BLE 中转设计

> 本文记录微雪 1.54 与 iPhone 的早期三标签方案及协议草案。当前应用包含桥接、遥控、AI 和设置四个标签。实际 UUID、帧类型与传输方式请查阅代码。[iPhone BLE 实现](../../clients/ios/ePaperHubApp/ePaperHubApp/BLEBridgeManager.swift) · [微雪 BLE 实现](../../clients/waveshare-154/main/ble_bridge.c)

> 目标：出门在外无家里 Wi-Fi 时，**ESP32-S3-ePaper-1.54** 通过低功耗蓝牙 **BLE 5.0** 自动连接你的 **iPhone**，由原生 SwiftUI App 在后台透明转发 HTTP 请求，经手机的 **ZeroTier 私有内网**直达家里树莓派 `http://epaper-hub.local:8080`，实现**零公网端口暴露、随时随地使用全功能**。

---

## 一、总体链路架构

```text
+---------------------------+       BLE 5.0 GATT        +-----------------------------+     ZeroTier VPN      +---------------------------+
| ESP32-S3-ePaper-1.54      |  <=====================>  | iPhone SwiftUI App          |  <=================>  | 树莓派 Docker Gateway     |
| (NimBLE Peripheral)       |  MTU 512 / 分包重组协议   | (CoreBluetooth Central      |  URLSession HTTP      | http://epaper-hub.local:8080   |
| - 优先连家里 Wi-Fi         |  ~30-60 KB/s              |  + bluetooth-central 后台)  |  X-Device-Token       | - 天气/NTP/主机/米家      |
| - 失败自动降级走 BLE 通道  |                           | - 手机端便携控制面板        |                       | - 语音 STT/AI/TTS/词典    |
+---------------------------+                           +-----------------------------+                       +---------------------------+
```

### 核心设计原则
1. **双通道透明切换（Wi-Fi 优先，BLE 自动兜底）**：
   - 在家连上家庭 Wi-Fi 时走原生高速 Wi-Fi（几百 KB/s，适合同步四大名著、8 套字体、相框图）。
   - 出门 3 秒连不上家庭 Wi-Fi 时，自动开启 **NimBLE** 广播，连上 iPhone 后无缝复用同一套 `gw_http_get / gw_http_post_json / gw_http_post_wav` 上层调用！
2. **后台无感运行（iOS `bluetooth-central`）**：
   - App 开启 `UIBackgroundModes: ["bluetooth-central"]` + **CoreBluetooth State Restoration**（`CBCentralManagerOptionRestoreIdentifierKey`）。
   - 即使 iPhone 锁屏放口袋，只要 ESP32 唤醒发出带固定 Service UUID 的 BLE 广播，iOS 会自动在后台唤醒 App 建立连接、完成 ZeroTier HTTP 转发并把结果写回 ESP32，全程无需掏手机点开 App！
3. **App 不只是“隐形中转”，更是好用的随身遥控器**：
   - 既然要装一个自己的原生 SwiftUI App，顺手把最常用的几个功能做成原生界面（极简 3 个 Tab，约 600–800 行 SwiftUI，零第三方 SDK 依赖！）。

---

## 二、BLE GATT 透传协议设计（极简可靠）

定义一个专属 GATT Service，把 HTTP 请求/响应做成**分帧流式透传**：

- **Service UUID**：`E9A90001-5343-4550-4150-455248554200`（`ePaperHub`）
- **Characteristic 1 — `TX`（ESP32 → iPhone，Notify，最大 509 字节/帧）**：ESP32 发送 HTTP 请求帧
- **Characteristic 2 — `RX`（iPhone → ESP32，Write Without Response，最大 509 字节/帧）**：iPhone 回传 HTTP 响应帧

### 分包帧头格式（仅 8 字节，极简高效）

```text
Byte 0:     Magic = 0xEP (0xE5)
Byte 1:     Frame Type (0x01=REQ_HEAD, 0x02=REQ_BODY, 0x03=REQ_END,
                        0x11=RSP_HEAD, 0x12=RSP_BODY, 0x13=RSP_END, 0xFF=ERR)
Byte 2..3:  Request ID (uint16 LE)
Byte 4..5:  Chunk Seq  (uint16 LE)
Byte 6..7:  Payload Len (uint16 LE)
Byte 8..N:  Payload (JSON Header 或 Raw Binary Body)
```

- **`REQ_HEAD` Payload（JSON）**：
  `{"m":"GET","p":"/api/v1/weather","t":"<device_token>"}`
  或语音：`{"m":"POST","p":"/api/v1/voice/ask?fmt=adpcm","t":"<token>","ct":"audio/adpcm"}`
- **`RSP_HEAD` Payload（JSON）**：
  `{"s":200,"len":1280}` + 后续 `RSP_BODY` 分片 + `RSP_END`。

### 带宽与耗时实测估算（iPhone BLE 5.0，MTU=512，CI=15ms）

| 场景 | 数据量 | BLE 预计耗时 | 体验 |
| --- | --- | --- | --- |
| 同步 NTP 时间 + 天气 + 遥测上报 | ~1.2 KB | **~0.15 秒** | 秒级无感 |
| 拉取 2A/2B/2C/2D 局域网/米家/AI 用量 | ~2–4 KB | **~0.25 秒** | 秒级无感 |
| 切换单词本（60 词 JSON） | ~12 KB | **~0.5 秒** | 极快 |
| 发送 4 秒语音（**IMA-ADPCM 4:1 压缩**） | ~32 KB | **~1.0 秒** | 流畅可用 |
| 传单张相框 1-bit 图（5 KB） | 5 KB | **~0.25 秒** | 秒传 |
| 传整本四大名著（2 MB） | 2 MB | ~50 秒 | 建议在家连 Wi-Fi 同步 |

> **关键优化**：树莓派 `ffmpeg` 原生支持解码 IMA-ADPCM，固件端加 40 行标准 IMA-ADPCM 编码器就能把 16kHz 语音体积直接缩小 **4 倍**，让 BLE 语音问答像 Wi-Fi 一样快！

---

## 三、iPhone SwiftUI 伴侣 App 的 3 个核心页面

工程目录规划：`clients/ios/ePaperHubApp/`（纯 SwiftUI + CoreBluetooth + URLSession，**iOS 16+**，零 CocoaPods / SPM 第三方依赖，Xcode 打开即编译装机）：

### Tab 1：连接与中转（Bridge）
- **连接状态卡片**：显示 ESP32 实时蓝牙信号（RSSI）、电池电量、室内温湿度、最近一次中转时间。
- **后台中转开关**：开启后支持锁屏后台自动重连与 ZeroTier 转发。
- **实时中转日志**：类似代理日志，直观看到每条转发（如 `GET /api/v1/weather -> 200 (142ms)`、`POST /api/v1/voice/ask -> 200 (1.8s)`）。
- **快捷按钮**：「一键校准时间与天气」「立刻同步单词/相框」。

### Tab 2：随身遥控（Remote）
- **实时 200×200 墨水屏状态 + 快捷指令**：
  - 手机上直接切米家在线开关/亮度/色温（复用 `http://epaper-hub.local:8080/api/admin/mijia`）；
  - **手机打字发给墨水屏语音助手**（或手机端直接语音/文字查牛津词典并一键推送到墨水屏）；
  - **从 iPhone 相册选图 → 一键裁切 1-bit 抖动 → 推送到树莓派相框/关机封面**（出门拍到好看的照片，手机点两下直接上墨水屏！）。

### Tab 3：设置（Settings）
- **网关地址**：默认 `http://epaper-hub.local:8080`（走 ZeroTier 内网 IP，也可填备用地址）。
- **Device Token**：扫码或粘贴填入，安全存入 iOS Keychain。
- **ZeroTier 连通性自检**：一键测试 `/api/v1/health`，绿灯即通。
- **Web 管理后台入口**：内置 `WKWebView` / SafariView 一键打开完整管理后台。

---

## 四、安装与签名说明（Mac + Xcode）

1. **零费用真机安装**：使用你当前的 Mac + Xcode（登录普通 Apple ID 即可），选择你的 iPhone 直接 `Run` 装机。
   - 免费个人 Apple ID 签名有效期 **7 天**（7 天后插线或在同 Wi-Fi 下点一次 Xcode `Run` 续签；若有 Apple Developer 账号则 1 年有效，也可直接发 TestFlight）。
2. **后台权限清单（`Info.plist`）**：
   - `NSBluetoothAlwaysUsageDescription`（蓝牙连接 ePaper Hub 并中转网络请求）
   - `NSLocalNetworkUsageDescription`（访问局域网/ZeroTier 树莓派网关 `epaper-hub.local`）
   - `UIBackgroundModes` → `bluetooth-central`
   - `NSAppTransportSecurity` → `NSAllowsArbitraryLoads: true`（允许访问内网 HTTP `epaper-hub.local:8080`）

---

## 五、分阶段实施计划（`v1.1`）

1. **阶段 1（ESP32 `v1.1` NimBLE 通道 + 闲置自动锁屏选项）**：
   - 在 `clients/waveshare-154/sdkconfig.defaults` 开启 `CONFIG_BT_ENABLED=y` + `CONFIG_BT_NIMBLE_ENABLED=y`（仅占 ~120 KB Flash，Flash 仍剩余 68%）；
   - 新增 `clients/waveshare-154/main/ble_bridge.c` 实现 GATT Service 与分包收发；
   - 在 `wifi_portal.c` 封装统一传输层：`Wi-Fi 优先 → 失败自动走 BLE 中转`，上层天气/监控/语音/同步代码零重复；
   - 顺手加入可选的 **「闲置自动锁屏封面」** 设置项。
2. **阶段 2（iPhone SwiftUI App `clients/ios/ePaperHubApp`）**：
   - 生成完整的 Xcode 工程（`project.pbxproj` / `XcodeGen` 配置 + SwiftUI 源码），Mac 上双击打开即可部署到你的 iPhone；
   - 实现 `BLEBridgeManager`（CoreBluetooth 后台扫描、自动重连、分包重组、`URLSession` 转发至 ZeroTier `epaper-hub.local:8080`）+ 3 个极简 Tab。
3. **阶段 3（联调验收）**：
   - 手机切 5G 流量 + 开启 ZeroTier（关闭家里 Wi-Fi），实测墨水屏自动走 BLE 刷天气、查 2A/2D 监控、语音问大模型并播报！
