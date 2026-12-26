import AppIntents
import Foundation
import Security
import SwiftUI
import WidgetKit

private let widgetGatewayURL = Bundle.main.object(forInfoDictionaryKey: "EPaperGatewayURL") as? String
    ?? "http://epaper-hub.local:8080"

private enum WidgetCredentials {
    private static let service = "com.epaperhub.companion"

    static func load(_ key: String) -> String {
        let query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: key,
            kSecReturnData as String: true,
            kSecMatchLimit as String: kSecMatchLimitOne,
        ]
        var result: AnyObject?
        if SecItemCopyMatching(query as CFDictionary, &result) == errSecSuccess,
           let data = result as? Data,
           let str = String(data: data, encoding: .utf8) {
            return str
        }
        return ""
    }
}

private extension WidgetGateway {
    init?(_ override: String?) { self.init(override, fallback: widgetGatewayURL) }

    func data(_ path: String, body: Data? = nil) async throws -> Data {
        guard let url = URL(string: address + path) else { throw URLError(.badURL) }
        var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 8)
        let deviceToken = WidgetCredentials.load("deviceToken")
        if !deviceToken.isEmpty { request.setValue(deviceToken, forHTTPHeaderField: "X-Device-Token") }
        if path.hasPrefix("/api/admin/") {
            let adminPassword = WidgetCredentials.load("adminPassword")
            if !adminPassword.isEmpty { request.setValue(adminPassword, forHTTPHeaderField: "X-Admin-Password") }
        }
        if let body {
            request.httpMethod = "POST"
            request.setValue("application/json", forHTTPHeaderField: "Content-Type")
            request.httpBody = body
        }
        let (data, response) = try await URLSession.shared.data(for: request)
        let code = (response as? HTTPURLResponse)?.statusCode
        if code == 401 || code == 403 { throw URLError(.userAuthenticationRequired) }
        guard code == 200 else { throw URLError(.badServerResponse) }
        return data
    }

    func lamps() async throws -> LampList {
        try await JSONDecoder().decode(LampList.self, from: data("/api/admin/mijia"))
    }

    func snapshot() async throws -> WidgetSnapshot {
        try await JSONDecoder().decode(WidgetSnapshot.self, from: data("/api/v1/kiosk/snapshot"))
    }

    func readers() async throws -> WidgetReaders {
        try await JSONDecoder().decode(WidgetReaders.self, from: data("/api/v1/devices/xteink-x4"))
    }
}

@available(iOS 17.0, *)
struct LampEntity: AppEntity {
    static let typeDisplayRepresentation: TypeDisplayRepresentation = "米家设备"
    static let defaultQuery = LampQuery()
    let id: String
    let name: String
    var displayRepresentation: DisplayRepresentation {
        DisplayRepresentation(title: "\(name)", subtitle: "\(id)")
    }
}

@available(iOS 17.0, *)
struct LampQuery: EntityQuery {
    @IntentParameterDependency<WidgetSettings>(\.$gateway) var settings

    func entities(for identifiers: [String]) async throws -> [LampEntity] {
        // Pre-upgrade lamp IDs belonged only to the build-time gateway.
        let names = UserDefaults.standard.dictionary(forKey: "lampNames." + widgetGatewayURL) as? [String: String]
        return identifiers.map { id in
            LampEntity(id: id, name: UserDefaults.standard.string(forKey: "lamp." + id) ?? names?[id] ?? "台灯")
        }
    }

    func suggestedEntities() async throws -> [LampEntity] {
        guard let gateway = WidgetGateway(settings?.gateway) else { return [] }
        let list = try await gateway.lamps()
        guard list.logged_in else { return [] }
        return list.devices.compactMap { lamp in
            guard lamp.controllable == true, lamp.on != nil, !lamp.did.isEmpty else { return nil }
            let id = gateway.bind(lamp.did)
            UserDefaults.standard.set(lamp.name, forKey: "lamp." + id)
            return LampEntity(id: id, name: lamp.name)
        }
    }
}

@available(iOS 17.0, *)
struct HostEntity: AppEntity {
    static let typeDisplayRepresentation: TypeDisplayRepresentation = "局域网主机"
    static let defaultQuery = HostQuery()
    let id: String
    let name: String
    var displayRepresentation: DisplayRepresentation { DisplayRepresentation(title: "\(name)") }
}

@available(iOS 17.0, *)
struct HostQuery: EntityQuery {
    @IntentParameterDependency<WidgetSettings>(\.$gateway) var settings

