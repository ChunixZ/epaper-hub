import Charts
import SwiftUI

struct BridgeView: View {
    @EnvironmentObject private var navigation: CompanionNavigation
    @EnvironmentObject private var gateway: GatewayStore
    @EnvironmentObject private var settings: AppSettingsStore
    @EnvironmentObject private var bridge: BLEBridgeManager

    var body: some View {
        NavigationStack(path: $navigation.devicePath) {
            List {
                DeviceListSection()
            }
            .navigationTitle("设备")
            .navigationDestination(for: DeviceRoute.self) { route in
                DevicePage(device: route.device, readerID: route.readerID)
                    .id([settings.normalizedBaseURL, settings.deviceToken, String(describing: route)])
            }
            .refreshable {
                if bridge.isConnected { bridge.requestDeviceStatus() }
                await gateway.refreshOverview()
            }
        }
    }
}

private struct DevicePage: View {
    @EnvironmentObject var settings: AppSettingsStore
    @EnvironmentObject var gateway: GatewayStore
    @EnvironmentObject var bridge: BLEBridgeManager

    @Environment(\.scenePhase) private var scenePhase
    @EnvironmentObject var navigation: CompanionNavigation
    @Environment(\.dynamicTypeSize) private var typeSize
    let device: CompanionDevice
    let readerID: String?
    @State private var chartRangeHours = 24
    @State private var chartMetric = TelemetryMetric.temperature
    private var snapshot: DeviceReadings<LANHostSnapshot> { gateway.snapshot }
    @StateObject private var history = DeviceReadings<TelemetryHistoryResponse>()

    @StateObject private var firmware = DeviceReadings<OtaLatestInfo>()
    private var readers: DeviceReadings<ReaderList> { gateway.readers }
    @State private var checked: Date?

    var body: some View {
        List {
            if device.supports(.mode) {
                waveshareSummary
            } else {
                readerSummary
            }
            if device.supports(.mode) {
                Section("设备操作") {
                    Button("立即锁屏") { _ = bridge.sendRemoteLock() }
                        .disabled(!bridge.isConnected)
                    Button("同步资源") { _ = bridge.sendRemoteSync() }
                        .disabled(!bridge.isConnected)
                    NavigationLink("Wi-Fi 与联网方式") { DeviceNetworkView() }
                }
                historySection
                StatusReportingSection()
            }
            firmwareSection
            diagnostics
        }
        .navigationTitle(device.rawValue)
        .navigationBarTitleDisplayMode(.inline)
        .refreshable {
            async let hosts = gateway.refreshSnapshot()
            async let versions: Void = loadVersions()
            if device.supports(.mode) { await loadHistory() }
            _ = await (hosts, versions)
        }
        .task { await loadVersions() }
        .task(id: device.supports(.mode) && scenePhase == .active ? chartRangeHours : nil) {
            guard device.supports(.mode), scenePhase == .active else { return }
            if history.value?.hours != chartRangeHours { history.invalidate(clear: true) }
            await poll(every: 300, load: loadHistory)
        }
        .onChange(of: scenePhase) { phase in
            if phase != .active { stopRefreshing() }
        }
        .onDisappear { stopRefreshing() }
    }

    private var waveshareSummary: some View {
        Section {
            let status = bridge.deviceStatus
            VStack(alignment: .leading, spacing: 10) {
                AdaptiveRow {
                    Label(bridge.connectionTitle,
                          systemImage: bridge.isConnected ? "dot.radiowaves.left.and.right" : "antenna.radiowaves.left.and.right.slash")
                        .font(.headline)
                        .foregroundStyle(bridge.isConnected ? Color.green : .secondary)
                    Spacer(minLength: 0)
                    ConnectionButton()
                }
                if !bridge.isConnected && !bridge.isConnecting {
                    Text(bridge.isScanning ? "唤醒微雪后等待连接" : bridge.bluetoothStateText)
                        .font(.caption).foregroundStyle(.secondary)
                }
                AdaptiveRow {
                    Text((status?.chg == true ? "USB 供电 " : "电量 ") + (status?.bat_pct.map { "\($0)%" } ?? "—"))
                        .monospacedDigit()
                    Spacer(minLength: 0)
                    Text("当前模式 · " + (status?.modeName ?? "—"))
                }
                .font(.subheadline)
                Text("最近上报 · " + (bridge.lastStatusReceivedAt?.formatted(date: .abbreviated, time: .standard) ?? "暂无"))
                    .font(.caption).foregroundStyle(.secondary)
                if let status, status.clock_ts != nil || status.telemetry_ts != nil || status.diag_ts != nil {
                    DisclosureGroup("最近同步成功时间") {
                        ForEach([("校时", status.clock_ts), ("遥测", status.telemetry_ts), ("诊断", status.diag_ts)], id: \.0) { label, ts in
                            LabeledContent(label, value: ts.map { Date(timeIntervalSince1970: TimeInterval($0))
                                .formatted(date: .abbreviated, time: .standard) } ?? "暂无")
                        }
                    }
                    .font(.caption)
                }
                Divider()
                AdaptiveRow {
                    metric("室内温度", status?.temp_c.map { String(format: "%.1f°C", $0) }, "thermometer.medium")
                    metric("相对湿度", status?.hum_pct.map { String(format: "%.0f%%", $0) }, "humidity")
                }
                AdaptiveRow {
                    ModeMenu()
                    Button { navigation.open(.photo) } label: { ActionLabel("推图", "photo") }
                    Button { navigation.open(.note) } label: { ActionLabel("便签", "note.text") }
                }
                .buttonStyle(.bordered)
                if !bridge.remoteStatus.isEmpty {
                    Text(bridge.remoteStatus).font(.footnote).foregroundStyle(.secondary)
                }
            }
            .padding(.vertical, 4)
            updateStatus
            if let target = updateTarget, let info = firmware.value {
                UpgradeButton(info: info, version: target, title: "有可用更新 · " + target)
            }
        }
    }

