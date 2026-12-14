import Charts
import SwiftUI
import UserNotifications

struct BridgeView: View {
    @EnvironmentObject var settings: AppSettingsStore
    @EnvironmentObject var bridge: BLEBridgeManager

    @State private var x4 = false
    @State private var gwOnline: Bool? = nil
    @State private var gwLatencyMs: Int = 0
    @State private var checkingGw: Bool = false

    // Telemetry Charts + LAN Alert Banner
    @State private var chartRangeHours: Int = 24
    @State private var chartMetric: Int = 0 // 0=温度, 1=湿度, 2=电量
    @State private var historyPoints: [TelemetryPoint] = []
    @State private var alertBanner: String = ""
    @State private var loadingHistory: Bool = false

    var body: some View {
        NavigationStack {
            List {
                // Critical LAN Host Alert Banner (if any server has high temp / full disk / offline)
                if !alertBanner.isEmpty {
                    Section {
                        HStack(spacing: 10) {
                            Image(systemName: "exclamationmark.triangle.fill")
                                .foregroundStyle(.white)
                                .padding(7)
                                .background(Color.red)
                                .clipShape(Circle())
                            VStack(alignment: .leading, spacing: 2) {
                                Text("局域网主机异常告警").font(.caption.bold()).foregroundStyle(.red)
                                Text(alertBanner).font(.subheadline)
                            }
                        }
                        .padding(.vertical, 2)
                    }
                }

                // BLE Connection Card
                Picker("目标设备", selection: $x4) {
                    Text("微雪 1.54").tag(false)
                    Text("Xteink X4").tag(true)
                }.pickerStyle(.segmented)
                FirmwarePanel(x4: x4).id(x4)
                if !x4 {
                    Section("微雪蓝牙桥接") {
                        HStack(spacing: 14) {
                            Image(systemName: bridge.isConnected ? "dot.radiowaves.left.and.right" : "antenna.radiowaves.left.and.right.slash")
                                .font(.title2)
                                .foregroundStyle(bridge.isConnected ? .green : .secondary)
                                .frame(width: 34)
                            VStack(alignment: .leading, spacing: 4) {
                                Text(bridge.isConnected ? "\(bridge.peripheralName) 已连接" : (bridge.isScanning ? "后台搜索 ePaperHub 中..." : bridge.bluetoothStateText))
                                    .font(.headline)
                                Text(bridge.isConnected ? "信号 \(bridge.rssi) dBm" : "唤醒墨水屏后 iPhone 将自动后台连接")
                                    .font(.caption)
                                    .foregroundStyle(.secondary)
                            }
                            Spacer()
                            if bridge.isConnected {
                                Button("刷新") { bridge.requestDeviceStatus() }
                                    .buttonStyle(.bordered)
                                    .controlSize(.small)
                            } else {
                                Button(bridge.isScanning ? "停止" : "扫描") {
                                    if bridge.isScanning { bridge.stopScanning() } else { bridge.startScanning() }
                                }
                                .buttonStyle(.borderedProminent)
                                .controlSize(.small)
                            }
                        }
                        .padding(.vertical, 4)

                        Toggle("锁屏后台自动中转 (ZeroTier)", isOn: $settings.backgroundBridgeEnabled)
                            .onChange(of: settings.backgroundBridgeEnabled) { enabled in
                                if enabled { bridge.startScanning() } else { bridge.disconnect(); bridge.stopScanning() }
                            }
                    }

                    // Device Telemetry Snapshot
                    if let st = bridge.deviceStatus {
                        Section("微雪最近上报") {
                            HStack {
                                metricTile(
                                    title: (st.chg == true) ? "充电中 ⚡" : "电量",
                                    value: st.bat_pct.map { "\($0)%" } ?? "—",
                                    sub: st.bat_v.map { String(format: "%.2fV", $0) } ?? "—"
                                )
                                Divider()
                                metricTile(title: "室内温度", value: st.temp_c.map { String(format: "%.1f°C", $0) } ?? "—", sub: st.hum_pct.map { "湿度 \(Int($0))%" } ?? "湿度 —")
                                Divider()
                                metricTile(title: "固件", value: st.ver ?? "—", sub: st.netModeName)
                            }
                            .frame(maxWidth: .infinity)
                            .padding(.vertical, 4)
                            LabeledContent("当前页面", value: st.modeName)
                            if let ssid = st.ssid, !ssid.isEmpty {
                                LabeledContent("已存 Wi-Fi", value: ssid)
                            }
                        }
                    }

                    // Telemetry History SwiftUI Charts (Temp / Humidity / Battery)
                    Section {
                        HStack {
                            Picker("指标", selection: $chartMetric) {
                                Text("温度 °C").tag(0)
                                Text("湿度 %").tag(1)
                                Text("电量 %").tag(2)
                            }
                            .pickerStyle(.segmented)

                            Picker("范围", selection: $chartRangeHours) {
                                Text("24h").tag(24)
                                Text("7天").tag(168)
                            }
                            .pickerStyle(.segmented)
                            .frame(width: 96)
                            .onChange(of: chartRangeHours) { _ in
                                Task { await loadHistory() }
                            }
                        }

                        if historyPoints.count < 2 {
                            Text(loadingHistory ? "加载历史曲线中..." : "暂无足够历史数据（设备每次联网同步都会自动记录温度、湿度与电量）")
                                .font(.caption)
                                .foregroundStyle(.secondary)
                                .padding(.vertical, 12)
                        } else {
                            Chart(historyPoints) { pt in
                                let val = metricValue(pt)
                                LineMark(
                                    x: .value("时间", pt.date),
                                    y: .value("数值", val)
                                )
                                .interpolationMethod(.catmullRom)
                                .foregroundStyle(metricColor)

                                AreaMark(
                                    x: .value("时间", pt.date),
                                    y: .value("数值", val)
                                )
                                .interpolationMethod(.catmullRom)
                                .foregroundStyle(metricColor.opacity(0.16))
                            }
                            .frame(height: 156)
                            .padding(.vertical, 4)

                            if let latest = historyPoints.last, let first = historyPoints.first {
                                let cur = metricValue(latest)
                                let minV = historyPoints.map(metricValue).min() ?? cur
                                let maxV = historyPoints.map(metricValue).max() ?? cur
                                HStack {
                                    Text(String(format: "最低 %.1f · 最高 %.1f · 最新 %.1f%@", minV, maxV, cur, metricUnit))
                                        .font(.caption2)
                                        .foregroundStyle(.secondary)
                                    Spacer()
                                    if chartMetric == 2, let b0 = first.bat_pct, let b1 = latest.bat_pct, b0 > b1 {
                                        let hrs = max(1.0, Double(latest.ts - first.ts) / 3600.0)
                                        let dropPerDay = Double(b0 - b1) / hrs * 24.0
                                        if dropPerDay > 0.5 {
                                            let estDays = Double(b1) / dropPerDay
                                            Text(String(format: "约剩 %.1f 天", estDays))
                                                .font(.caption2.bold())
                                                .foregroundStyle(.green)
                                        }
                                    }
                                }
                            }
                        }
                    } header: {
                        HStack {
                            Text("温湿度与电池续航曲线")
                            Spacer()
                            Button("刷新") { Task { await loadHistory() } }
                                .font(.caption)
                        }
                    }
                }
                // Raspberry Pi ZeroTier Gateway Status
                Section("树莓派 ZeroTier 网关") {
                    HStack {
                        Circle()
                            .fill(gwOnline == true ? Color.green : (gwOnline == false ? Color.red : Color.gray))
                            .frame(width: 10, height: 10)
                        VStack(alignment: .leading, spacing: 2) {
                            Text(settings.normalizedBaseURL)
                                .font(.subheadline.monospaced())
                            if let online = gwOnline {
                                Text(online ? "连通正常 · 延迟 \(gwLatencyMs) ms" : "无法访问（请确认 ZeroTier 已开启）")
                                    .font(.caption)
                                    .foregroundStyle(online ? .green : .red)
                            } else {
                                Text("点击右侧测试树莓派连通性")
                                    .font(.caption)
                                    .foregroundStyle(.secondary)
                            }
                        }
                        Spacer()
                        Button(checkingGw ? "检测中" : "自检") {
                            Task { await testGateway() }
                        }
                        .disabled(checkingGw)
                        .buttonStyle(.bordered)
                        .controlSize(.small)
                    }
                }

                // Live Proxy Logs
                Section {
                    if bridge.logs.isEmpty {
                        Text("暂无中转记录。出门连不上家里 Wi-Fi 时，墨水屏所有天气、监控、语音请求都会自动经过这里转发。")
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    } else {
                        ForEach(bridge.logs) { log in
                            VStack(alignment: .leading, spacing: 3) {
                                HStack {
                                    Text(log.method)
                                        .font(.caption2.bold().monospaced())
                                        .padding(.horizontal, 5)
                                        .padding(.vertical, 2)
                                        .background(Color.primary.opacity(0.08))
                                        .clipShape(RoundedRectangle(cornerRadius: 4))
                                    Text(log.path)
                                        .font(.caption.monospaced())
                                        .lineLimit(1)
                                    Spacer()
                                    Text(log.method == "BLE" ? (log.statusCode == 200 ? "已执行" : log.statusCode == 202 ? "检查中" : "未完成") : String(log.statusCode))
                                        .font(.caption2.bold().monospaced())
                                        .foregroundStyle(log.statusCode == 200 ? .green : .red)
                                }
                                HStack {
                                    Text(log.timestamp, style: .time)
                                    Text("· \(log.durationMs)ms · \(log.bytes)B · \(log.note)")
                                }
                                .font(.caption2)
                                .foregroundStyle(.secondary)
                            }
                            .padding(.vertical, 2)
                        }
                    }
                } header: {
                    HStack {
                        Text("实时中转日志")
                        Spacer()
                        if !bridge.logs.isEmpty {
                            Button("清空") { bridge.logs.removeAll() }
                                .font(.caption)
                        }
                    }
                }
            }
            .navigationTitle("设备")
            .refreshable {
                await testGateway()
                await loadHistory()
                if bridge.isConnected { bridge.requestDeviceStatus() }
            }
            .task {
                requestAlertNotificationAuth()
                await testGateway()
                await loadHistory()
            }
        }
    }