    func entities(for identifiers: [String]) async throws -> [HostEntity] {
        identifiers.map { HostEntity(id: $0, name: UserDefaults.standard.string(forKey: "host." + $0) ?? "主机") }
    }

    func suggestedEntities() async throws -> [HostEntity] {
        guard let gateway = WidgetGateway(settings?.gateway) else { return [] }
        let hosts = try await gateway.snapshot().hosts ?? []
        return hosts.compactMap { host in
            guard let number = host.id else { return nil }
            let id = gateway.bind(String(number))
            UserDefaults.standard.set(host.name, forKey: "host." + id)
            return HostEntity(id: id, name: host.name)
        }
    }
}

@available(iOS 17.0, *)
struct ReaderEntity: AppEntity {
    static let typeDisplayRepresentation: TypeDisplayRepresentation = "X4 阅读器"
    static let defaultQuery = ReaderQuery()
    let id: String
    let name: String
    var displayRepresentation: DisplayRepresentation { DisplayRepresentation(title: "\(name)") }
}

@available(iOS 17.0, *)
struct ReaderQuery: EntityQuery {
    @IntentParameterDependency<WidgetSettings>(\.$gateway) var settings

    func entities(for identifiers: [String]) async throws -> [ReaderEntity] {
        identifiers.map { ReaderEntity(id: $0, name: UserDefaults.standard.string(forKey: "reader." + $0) ?? "X4") }
    }

    func suggestedEntities() async throws -> [ReaderEntity] {
        guard let gateway = WidgetGateway(settings?.gateway) else { return [] }
        let readers = try await gateway.readers()
        return readers.devices.map { reader in
            let id = gateway.bind(reader.id)
            UserDefaults.standard.set(reader.name, forKey: "reader." + id)
            return ReaderEntity(id: id, name: reader.name)
        }
    }
}

@available(iOS 17.0, *)
struct WidgetSettings: WidgetConfigurationIntent {
    static var title: LocalizedStringResource = "ePaper Hub"
    @Parameter(title: "网关地址（可留空）") var gateway: String?
    @Parameter(title: "X4 阅读器（留空显示微雪）") var reader: ReaderEntity?
    @Parameter(title: "局域网主机") var host: HostEntity?
    @Parameter(title: "台灯设备") var lamp: LampEntity?

    fileprivate var source: WidgetSource {
        WidgetSource(address: gateway, reader: reader?.id, host: host?.id, lamp: lamp?.id, lampName: lamp?.name)
    }
}

private struct WidgetSource {
    var address: String?
    var reader: String?
    var host: String?
    var lamp: String?
    var lampName: String?
}

@available(iOS 17.0, *)
struct WidgetToggleLampIntent: AppIntent {
    static var title: LocalizedStringResource = "快捷开关台灯"
    static var openAppWhenRun = false
    static var isDiscoverable = false
    @Parameter(title: "台灯设备 ID") var deviceID: String

    @Parameter(title: "网关地址") var address: String?

    init() {}
    init(id: String, gateway: String) {
        deviceID = id
        address = gateway
    }

    func perform() async throws -> some IntentResult {
        defer { WidgetCenter.shared.reloadAllTimelines() }
        guard let gateway = WidgetGateway(address), !deviceID.isEmpty else { return .result() }
        let list = try await gateway.lamps()
        guard let command = list.toggleCommand(for: deviceID) else { return .result() }
        // This endpoint only accepts exact IDs. Older gateways safely return 404.
        _ = try await gateway.data("/api/admin/mijia/power", body: JSONEncoder().encode(command))
        return .result()
    }
}

@available(iOS 17.0, *)
struct WidgetRefreshIntent: AppIntent {
    static var title: LocalizedStringResource = "刷新桌面小组件"
    static var openAppWhenRun = false

    func perform() async throws -> some IntentResult {
        WidgetCenter.shared.reloadAllTimelines()
        return .result()
    }
}

struct EPaperWidgetEntry: TimelineEntry {
    let date: Date
    let readings: WidgetReadings
    let isLive: Bool
    var gateway = widgetGatewayURL
    var lampID: String?
    var lampName = "台灯"
    var failure: String?
}

struct EPaperTimelineProvider: TimelineProvider {
    func placeholder(in context: TimelineProviderContext) -> EPaperWidgetEntry {
        EPaperWidgetEntry(date: Date(), readings: WidgetReadings(), isLive: true)
    }