    private func metric(_ name: String, _ value: String?, _ icon: String) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            Label(name, systemImage: icon).font(.caption).foregroundStyle(.secondary)
            Text(value ?? "—").font(.title2.bold().monospacedDigit())
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .accessibilityElement(children: .combine)
    }

    private var readerSummary: some View {
        Section("X4 · 网关记录（只读）") {
            if let failure = readers.failure {
                Text(failure + (readers.value == nil ? "" : "，显示上次记录")).foregroundStyle(.orange)
            }
            if let list = readers.value {
                if list.devices.filter({ readerID == nil || $0.id == readerID }).isEmpty { Text("网关暂无该 X4 记录") }
                ForEach(list.devices.filter { readerID == nil || $0.id == readerID }) { reader in
                    VStack(alignment: .leading, spacing: 8) {
                        Text(reader.name).font(.headline)
                        LabeledContent("最近请求", value: reader.lastRequest)
                        LabeledContent("电量", value: reader.bat_pct.map { "\($0)%" } ?? "—")
                        LabeledContent("固件", value: reader.version ?? "尚未上报")
                        if firmware.failure == nil, let comparison = firmware.value?.compare(reader.version, serial: reader.fw_release) {
                            Text(comparisonLabel(comparison)).font(.caption).foregroundStyle(.secondary)
                        }
                    }
                    .font(.subheadline)
                }
            } else if readers.loading {
                ProgressView("读取 X4 上报…")
            }
            Text("在 X4 上刷新看板或检查更新。r1 和 r2 需在设备上核对版本。")
                .font(.footnote).foregroundStyle(.secondary)
        }
    }

    private var updateTarget: String? {
        guard device.supports(.mode), bridge.isConnected, bridge.firmwareUpdate?.isPending != true,
              !firmware.loading, firmware.failure == nil,
              firmware.value?.compare(bridge.deviceStatus?.ver) == .orderedAscending else { return nil }
        return firmware.value?.stableVersion
    }

    private func comparisonLabel(_ result: ComparisonResult) -> String {
        switch result {
        case .orderedAscending: return "可更新"
        case .orderedSame: return "版本一致"
        case .orderedDescending: return "设备领先"
        }
    }

    @ViewBuilder
    private var updateStatus: some View {
        if let update = bridge.currentUpdate {
            HStack(alignment: .firstTextBaseline) {
                if update.isPending {
                    ProgressView().controlSize(.small)
                } else if update.phase == .confirmed {
                    Image(systemName: "checkmark.circle.fill").foregroundStyle(.green)
                } else {
                    Image(systemName: "exclamationmark.triangle").foregroundStyle(.orange)
                }
                Text(update.message).font(.footnote)
            }
        } else if bridge.firmwareUpdate?.isPending == true {
            Text("已连接其他微雪，等待原设备重连后核对升级结果。").font(.footnote)
        }
    }

    private var firmwareSection: some View {
        Section(device.supports(.mode) ? "固件维护" : "X4 固件版本") {
            if device.supports(.mode) {
                LabeledContent("当前版本", value: bridge.deviceStatus?.ver ?? "尚未上报")
            }
            if let failure = firmware.failure {
                Text(failure).foregroundStyle(.orange)
            } else {
                LabeledContent("网关稳定版", value: firmware.value?.stableVersion ?? (firmware.loading ? "检查中…" : "未发布"))
                if let target = updateTarget, let info = firmware.value {
                    LabeledContent("升级包", value: info.packageDescription)
                    Text(info.releaseNotes).font(.footnote).foregroundStyle(.secondary)
                    UpgradeButton(info: info, version: target, title: "升级微雪固件")
                } else if device.supports(.mode), bridge.firmwareUpdate?.isPending != true, let comparison = firmware.value?.compare(bridge.deviceStatus?.ver) {
                    Text(comparisonLabel(comparison)).font(.footnote)
                }
            }
            if device.supports(.mode) { updateStatus }
            AdaptiveRow {
                Button("检查版本") { Task { await loadVersions() } }
                    .disabled(firmware.loading || readers.loading)
                Spacer(minLength: 0)
                if let checked { Text(checked, style: .time).font(.caption).foregroundStyle(.secondary) }
            }
        }
    }

    private var diagnostics: some View {
        Section("连接诊断") {
            AdaptiveRow {
                VStack(alignment: .leading, spacing: 4) {
                    Text(settings.normalizedBaseURL).font(.subheadline.monospaced())
                    if let failure = snapshot.failure {
                        Text(failure).font(.caption).foregroundStyle(.red)
                    } else if snapshot.value != nil {
                        Text("网关正常 · 延迟 \(gateway.latencyMs ?? 0) ms").font(.caption).foregroundStyle(.green)
                    } else {
                        Text("正在连接网关…").font(.caption).foregroundStyle(.secondary)
                    }
                }
                Spacer(minLength: 0)
                Button(snapshot.loading ? "检测中" : "自检") { Task { await gateway.refreshSnapshot() } }
                    .disabled(snapshot.loading).buttonStyle(.bordered)
            }
            if device.supports(.mode) {
                DisclosureGroup("微雪蓝牙与后台中转") {
                    Toggle("锁屏后台自动中转", isOn: $settings.backgroundBridgeEnabled)
                        .onChange(of: settings.backgroundBridgeEnabled) { enabled in
                            if enabled {
                                bridge.startScanning()
                            } else {
                                bridge.disconnect()
                                bridge.stopScanning()
                            }
                        }
                    if bridge.isConnected {
                        LabeledContent("蓝牙设备", value: bridge.peripheralName)
                        BLERSSIRow(diagnostics: bridge.diagnostics)
                    }
                    if let ms = bridge.connectionMS {
                        LabeledContent("上次连接耗时", value: "\(ms) ms")
                    }
                    if let reason = bridge.lastDisconnect {
                        LabeledContent("最近断开", value: reason)
                    }
                    if let result = bridge.reconnectStatus {
                        LabeledContent("重连状态", value: result)
                    }
                    if let status = bridge.deviceStatus {
                        LabeledContent("联网方式", value: status.netModeName)
                        if let ssid = status.ssid, !ssid.isEmpty { LabeledContent("已存 Wi-Fi", value: ssid) }
                        if let volts = status.bat_v { LabeledContent("电压", value: String(format: "%.2f V", volts)) }
                    }
                }
                BLELogDisclosure(diagnostics: bridge.diagnostics)
            }
        }
    }

    private func loadVersions() async {
        if device.supports(.mode) && bridge.isConnected { bridge.requestDeviceStatus() }
        async let version: OtaLatestInfo? = firmware.refresh {
            try await get(device.firmwarePath, missing: "尚未发布稳定版")
        }
        if device == .x4 {
            await gateway.refreshReaders()
        }
        _ = await version
        if !Task.isCancelled { checked = Date() }
    }

    private func get<T: Decodable>(_ path: String, missing: String) async throws -> T {
        let (code, data) = try await gateway.api.forwardRaw(
            baseURL: settings.normalizedBaseURL, token: settings.deviceToken,
            method: "GET", path: path, contentType: "", body: nil)
        if code == 404 { throw GatewayError.unavailable(missing) }
        guard code == 200 else { throw GatewayError.httpError(code, "网关错误") }
        return try JSONDecoder().decode(T.self, from: data)
    }

    private var historySection: some View {
        Section {
            VStack(alignment: .leading, spacing: 12) {
                if typeSize >= .xxLarge {
                    historyPickers.pickerStyle(.menu)
                } else {
                    historyPickers.pickerStyle(.segmented)
                }
                if let failure = history.failure {
                    Text("更新失败 · \(failure)" + (history.value == nil ? "" : "，显示上次数据"))
                        .font(.caption).foregroundStyle(.orange)
                }
                if let data = history.value, data.hours == chartRangeHours {
                    TelemetryChart(points: data.points, metric: chartMetric)
                    if chartMetric == .battery, history.failure == nil,
                       bridge.deviceStatus?.chg == true || data.points.last?.usb_powered == true {
                        Text("检测到 USB 供电，暂停续航估算").font(.caption2).foregroundStyle(.secondary)
                    } else if chartMetric == .battery, history.failure == nil,
                       let estimate = BatteryEstimate(points: data.points, charging: bridge.deviceStatus?.chg == true) {
                        Text(String(format: "按最近 %.0f 小时放电估算，约剩 %.1f 天", estimate.hours, estimate.remainingDays))
                            .font(.caption2.bold()).foregroundStyle(.green)
                    }
                } else if history.failure == nil {
                    Text("加载历史曲线中…").font(.caption).foregroundStyle(.secondary)
                }
            }
        } header: {
            AdaptiveRow {
                Text("温湿度与电量趋势")
                Spacer()
                Button("刷新") { Task { await loadHistory() } }
                    .disabled(history.loading)
                    .font(.caption)
            }
        }
    }

    @ViewBuilder
    private var historyPickers: some View {
        Picker("指标", selection: $chartMetric) {
            ForEach(TelemetryMetric.allCases, id: \.self) { Text($0.rawValue) }
        }
        Picker("范围", selection: $chartRangeHours) {
            Text("24 小时").tag(24)
            Text("7 天").tag(168)
        }
    }

    private func poll(every seconds: UInt64, load: () async -> Void) async {
        while !Task.isCancelled {
            await load()
            do { try await Task.sleep(for: .seconds(seconds)) }
            catch { return }
        }
    }

    private func stopRefreshing() {
        history.invalidate()
    }

    private func loadHistory() async {
        let hours = chartRangeHours
        let baseURL = settings.normalizedBaseURL
        await history.refresh {
            try await gateway.api.fetchTelemetryHistory(baseURL: baseURL, hours: hours)
        }
    }

}

