import SwiftUI

struct StatusReportingSection: View {
    @EnvironmentObject private var settings: AppSettingsStore
    @EnvironmentObject private var gateway: GatewayStore
    @EnvironmentObject private var bridge: BLEBridgeManager
    @State private var selected = StatusReportInterval.hour
    @State private var quietEnabled = false
    @State private var quietStartHour = 0
    @State private var quietEndHour = 7
    @State private var lowBatBackoff = true
    @State private var value: StatusReportingSettings?
    @State private var failure: String?
    @State private var loading = false
    @State private var saved = false
    @State private var requestedSync = false
    @State private var loadedContext: [String] = []
    @State private var dirty = false

    var body: some View {
        Section {
            Picker("上报周期", selection: $selected) {
                ForEach(StatusReportInterval.allCases, id: \.self) { Text($0.title).tag($0) }
            }
            .disabled(loading)
            .onChange(of: selected) { newVal in
                if let value {
                    dirty = hasUnsavedChanges(against: value, interval: newVal)
                }
            }
            Toggle("夜间静默（暂停定时 Wi-Fi 上报）", isOn: $quietEnabled)
                .disabled(loading)
                .onChange(of: quietEnabled) { _ in
                    if let value { dirty = hasUnsavedChanges(against: value) }
                }
            if quietEnabled {
                Stepper("静默开始：\(quietStartHour):00", value: $quietStartHour, in: 0...23)
                    .disabled(loading)
                    .onChange(of: quietStartHour) { _ in
                        if let value { dirty = hasUnsavedChanges(against: value) }
                    }
                Stepper("静默结束：\(quietEndHour):00", value: $quietEndHour, in: 0...23)
                    .disabled(loading)
                    .onChange(of: quietEndHour) { _ in
                        if let value { dirty = hasUnsavedChanges(against: value) }
                    }
            }
            Toggle("低电量 (≤25%) 自动倍增周期", isOn: $lowBatBackoff)
                .disabled(loading)
                .onChange(of: lowBatBackoff) { _ in
                    if let value { dirty = hasUnsavedChanges(against: value) }
                }
            if let value {
                if hasUnsavedChanges(against: value) {
                    Label("有未保存的修改", systemImage: "pencil").font(.footnote).foregroundStyle(.orange)
                } else {
                    Label(value.applied ? "设备已应用" : "网关已保存，等待设备同步",
                          systemImage: value.applied ? "checkmark.circle" : "clock")
                        .font(.footnote).foregroundStyle(value.applied ? Color.green : .secondary)
                }
                if !value.supported {
                    Text("设备尚未确认支持。请使用配套固件，唤醒微雪并联网同步一次。")
                        .font(.caption).foregroundStyle(.secondary)
                }
                if let applied = value.applied_interval_minutes,
                   let interval = StatusReportInterval(rawValue: applied) {
                    LabeledContent("设备当前周期", value: interval.title).font(.caption)
                }
                if let last = value.last_report, last > 0 {
                    Text("最近状态上报 · " + Date(timeIntervalSince1970: last).formatted(date: .abbreviated, time: .standard))
                        .font(.caption).foregroundStyle(.secondary)
                } else {
                    Text("尚无状态上报记录").font(.caption).foregroundStyle(.secondary)
                }
            }
            if let failure { Text(failure).font(.footnote).foregroundStyle(.orange) }
            Button(loading ? "处理中…" : "保存到网关") { Task { await update(save: true) } }
                .disabled(loading || value == nil)
            Button("检查设备同步") { Task { await update(save: false) } }
                .disabled(loading)
            Button("立即同步设置与状态") {
                requestedSync = true
                _ = bridge.sendStatusSync()
            }.disabled(loading || !bridge.isConnected || bridge.deviceStatus?.report_interval_minutes == nil)
            if requestedSync, !bridge.remoteStatus.isEmpty {
                Text(bridge.remoteStatus).font(.caption).foregroundStyle(.secondary)
            }
            if bridge.isConnected && bridge.deviceStatus?.nmod == 2 {
                Text("当前仅蓝牙联网。独立定时上报需要在网络设置中启用 Wi-Fi。")
                    .font(.caption).foregroundStyle(.orange)
            }
            if saved && value?.interval_minutes == selected.rawValue {
                Text("已保存至网关。休眠中的微雪会在下次联网时领取设置。")
                    .font(.caption).foregroundStyle(.secondary)
            }
        } header: {
            Text("状态上报")
        } footer: {
            Text("由微雪定时醒来，通过 Wi-Fi 上报电量、温湿度和状态后继续休眠，手机无需常驻。关闭后重新开启，需手动唤醒并联网同步。")
        }
        .task(id: [settings.normalizedBaseURL, settings.deviceToken]) {
            let key = [settings.normalizedBaseURL, settings.deviceToken]
            guard loadedContext != key else { return }
            value = nil
            dirty = false
            saved = false
            await update(save: false)
        }
    }

    private func update(save: Bool) async {
        guard !loading else { return }
        loading = true
        failure = nil
        let address = settings.normalizedBaseURL, token = settings.deviceToken
        defer { loading = false }
        do {
            let result = try await gateway.api.statusReporting(
                baseURL: address,
                token: token,
                interval: save ? selected : nil,
                quietEnabled: save ? quietEnabled : nil,
                quietStartHour: save ? quietStartHour : nil,
                quietEndHour: save ? quietEndHour : nil,
                lowBatBackoff: save ? lowBatBackoff : nil
            )
            guard !Task.isCancelled, address == settings.normalizedBaseURL, token == settings.deviceToken else { return }
            loadedContext = [address, token]
            value = result
            if save || !dirty {
                selected = StatusReportInterval(rawValue: result.interval_minutes) ?? .hour
                quietEnabled = result.quiet_enabled ?? false
                quietStartHour = result.quiet_start_hour ?? 0
                quietEndHour = result.quiet_end_hour ?? 7
                lowBatBackoff = result.low_bat_backoff ?? true
                dirty = false
            }
            saved = save
        } catch {
            guard !Task.isCancelled, address == settings.normalizedBaseURL, token == settings.deviceToken else { return }
            failure = GatewayError.describe(error)
            saved = false
        }
    }

    private func hasUnsavedChanges(against current: StatusReportingSettings, interval: StatusReportInterval? = nil) -> Bool {
        (interval ?? selected).rawValue != current.interval_minutes
            || quietEnabled != (current.quiet_enabled ?? false)
            || quietStartHour != (current.quiet_start_hour ?? 0)
            || quietEndHour != (current.quiet_end_hour ?? 7)
            || lowBatBackoff != (current.low_bat_backoff ?? true)
    }
}