    func getSnapshot(in context: TimelineProviderContext, completion: @escaping (EPaperWidgetEntry) -> Void) {
        if context.isPreview {
            completion(placeholder(in: context))
            return
        }
        Task { completion(await entry(WidgetSource())) }
    }

    func getTimeline(in context: TimelineProviderContext, completion: @escaping (Timeline<EPaperWidgetEntry>) -> Void) {
        Task { completion(await timeline(WidgetSource())) }
    }

    private func timeline(_ source: WidgetSource) async -> Timeline<EPaperWidgetEntry> {
        let value = await entry(source)
        return Timeline(entries: [value], policy: .after(Date().addingTimeInterval(900)))
    }

    private func entry(_ source: WidgetSource) async -> EPaperWidgetEntry {
        func unavailable(_ reason: String) -> EPaperWidgetEntry {
            EPaperWidgetEntry(date: Date(), readings: WidgetReadings(), isLive: false, failure: reason)
        }
        guard let gateway = WidgetGateway(source.address) else { return unavailable("网关地址无效") }
        let reader = source.reader.flatMap(gateway.resolve)
        let host = source.host.flatMap(gateway.resolve)
        let lamp = source.lamp.flatMap { gateway.resolveLamp($0, fallback: widgetGatewayURL) }
        if source.reader != nil && reader == nil { return unavailable("请重新选择阅读器") }
        if source.host != nil && host == nil { return unavailable("请重新选择主机") }
        if source.lamp != nil && lamp == nil { return unavailable("请重新选择台灯") }

        let key = gateway.cacheKey(reader: reader, host: host)
        let defaults = UserDefaults.standard
        var readings = defaults.data(forKey: key).flatMap {
            try? JSONDecoder().decode(WidgetReadings.self, from: $0)
        } ?? WidgetReadings()
        do {
            async let snapshotTask = gateway.snapshot()
            async let devicesTask: WidgetReaders? = reader == nil ? nil : try await gateway.readers()
            let (snapshot, devices) = try await (snapshotTask, devicesTask)
            readings.update(snapshot, hostID: host)
            if let reader, let devices { readings.updateReader(devices, id: reader) }
            defaults.set(try JSONEncoder().encode(readings), forKey: key)
            return EPaperWidgetEntry(date: Date(), readings: readings, isLive: true,
                                     gateway: gateway.address, lampID: lamp, lampName: source.lampName ?? "台灯")
        } catch URLError.userAuthenticationRequired {
            return unavailable("网关需要鉴权")
        } catch {
            if reader != nil && readings.readerName == nil { readings.readerName = "X4" }
            return EPaperWidgetEntry(date: Date(), readings: readings, isLive: false,
                                     gateway: gateway.address, lampID: lamp, lampName: source.lampName ?? "台灯")
        }
    }
}

@available(iOS 17.0, *)
extension EPaperTimelineProvider: AppIntentTimelineProvider {
    func snapshot(for configuration: WidgetSettings, in context: TimelineProviderContext) async -> EPaperWidgetEntry {
        if context.isPreview { return placeholder(in: context) }
        return await entry(configuration.source)
    }

    func timeline(for configuration: WidgetSettings, in context: TimelineProviderContext) async -> Timeline<EPaperWidgetEntry> {
        await timeline(configuration.source)
    }
}

struct EPaperWidgetView: View {
    @Environment(\.widgetFamily) private var family
    let entry: EPaperWidgetEntry
    private var data: WidgetReadings { entry.readings }
    private var cachedWeather: Bool { !entry.isLive || data.hasCachedWeather }

    private var sampleLabel: some View {
        let fresh = entry.isLive && !data.hasCachedTelemetry && !data.hasStaleTelemetry(now: entry.date.timeIntervalSince1970)
        return Text(data.sampleLabel(live: entry.isLive, now: entry.date.timeIntervalSince1970))
            .font(.caption2.monospacedDigit())
            .foregroundStyle(fresh ? Color.secondary : .orange)
            .lineLimit(1).minimumScaleFactor(0.7)
    }

    var body: some View {
        if let failure = entry.failure {
            Label(failure, systemImage: "exclamationmark.triangle").font(.caption)
        } else if let reader = data.readerName {
            HStack {
                VStack(alignment: .leading, spacing: 4) {
                    Text(reader).font(.headline)
                    Text("电量 \(data.batteryText)").bold()
                    if family != .accessoryRectangular, let version = data.readerVersion {
                        Text(version).font(.caption)
                    }
                    sampleLabel
                }.frame(maxWidth: .infinity, alignment: .leading)
                if family == .systemMedium {
                    Divider()
                    details.frame(maxWidth: .infinity, alignment: .leading)
                }
            }.lineLimit(1).minimumScaleFactor(0.7)
        } else {
            environmentView
        }
    }