private struct TelemetryChart: View {
    let points: [TelemetryPoint]
    let metric: TelemetryMetric

    private var color: Color {
        switch metric {
        case .temperature: return .orange
        case .humidity: return .blue
        case .battery: return .green
        }
    }

    var body: some View {
        let samples = metric.samples(in: points)
        if let last = samples.last {
            let values = samples.map(\.value)
            let groups = Dictionary(grouping: samples, by: \.segment)
            Chart(samples) { sample in
                if groups[sample.segment]?.count == 1 {
                    PointMark(x: .value("时间", sample.date), y: .value("数值", sample.value))
                        .foregroundStyle(color)
                } else {
                    LineMark(x: .value("时间", sample.date), y: .value("数值", sample.value),
                             series: .value("连续采样", sample.segment))
                        .foregroundStyle(color)
                }
            }
            .frame(height: 156)
            Text(String(format: "最低 %.1f · 最高 %.1f · 最新 %.1f%@", values.min() ?? last.value,
                        values.max() ?? last.value, last.value, metric.unit))
                .font(.caption).foregroundStyle(.secondary)
            Text("最新采样 " + last.date.formatted(date: .abbreviated, time: .standard))
                .font(.caption2).foregroundStyle(.secondary)
        } else {
            Text("所选时段暂无此项读数").font(.caption).foregroundStyle(.secondary)
        }
    }
}