    private func metricValue(_ pt: TelemetryPoint) -> Double {
        switch chartMetric {
        case 1: return pt.hum_pct ?? 0
        case 2: return Double(pt.bat_pct ?? 0)
        default: return pt.temp_c ?? 0
        }
    }

    private var metricUnit: String {
        chartMetric == 0 ? "°C" : "%"
    }

    private var metricColor: Color {
        switch chartMetric {
        case 1: return .blue
        case 2: return .green
        default: return .orange
        }
    }

    private func metricTile(title: String, value: String, sub: String) -> some View {
        VStack(spacing: 3) {
            Text(title).font(.caption2).foregroundStyle(.secondary)
            Text(value).font(.headline.monospacedDigit())
            Text(sub).font(.caption2).foregroundStyle(.secondary)
        }
        .frame(maxWidth: .infinity)
    }

    private func testGateway() async {
        checkingGw = true
        let (ok, ms) = await bridge.gatewayAPI.checkHealth(baseURL: settings.normalizedBaseURL)
        gwOnline = ok
        gwLatencyMs = ms
        checkingGw = false
    }

    private func loadHistory() async {
        loadingHistory = true
        if let res = try? await bridge.gatewayAPI.fetchTelemetryHistory(baseURL: settings.normalizedBaseURL, hours: chartRangeHours) {
            historyPoints = res.points ?? []
            let newAlert = res.alert_banner ?? ""
            alertBanner = newAlert
            if !newAlert.isEmpty {
                postHostAlertNotificationIfNeeded(newAlert)
            }
        }
        loadingHistory = false
    }