    @ViewBuilder
    private var environmentView: some View {
        switch family {
        case .accessoryRectangular:
            VStack(alignment: .leading, spacing: 1) {
                Text("室内 \(data.temperatureText) · \(data.humidityText)")
                    .font(.headline.monospacedDigit())
                Text("电量 \(data.batteryText)").font(.caption2)
                sampleLabel
            }
        default:
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 5) {
                    HStack {
                        Text("室内").bold()
                        Spacer()
                        Text("电量 \(data.batteryText)")
                    }.font(.caption)
                    Text(data.temperatureText)
                        .font(.system(size: 36, weight: .heavy, design: .rounded))
                        .monospacedDigit()
                    HStack {
                        Text("湿度 \(data.humidityText)")
                        if family == .systemSmall {
                            Spacer()
                            Text(data.weather ?? "—")
                                .foregroundStyle(cachedWeather ? Color.orange : .secondary)
                        }
                    }.font(.caption).foregroundStyle(.secondary)
                    sampleLabel
                }
                .frame(maxWidth: .infinity, alignment: .leading)
                if family == .systemMedium {
                    Divider()
                    details.frame(maxWidth: .infinity, alignment: .leading)
                }
            }
            .lineLimit(1)
            .minimumScaleFactor(0.75)
            .padding(4)
        }
    }

    private var details: some View {
        VStack(alignment: .leading, spacing: 4) {
            Text("\(cachedWeather ? "上次天气" : "室外") · \(WidgetReadings.time(data.weatherTime))")
                .font(.caption2).foregroundStyle(.secondary)
            Text(data.weather ?? "—").font(.subheadline.bold())
            if let banner = data.banner, !banner.isEmpty {
                Text(entry.isLive ? "⚠ \(banner)" : "上次告警 · \(banner)")
                    .foregroundStyle(entry.isLive ? Color.red : .secondary)
                    .font(.caption.bold()).lineLimit(2)
            } else {
                Text("\(entry.isLive ? "主机" : "上次主机") · \(WidgetReadings.time(data.hostTime))")
                    .font(.caption2).foregroundStyle(.secondary)
                Text(data.host ?? "—").font(.caption.bold())
            }
            if #available(iOS 17.0, *) {
                HStack(spacing: 6) {
                    if let id = entry.lampID, !id.isEmpty {
                        Button(intent: WidgetToggleLampIntent(id: id, gateway: entry.gateway)) {
                            Label(entry.lampName, systemImage: "lightbulb.fill")
                        }
                    } else {
                        Text("编辑组件选台灯").foregroundStyle(.secondary)
                    }
                    Button(intent: WidgetRefreshIntent()) {
                        Image(systemName: "arrow.clockwise")
                    }
                }.font(.caption2.bold()).buttonStyle(.bordered).controlSize(.mini)
            }
        }
    }
}

@main
struct EPaperHubWidgetBundle: WidgetBundle {
    var body: some Widget { EPaperHubWidget() }
}

struct EPaperHubWidget: Widget {
    let kind = "EPaperHubWidget"

    var body: some WidgetConfiguration {
        if #available(iOS 17.0, *) {
            return AppIntentConfiguration(kind: kind, intent: WidgetSettings.self, provider: EPaperTimelineProvider()) { entry in
                EPaperWidgetView(entry: entry).containerBackground(.fill.tertiary, for: .widget)
            }
            .configurationDisplayName("ePaper Hub 温湿度与电量")
            .description("选择网关与阅读器，中号组件可指定主机与台灯。")
            .supportedFamilies([.systemSmall, .systemMedium, .accessoryRectangular])
        } else {
            return StaticConfiguration(kind: kind, provider: EPaperTimelineProvider()) { entry in
                LegacyWidgetSurface(entry: entry)
            }
            .configurationDisplayName("ePaper Hub 温湿度与电量")
            .supportedFamilies([.systemSmall, .systemMedium, .accessoryRectangular])
        }
    }
}

private struct LegacyWidgetSurface: View {
    @Environment(\.widgetFamily) private var family
    let entry: EPaperWidgetEntry

    var body: some View {
        if family == .accessoryRectangular {
            EPaperWidgetView(entry: entry)
        } else {
            EPaperWidgetView(entry: entry).padding(10).background(Color(UIColor.systemBackground))
        }
    }
}
