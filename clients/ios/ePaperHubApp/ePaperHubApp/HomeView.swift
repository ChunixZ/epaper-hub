import SwiftUI
import UserNotifications

struct HomeView: View {
    @EnvironmentObject private var settings: AppSettingsStore
    @EnvironmentObject private var gateway: GatewayStore
    @EnvironmentObject private var navigation: CompanionNavigation

    var body: some View {
        NavigationStack {
            List {
                Section {
                    GatewayStatusRow()
                }
                if let snapshot = gateway.snapshot.value {
                    let alerts = snapshot.newAlertText(previous: []).text
                    let banner = alerts.isEmpty ? snapshot.legacyBanner : alerts
                    if let banner, !banner.isEmpty {
                        Section("需要关注") {
                            NavigationLink {
                                HostListView()
                            } label: {
                                Label((gateway.snapshot.failure == nil ? "" : "上次告警 · ") + banner,
                                      systemImage: "exclamationmark.triangle.fill")
                                    .foregroundStyle(.orange)
                            }
                        }
                    }
                }
                Section("今日环境") {
                    weather
                    indoor
                }
                Section("家庭主机") {
                    NavigationLink {
                        HostListView()
                    } label: {
                        VStack(alignment: .leading, spacing: 6) {
                            Label("主机概况", systemImage: "server.rack")
                            if let snapshot = gateway.snapshot.value {
                                let hosts = snapshot.displayHosts
                                Text("\(hosts.filter(\.online).count)/\(hosts.count) 台在线 · \(hosts.filter { !$0.alertKinds.isEmpty }.count) 台需关注")
                                    .font(.subheadline).foregroundStyle(.secondary)
                                if gateway.snapshot.failure != nil {
                                    Text("上次采样 · 更新失败").font(.caption).foregroundStyle(.orange)
                                }
                            } else {
                                Text(gateway.snapshot.loading ? "正在读取…" : "暂无采样")
                                    .font(.subheadline).foregroundStyle(.secondary)
                            }
                        }
                    }
                }
                DeviceListSection()
                Section("常用入口") {
                    NavigationLink { MijiaView().id([settings.normalizedBaseURL, settings.deviceToken]).navigationTitle("米家") } label: {
                        Label("米家控制", systemImage: "lightbulb")
                    }
                    NavigationLink { DictionaryView().id([settings.normalizedBaseURL, settings.deviceToken]).navigationTitle("牛津词典") } label: {
                        Label("查词与生词本", systemImage: "character.book.closed")
                    }
                    Button { navigation.open(.note) } label: { Label("写便签", systemImage: "note.text") }
                    Button { navigation.open(.photo) } label: { Label("发送照片", systemImage: "photo") }
                }
                if let usage = gateway.snapshot.value?.ai_usage {
                    Section("AI") {
                        Button { navigation.tab = .ai } label: {
                            AdaptiveRow {
                                Label("今日用量", systemImage: "sparkles")
                                Spacer()
                                Text((usage.today_calls.map { "\($0) 次" } ?? "—")
                                     + (usage.today_usd.map { String(format: " · $%.3f", $0) } ?? ""))
                                    .foregroundStyle(.secondary).monospacedDigit()
                            }
                        }
                        if gateway.snapshot.failure != nil {
                            Text("上次记录 · 更新失败").font(.caption).foregroundStyle(.orange)
                        }
                    }
                }
            }
            .navigationTitle("首页")
            .toolbar {
                ToolbarItem(placement: .navigationBarTrailing) {
                    NavigationLink { SettingsView() } label: { Image(systemName: "gearshape") }
                        .accessibilityLabel("设置")
                }
            }
            .refreshable { await gateway.refreshOverview() }
            .task { HostAlertNotifications.requestAuthorization() }
        }
    }

    private var weather: some View {
        let weather = gateway.snapshot.value?.weather
        let available = weather?.ok == true
        return VStack(alignment: .leading, spacing: 8) {
            Label(weather?.city ?? "室外天气", systemImage: "cloud.sun")
                .font(.subheadline).foregroundStyle(.secondary)
            AdaptiveRow {
                Text(available ? weather?.temp_c.map { String(format: "%.1f°C", $0) } ?? "—" : "—")
                    .font(.largeTitle.bold()).monospacedDigit()
                Spacer()
                Text(available ? weather?.weather_text ?? "—" : "天气暂不可用")
                    .foregroundStyle(.secondary)
            }
            SampleTime(timestamp: weather?.updated_ts, stale: gateway.snapshot.failure != nil || !available)
        }.padding(.vertical, 4)
    }

    private var indoor: some View {
        let telemetry = gateway.snapshot.value?.telemetry
        let fresh = telemetry?.isFresh(at: .now) == true
        return VStack(alignment: .leading, spacing: 8) {
            Label("室内环境 · 微雪上报", systemImage: "house")
                .font(.subheadline).foregroundStyle(.secondary)
            AdaptiveRow {
                HomeMetric("温度", value: telemetry?.temp_c.map { String(format: "%.1f°C", $0) })
                HomeMetric("相对湿度", value: telemetry?.hum_pct.map { String(format: "%.0f%%", $0) })
            }
            SampleTime(timestamp: telemetry?.ts, stale: !fresh || gateway.snapshot.failure != nil)
        }.padding(.vertical, 4)
    }
}

struct HomeMetric: View {
    let title: String
    let value: String?

    init(_ title: String, value: String?) { self.title = title; self.value = value }

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(title).font(.caption).foregroundStyle(.secondary)
            Text(value ?? "—").font(.title2.bold()).monospacedDigit()
        }.frame(maxWidth: .infinity, alignment: .leading)
            .accessibilityElement(children: .combine)
    }
}

struct SampleTime: View {
    let timestamp: TimeInterval?
    var stale = false

    var body: some View {
        Group {
            if let timestamp, timestamp > 0, timestamp <= Date().timeIntervalSince1970 {
                Text((stale ? "上次采样 · " : "采样于 ")
                     + Date(timeIntervalSince1970: timestamp).formatted(date: .abbreviated, time: .standard))
            } else {
                Text("采样时间未知")
            }
        }
        .font(.caption)
        .foregroundStyle(stale ? Color.orange : .secondary)
    }
}

enum HostAlertNotifications {
    static func requestAuthorization() {
        UNUserNotificationCenter.current().requestAuthorization(options: [.alert, .sound]) { _, _ in }
    }

    static func post(_ message: String) {
        let content = UNMutableNotificationContent()
        content.title = "ePaper Hub 主机异常告警"
        content.body = message
        content.sound = .default
        let request = UNNotificationRequest(
            identifier: "epaper.host.alert.\(UUID().uuidString)",
            content: content,
            trigger: nil
        )
        UNUserNotificationCenter.current().add(request, withCompletionHandler: nil)
    }
}
