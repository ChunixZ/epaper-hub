import SwiftUI

struct GatewayStatusRow: View {
    @EnvironmentObject private var gateway: GatewayStore
    @EnvironmentObject private var settings: AppSettingsStore

    var body: some View {
        AdaptiveRow {
            VStack(alignment: .leading, spacing: 5) {
                Label("当前网关", systemImage: "network").font(.headline)
                Text(settings.normalizedBaseURL).font(.caption).foregroundStyle(.secondary)
                    .textSelection(.enabled)
                if let failure = gateway.snapshot.failure {
                    Text(failure + (gateway.snapshot.value == nil ? "" : " · 显示上次数据"))
                        .font(.caption).foregroundStyle(.orange)
                } else if let latency = gateway.latencyMs {
                    Text("网关正常 · \(latency) ms").font(.caption).foregroundStyle(.green)
                } else {
                    Text(gateway.snapshot.loading ? "正在连接…" : "尚未获取数据")
                        .font(.caption).foregroundStyle(.secondary)
                }
            }
            Spacer(minLength: 0)
            Button(gateway.snapshot.loading ? "更新中" : "刷新") {
                Task { await gateway.refreshSnapshot() }
            }.buttonStyle(.bordered).disabled(gateway.snapshot.loading)
        }
    }
}

struct DeviceListSection: View {
    @EnvironmentObject private var bridge: BLEBridgeManager
    @EnvironmentObject private var gateway: GatewayStore
    @EnvironmentObject private var navigation: CompanionNavigation

    var body: some View {
        Section("我的设备") {
            Button { navigation.openDevice(.waveshare) } label: {
                VStack(alignment: .leading, spacing: 6) {
                    let telemetry = gateway.snapshot.value?.telemetry
                    let battery = bridge.deviceStatus?.bat_pct ?? telemetry?.bat_pct
                    Label("微雪 1.54", systemImage: "square")
                        .font(.headline).foregroundStyle(.primary)
                    Text(bridge.connectionTitle + " · " + (battery.map { "电量 \($0)%" } ?? "电量未上报"))
                        .font(.subheadline).foregroundStyle(.secondary)
                    if bridge.deviceStatus != nil {
                        Text("当前模式 · " + (bridge.deviceStatus?.modeName ?? "—"))
                            .font(.caption).foregroundStyle(.secondary)
                        SampleTime(timestamp: bridge.lastStatusReceivedAt?.timeIntervalSince1970,
                                   stale: !bridge.isConnected)
                    } else if let telemetry {
                        Text("电量来源 · 网关最近遥测").font(.caption).foregroundStyle(.secondary)
                        SampleTime(timestamp: telemetry.ts,
                                   stale: !telemetry.isFresh(at: .now) || gateway.snapshot.failure != nil)
                    }
                }.frame(maxWidth: .infinity, alignment: .leading).padding(.vertical, 4)
            }
            if let failure = gateway.readers.failure {
                Text(failure + (gateway.readers.value == nil ? "" : " · 显示上次 X4 记录"))
                    .font(.caption).foregroundStyle(.orange)
            }
            if let readers = gateway.readers.value?.devices, !readers.isEmpty {
                ForEach(readers) { reader in
                    Button { navigation.openDevice(.x4(reader.id)) } label: {
                        VStack(alignment: .leading, spacing: 6) {
                            Label(reader.name, systemImage: "book.closed")
                                .font(.headline).foregroundStyle(.primary)
                            Text("X4 · " + (reader.bat_pct.map { "电量 \($0)%" } ?? "电量未上报"))
                                .font(.subheadline).foregroundStyle(.secondary)
                            Text("最近请求 · " + reader.lastRequest)
                                .font(.caption).foregroundStyle(.secondary)
                        }.frame(maxWidth: .infinity, alignment: .leading).padding(.vertical, 4)
                    }
                }
            } else {
                Button { navigation.openDevice(.x4(nil)) } label: {
                    VStack(alignment: .leading, spacing: 6) {
                        Label("Xteink X4", systemImage: "book.closed").foregroundStyle(.primary)
                        Text(gateway.readers.loading ? "读取网关记录…" : "暂无阅读器记录 · 查看版本")
                            .font(.caption).foregroundStyle(.secondary)
                    }
                }
            }
        }
    }
}

/// The current app has one compatible BLE target. It is independent of the device being inspected.
struct WaveshareTargetSection: View {
    @EnvironmentObject private var bridge: BLEBridgeManager

    var body: some View {
        Section("发送目标") {
            AdaptiveRow {
                VStack(alignment: .leading, spacing: 4) {
                    Label("微雪 1.54", systemImage: "square").font(.headline)
                    Text(bridge.connectionTitle).font(.caption).foregroundStyle(.secondary)
                }
                Spacer()
                ConnectionButton()
            }
        }
    }
}

struct HostListView: View {
    @EnvironmentObject private var gateway: GatewayStore

    var body: some View {
        List {
            HostListSection()
        }
        .navigationTitle("家庭主机")
        .refreshable { await gateway.refreshSnapshot() }
    }
}

struct HostListSection: View {
    @EnvironmentObject private var gateway: GatewayStore

    var body: some View {
        Section("主机采样") {
            if let warning = gateway.snapshot.value?.sourceWarning {
                Label(warning, systemImage: "info.circle").font(.footnote).foregroundStyle(.secondary)
            }
            if let banner = gateway.snapshot.value?.legacyBanner {
                Label((gateway.snapshot.failure == nil ? "" : "上次告警 · ") + banner,
                      systemImage: "exclamationmark.triangle.fill")
                    .font(.subheadline.bold()).foregroundStyle(.orange)
            }
            if let failure = gateway.snapshot.failure {
                Text("更新失败 · " + failure + (gateway.snapshot.value == nil ? "" : "，显示上次采样"))
                    .font(.caption).foregroundStyle(.orange)
            }
            if let hosts = gateway.snapshot.value?.displayHosts {
                if hosts.isEmpty { Text("网关暂无主机采样").foregroundStyle(.secondary) }
                ForEach(hosts, id: \.identity) { host in
                    DisclosureGroup {
                        ForEach(host.readings, id: \.self) { Text($0).font(.subheadline) }
                        if !host.online { Text("主机离线，暂无实时读数").font(.subheadline) }
                    } label: {
                        VStack(alignment: .leading, spacing: 4) {
                            AdaptiveRow {
                                Text(host.displayName)
                                Spacer()
                                Text(host.statusText).font(.caption)
                                    .foregroundStyle(host.online ? Color.secondary : .red)
                            }
                            if host.online && !host.alertText.isEmpty {
                                Label((gateway.snapshot.failure == nil ? "" : "上次告警 · ") + host.alertText,
                                      systemImage: "exclamationmark.triangle.fill")
                                    .font(.footnote.bold()).foregroundStyle(.orange)
                            }
                            Text(host.sampleText).font(.caption).foregroundStyle(.secondary)
                        }
                    }
                }
            } else if gateway.snapshot.loading {
                ProgressView("正在读取主机状态…")
            }
        }
    }
}