private struct UpgradeButton: View {
    @EnvironmentObject var bridge: BLEBridgeManager
    let info: OtaLatestInfo
    let version: String
    let title: String
    @State private var confirm = false
    @State private var deviceID: UUID?

    var body: some View {
        Button {
            deviceID = bridge.currentDeviceID
            confirm = deviceID != nil
        } label: {
            Label(title, systemImage: "arrow.down.circle")
        }
        .confirmationDialog("微雪 1.54 · \(bridge.deviceStatus?.ver ?? "—") → \(version)",
                            isPresented: $confirm, titleVisibility: .visible) {
            Button("确认升级至 \(version)") {
                if let deviceID { _ = bridge.sendRemoteOTA(version: version, deviceID: deviceID) }
            }
            Button("取消", role: .cancel) {}
        } message: {
            Text("升级包 \(info.packageDescription)\n\(info.releaseNotes)\n\n升级期间请保持供电。重启并重连后将自动核对版本。")
        }
    }
}

private struct BLERSSIRow: View {
    @ObservedObject var diagnostics: BLEProxyDiagnostics

    var body: some View {
        LabeledContent("信号", value: "\(diagnostics.rssi) dBm")
    }
}

private struct BLELogDisclosure: View {
    @ObservedObject var diagnostics: BLEProxyDiagnostics

    var body: some View {
        DisclosureGroup("中转日志（\(diagnostics.logs.count)）") {
            if diagnostics.logs.isEmpty {
                Text("暂无中转记录").foregroundStyle(.secondary)
            }
            ForEach(diagnostics.logs) { log in
                VStack(alignment: .leading, spacing: 4) {
                    Text("\(log.method)  \(log.path) · \(log.statusCode)").font(.caption.monospaced())
                    Text("\(log.timestamp, style: .time) · \(log.durationMs) ms · \(log.bytes) B · \(log.note)")
                        .font(.caption).foregroundStyle(.secondary)
                }
            }
            if !diagnostics.logs.isEmpty {
                Button("清空日志", role: .destructive) { diagnostics.logs.removeAll() }
            }
        }
    }
}
