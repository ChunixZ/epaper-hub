import AppIntents
import SwiftUI
import WidgetKit

private let widgetGatewayURL = Bundle.main.object(forInfoDictionaryKey: "EPaperGatewayURL") as? String
    ?? "http://epaper-hub.local:8080"

@available(iOS 17.0, *)
struct WidgetToggleLampIntent: AppIntent {
    static var title: LocalizedStringResource = "快捷开关台灯"
    static var openAppWhenRun: Bool = false

    func perform() async throws -> some IntentResult {
        let base = widgetGatewayURL
        if let listURL = URL(string: base + "/api/admin/mijia"),
           let (data, _) = try? await URLSession.shared.data(from: listURL),
           let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
           let devs = obj["devices"] as? [[String: Any]],
           let target = devs.first(where: { ($0["online"] as? Bool) == true && ($0["controllable"] as? Bool ?? true) }) ?? devs.first,
           let did = target["did"] as? String {
            let curOn = (target["on"] as? Bool) ?? false
            if let ctlURL = URL(string: base + "/api/admin/mijia/control") {
                var req = URLRequest(url: ctlURL)
                req.httpMethod = "POST"
                req.setValue("application/json", forHTTPHeaderField: "Content-Type")
                req.httpBody = try? JSONSerialization.data(withJSONObject: ["did": did, "power": !curOn])
                _ = try? await URLSession.shared.data(for: req)
            }
        }
        WidgetCenter.shared.reloadAllTimelines()
        return .result()
    }
}

@available(iOS 17.0, *)
struct WidgetRefreshIntent: AppIntent {
    static var title: LocalizedStringResource = "刷新桌面小组件"
    static var openAppWhenRun: Bool = false

    func perform() async throws -> some IntentResult {
        WidgetCenter.shared.reloadAllTimelines()
        return .result()
    }
}

struct EPaperWidgetEntry: TimelineEntry {
    let date: Date
    let indoorTemp: Double
    let indoorHum: Double
    let batteryPct: Int
    let weatherText: String
    let outdoorTemp: Double
    let hostSummary: String
    let alertBanner: String
    let isLive: Bool
}

struct EPaperTimelineProvider: TimelineProvider {
    private let defaultGateway = widgetGatewayURL

    func placeholder(in context: Context) -> EPaperWidgetEntry {
        EPaperWidgetEntry(
            date: Date(),
            indoorTemp: 24.3,
            indoorHum: 48,
            batteryPct: 88,
            weatherText: "晴",
            outdoorTemp: 19,
            hostSummary: "树莓派 12% · 46°C",
            alertBanner: "",
            isLive: true
        )
    }

    func getSnapshot(in context: Context, completion: @escaping (EPaperWidgetEntry) -> Void) {
        if context.isPreview {
            completion(placeholder(in: context))
            return
        }
        Task {
            let entry = await fetchEntry()
            completion(entry)
        }
    }

    func getTimeline(in context: Context, completion: @escaping (Timeline<EPaperWidgetEntry>) -> Void) {
        Task {
            let entry = await fetchEntry()
            let next = Calendar.current.date(byAdding: .minute, value: 15, to: Date()) ?? Date().addingTimeInterval(900)
            completion(Timeline(entries: [entry], policy: .after(next)))
        }
    }

    private func fetchEntry() async -> EPaperWidgetEntry {
        guard let url = URL(string: defaultGateway + "/api/v1/kiosk/snapshot") else {
            return offlineEntry()
        }
        var req = URLRequest(url: url)
        req.timeoutInterval = 8
        do {
            let (data, resp) = try await URLSession.shared.data(for: req)
            guard (resp as? HTTPURLResponse)?.statusCode == 200,
                  let obj = try JSONSerialization.jsonObject(with: data) as? [String: Any] else {
                return offlineEntry()
            }
            let tel = obj["telemetry"] as? [String: Any]
            let w = obj["weather"] as? [String: Any]
            let hosts = obj["hosts"] as? [[String: Any]] ?? []
            var hostLine = "局域网正常"
            if let first = hosts.first {
                let nm = (first["name"] as? String) ?? "Pi"
                let cpu = (first["cpu_pct"] as? Double).map { "\(Int($0))%" } ?? "--"
                let tmp = (first["temp_c"] as? Double).map { "\(Int($0))°C" } ?? ""
                hostLine = "\(nm) \(cpu) \(tmp)".trimmingCharacters(in: .whitespaces)
            }
            return EPaperWidgetEntry(
                date: Date(),
                indoorTemp: (tel?["temp_c"] as? Double) ?? 22.0,
                indoorHum: (tel?["hum_pct"] as? Double) ?? 45.0,
                batteryPct: (tel?["bat_pct"] as? Int) ?? 0,
                weatherText: (w?["weather_text"] as? String) ?? "晴",
                outdoorTemp: (w?["temp_c"] as? Double) ?? 18.0,
                hostSummary: hostLine,
                alertBanner: (obj["alert_banner"] as? String) ?? "",
                isLive: true
            )
        } catch {
            return offlineEntry()
        }
    }