    private func requestAlertNotificationAuth() {
        UNUserNotificationCenter.current().requestAuthorization(options: [.alert, .sound]) { _, _ in }
    }

    private func postHostAlertNotificationIfNeeded(_ alertText: String) {
        let now = Date().timeIntervalSince1970
        let lastText = UserDefaults.standard.string(forKey: "lastHostAlertText") ?? ""
        let lastTs = UserDefaults.standard.double(forKey: "lastHostAlertTs")
        if alertText == lastText && (now - lastTs) < 900 { return }
        UserDefaults.standard.set(alertText, forKey: "lastHostAlertText")
        UserDefaults.standard.set(now, forKey: "lastHostAlertTs")

        let content = UNMutableNotificationContent()
        content.title = "ePaper Hub 主机异常告警"
        content.body = alertText
        content.sound = .default
        let req = UNNotificationRequest(identifier: "epaper.host.alert", content: content, trigger: nil)
        UNUserNotificationCenter.current().add(req, withCompletionHandler: nil)
    }
}

private struct ReaderList: Decodable {
    struct Reader: Decodable, Identifiable {
        let id: String
        let name: String
        let fw_ver: String?
        let fw_release: Int?
        let bat_pct: Int?
        let last_seen: Double?
    }
    let devices: [Reader]
}

private struct FirmwarePanel: View {
    @EnvironmentObject var settings: AppSettingsStore
    @EnvironmentObject var bridge: BLEBridgeManager
    let x4: Bool
    @State private var readers: [ReaderList.Reader] = []
    @State private var readerError = ""
    @State private var stable = ""
    @State private var release: Int?
    @State private var status = "正在检查…"
    @State private var checked: Date?
    @State private var confirm = false
    @State private var refresh = 0