    private func offlineEntry() -> EPaperWidgetEntry {
        EPaperWidgetEntry(
            date: Date(),
            indoorTemp: 22.0,
            indoorHum: 45,
            batteryPct: 0,
            weatherText: "离线",
            outdoorTemp: 0,
            hostSummary: "等待 ZeroTier / Wi-Fi",
            alertBanner: "",
            isLive: false
        )
    }
}

struct EPaperWidgetView: View {
    @Environment(\.widgetFamily) private var family
    let entry: EPaperWidgetEntry

    var body: some View {
        switch family {
        case .accessoryRectangular:
            VStack(alignment: .leading, spacing: 2) {
                HStack(spacing: 4) {
                    Image(systemName: "thermometer.medium")
                    Text(String(format: "室内 %.1f° · %d%%", entry.indoorTemp, Int(entry.indoorHum)))
                        .font(.headline.monospacedDigit())
                }
                Text(entry.isLive
                     ? String(format: "墨水屏 %d%% · %@ %.0f°", entry.batteryPct, entry.weatherText, entry.outdoorTemp)
                     : "ePaper Hub 等待联网")
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }

        case .systemMedium:
            HStack(spacing: 14) {
                VStack(alignment: .leading, spacing: 6) {
                    HStack {
                        Text("ePaper Hub")
                            .font(.caption.bold())
                            .padding(.horizontal, 6)
                            .padding(.vertical, 2)
                            .background(Color.primary)
                            .foregroundStyle(Color(UIColor.systemBackground))
                            .clipShape(RoundedRectangle(cornerRadius: 4))
                        Spacer()
                        Label("\(entry.batteryPct)%", systemImage: "battery.75")
                            .font(.caption2.monospacedDigit())
                            .foregroundStyle(.secondary)
                    }
                    Text(String(format: "%.1f°", entry.indoorTemp))
                        .font(.system(size: 38, weight: .heavy, design: .rounded))
                        .monospacedDigit()
                    Text("室内湿度 \(Int(entry.indoorHum))%")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
                .frame(maxWidth: .infinity, alignment: .leading)

                Divider()

                VStack(alignment: .leading, spacing: 8) {
                    VStack(alignment: .leading, spacing: 2) {
                        Text("室外天气").font(.caption2).foregroundStyle(.secondary)
                        Text(String(format: "%@ %.0f°C", entry.weatherText, entry.outdoorTemp))
                            .font(.headline)
                    }
                    VStack(alignment: .leading, spacing: 2) {
                        Text("家庭主机").font(.caption2).foregroundStyle(.secondary)
                        Text(entry.alertBanner.isEmpty ? entry.hostSummary : "⚠ \(entry.alertBanner)")
                            .font(.caption.bold())
                            .foregroundStyle(entry.alertBanner.isEmpty ? Color.primary : Color.red)
                            .lineLimit(2)
                    }
                    if #available(iOS 17.0, *) {
                        HStack(spacing: 6) {
                            Button(intent: WidgetToggleLampIntent()) {
                                Label("台灯", systemImage: "lightbulb.fill")
                                    .font(.caption2.bold())
                            }
                            .buttonStyle(.bordered)
                            .controlSize(.mini)

                            Button(intent: WidgetRefreshIntent()) {
                                Image(systemName: "arrow.clockwise")
                                    .font(.caption2.bold())
                            }
                            .buttonStyle(.bordered)
                            .controlSize(.mini)
                        }
                    }
                }
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            .padding(14)

        default: // .systemSmall
            VStack(alignment: .leading, spacing: 6) {
                HStack {
                    Text("室内")
                        .font(.caption2.bold())
                        .padding(.horizontal, 6)
                        .padding(.vertical, 2)
                        .background(Color.primary)
                        .foregroundStyle(Color(UIColor.systemBackground))
                        .clipShape(RoundedRectangle(cornerRadius: 4))
                    Spacer()
                    Text("\(entry.batteryPct)%")
                        .font(.caption2.bold().monospacedDigit())
                        .foregroundStyle(.secondary)
                }
                Spacer(minLength: 0)
                Text(String(format: "%.1f°", entry.indoorTemp))
                    .font(.system(size: 38, weight: .heavy, design: .rounded))
                    .monospacedDigit()
                HStack {
                    Text("湿 \(Int(entry.indoorHum))%")
                    Spacer()
                    Text(String(format: "%@ %.0f°", entry.weatherText, entry.outdoorTemp))
                }
                .font(.caption)
                .foregroundStyle(.secondary)
            }
            .padding(14)
        }
    }
}

@main
struct EPaperHubWidgetBundle: WidgetBundle {
    var body: some Widget {
        EPaperHubWidget()
    }
}

struct EPaperHubWidget: Widget {
    let kind: String = "EPaperHubWidget"

    var body: some WidgetConfiguration {
        StaticConfiguration(kind: kind, provider: EPaperTimelineProvider()) { entry in
            if #available(iOS 17.0, *) {
                EPaperWidgetView(entry: entry)
                    .containerBackground(.fill.tertiary, for: .widget)
            } else {
                EPaperWidgetView(entry: entry)
                    .background(Color(UIColor.systemBackground))
            }
        }
        .configurationDisplayName("ePaper Hub 温湿度与电量")
        .description("实时显示 SHTC3 室内温湿度、墨水屏电量、室外天气与树莓派状态。")
        .supportedFamilies([.systemSmall, .systemMedium, .accessoryRectangular])
    }
}