    private func comparison(_ current: String?, _ serial: Int? = nil) -> String {
        guard let current, !stable.isEmpty else { return "" }
        let result: ComparisonResult
        if x4, let release, let serial = serial ?? (current.hasPrefix("r") ? Int(current.dropFirst()) : nil) {
            result = serial == release ? .orderedSame : serial > release ? .orderedDescending : .orderedAscending
        } else {
            guard current.hasPrefix("v"), stable.hasPrefix("v") else { return "" }
            result = current.compare(stable, options: .numeric)
        }
        switch result {
        case .orderedAscending: return "可更新"
        case .orderedDescending: return "设备领先"
        case .orderedSame: return "版本一致"
        }
    }

    var body: some View {
        Section(x4 ? "X4 · 只读" : "微雪 1.54 · 维护") {
            LabeledContent("网关稳定版", value: stable.isEmpty ? status : stable)
            if x4 {
                if !readerError.isEmpty { Text(readerError).font(.caption) }
                ForEach(readers) { reader in
                    VStack(alignment: .leading, spacing: 4) {
                        LabeledContent(reader.name, value: reader.fw_ver ?? "尚未上报")
                        let ts = reader.last_seen ?? 0
                        Text(ts > 0 ? "最近请求 " + Date(timeIntervalSince1970: ts).formatted() : "暂无请求记录")
                        Text((reader.bat_pct.map { "电量 \($0)%  " } ?? "") + comparison(reader.fw_ver, reader.fw_release))
                    }.font(.subheadline)
                }
                Text("在 X4 上刷新看板或检查更新。r1 和 r2 需在设备上核对版本。").font(.caption)
            } else {
                let current = bridge.deviceStatus?.ver
                LabeledContent("蓝牙上报", value: current ?? "尚未上报")
                let result = comparison(current)
                if !result.isEmpty { Text(result).font(.caption) }
                Button("升级微雪固件") { confirm = true }
                    .disabled(!bridge.isConnected || result != "可更新")
                    .confirmationDialog("微雪 1.54 · \(current ?? "—") → \(stable)", isPresented: $confirm, titleVisibility: .visible) {
                        Button("确认升级至 \(stable)") { _ = bridge.sendRemoteOTA(version: stable) }
                        Button("取消", role: .cancel) {}
                    }
                if !bridge.remoteStatus.isEmpty { Text(bridge.remoteStatus).font(.footnote) }
            }
            HStack {
                Button("检查版本") { refresh += 1 }
                Spacer()
                if let checked { Text(checked, style: .time).font(.caption).foregroundStyle(.secondary) }
            }
        }
        .onChange(of: settings.deviceToken) { _ in refresh += 1 }
        .task(id: "\(settings.normalizedBaseURL)#\(refresh)") { await load() }
    }

    private func get(_ path: String) async throws -> Data {
        let (code, data) = try await bridge.gatewayAPI.forwardRaw(
            baseURL: settings.normalizedBaseURL, token: settings.deviceToken,
            method: "GET", path: path, contentType: "", body: nil)
        guard code == 200 else { throw GatewayError.httpError(code, "网关错误") }
        return data
    }

    private func describe(_ error: Error, missing: String) -> String {
        if case GatewayError.httpError(let code, _) = error {
            if code == 404 { return missing }
            if code == 401 || code == 403 { return "需要登录或设备令牌无效" }
            return "网关返回 HTTP \(code)"
        }
        if (error as? URLError)?.code == .timedOut { return "网关超时" }
        return error is DecodingError ? "响应格式不兼容" : "无法连接网关"
    }

    private func load() async {
        stable = ""
        status = "正在检查…"
        readers = []
        readerError = ""
        checked = nil
        release = nil
        if !x4 { bridge.requestDeviceStatus() }
        do {
            let data = try await get(x4 ? "/api/v1/ota/xteink-x4/latest" : "/api/v1/ota/latest")
            let info = try JSONDecoder().decode(OtaLatestInfo.self, from: data)
            guard !Task.isCancelled else { return }
            release = info.release
            stable = info.available == false ? "" : info.version ?? info.release.map { "r\($0)" } ?? ""
            status = "未发布"
        } catch {
            guard !Task.isCancelled else { return }
            status = describe(error, missing: "未发布")
        }
        checked = Date()
        guard x4 else { return }
        do {
            let data = try await get("/api/v1/devices/xteink-x4")
            guard !Task.isCancelled else { return }
            readers = try JSONDecoder().decode(ReaderList.self, from: data).devices
        } catch {
            guard !Task.isCancelled else { return }
            readerError = describe(error, missing: "当前网关尚不支持 X4 上报查询")
        }
    }
}
