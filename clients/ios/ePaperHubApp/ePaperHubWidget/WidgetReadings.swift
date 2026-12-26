import Foundation

// Persist the origin alongside every selection. Two gateways may both have host 1 or lamp "desk".
struct WidgetGateway: Equatable {
    let address: String

    init?(_ override: String?, fallback: String) {
        var value = override?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        if value.isEmpty { value = fallback }
        if !value.contains("://") { value = "http://" + value }
        guard var parts = URLComponents(string: value), let scheme = parts.scheme?.lowercased(),
              scheme == "http" || scheme == "https", let host = parts.host, !host.isEmpty,
              parts.user == nil, parts.password == nil, parts.query == nil, parts.fragment == nil,
              parts.path.isEmpty || parts.path == "/", parts.port.map({ (1...65535).contains($0) }) ?? true else { return nil }
        parts.scheme = scheme
        parts.host = host.lowercased()
        parts.path = ""
        guard let url = parts.url else { return nil }
        address = url.absoluteString
    }

    func bind(_ id: String) -> String { address + "|" + id }

    func resolve(_ selection: String) -> String? {
        let prefix = bind("")
        guard selection.hasPrefix(prefix), selection.count > prefix.count else { return nil }
        return String(selection.dropFirst(prefix.count))
    }

    func resolveLamp(_ id: String, fallback: String) -> String? {
        if !id.contains("|"), !id.isEmpty, self == WidgetGateway(nil, fallback: fallback) { return id }
        return resolve(id)
    }

    func cacheKey(reader: String?, host: String?) -> String {
        if reader == nil && host == nil { return "readings.v1." + address }
        return "readings.v2." + bind(reader ?? "") + "|" + (host ?? "")
    }
}

struct WidgetReaders: Decodable {
    struct Reader: Decodable {
        let id: String
        let name: String
        let bat_pct: Int?
        let last_seen: TimeInterval?
        let fw_ver: String?
        let fw_release: Int?
    }
    let devices: [Reader]
}

struct WidgetSnapshot: Decodable {
    struct Telemetry: Decodable {
        let ts: TimeInterval?
        let temp_c: Double?
        let hum_pct: Double?
        let bat_pct: Int?
    }
    struct Weather: Decodable {
        let ok: Bool?
        let weather_text: String?
        let temp_c: Double?
        let updated_ts: TimeInterval?
    }
    struct Host: Decodable {
        let id: Int?
        let host_type: String?
        let ping_ms: Double?
        let name: String
        let online: Bool
        let ts: TimeInterval?
        let cpu_pct: Double?
        let temp_c: Double?

        func summary(conflict: Bool) -> String {
            guard online else { return name + " 离线" }
            if host_type == "ping" {
                return name + (ping_ms.map { String(format: " %.1f ms", $0) } ?? " 在线")
            }
            if host_type == "local" && conflict { return name + " · 本机采样冲突" }
            let cpu = cpu_pct.map { String(format: "CPU %.0f%%", $0) } ?? "CPU —"
            let temp = temp_c.map { String(format: " %.0f°C", $0) } ?? ""
            return name + " " + cpu + temp
        }
    }
    let ts: TimeInterval // Snapshot generation time, never a substitute for a sample time.
    let telemetry: Telemetry?
    let weather: Weather?
    let hosts: [Host]?
    let alert_banner: String?
}

// Store only the displayed measurements. Missing fields keep their own original
// timestamps, even when other measurements in the same response are newer.
struct WidgetReadings: Codable {
    struct Sample: Codable {
        let value: Double
        let ts: TimeInterval?
    }
    var temperature: Sample?
    var humidity: Sample?
    var battery: Sample?
    var weather: String?
    var weatherTime: TimeInterval?
    var readerName: String?
    var readerVersion: String?
    var readerLastSeen: TimeInterval?
    var host: String?
    var hostTime: TimeInterval?
    var banner: String?
    var hasCachedTelemetry = false
    var hasCachedWeather = false

    mutating func update(_ snapshot: WidgetSnapshot, hostID: String? = nil) {
        readerName = nil
        readerVersion = nil
        readerLastSeen = nil
        let tel = snapshot.telemetry
        hasCachedTelemetry = (temperature != nil && tel?.temp_c == nil)
            || (humidity != nil && tel?.hum_pct == nil)
            || (battery != nil && tel?.bat_pct == nil)
        if let value = tel?.temp_c { temperature = Sample(value: value, ts: tel?.ts) }
        if let value = tel?.hum_pct { humidity = Sample(value: value, ts: tel?.ts) }
        if let value = tel?.bat_pct { battery = Sample(value: Double(value), ts: tel?.ts) }

        if let w = snapshot.weather, w.ok != false, w.temp_c != nil || w.weather_text != nil {
            let degrees = w.temp_c.map { String(format: "%.0f°", $0) } ?? "—"
            weather = [w.weather_text, degrees].compactMap { $0 }.joined(separator: " ")
            weatherTime = w.updated_ts
            hasCachedWeather = false
        } else {
            hasCachedWeather = weather != nil
        }
        let hosts = snapshot.hosts ?? []
        let conflict = Set(hosts.filter { $0.host_type == "local" }.compactMap(\.cpu_pct)).count > 1
        let selected = hosts.first { hostID == nil || $0.id.map(String.init) == hostID }
        host = selected?.summary(conflict: conflict) ?? (hostID == nil ? nil : "所选主机不可用")
        hostTime = selected?.ts
        banner = hostID == nil ? snapshot.alert_banner : nil
    }

    mutating func updateReader(_ readers: WidgetReaders, id: String) {
        temperature = nil
        humidity = nil
        battery = nil
        hasCachedTelemetry = false
        let reader = readers.devices.first { $0.id == id }
        readerName = reader?.name ?? "所选 X4 不可用"
        if let fw = reader?.fw_ver, !fw.isEmpty {
            readerVersion = fw
        } else {
            readerVersion = reader?.fw_release.map { "r\($0)" }
        }
        readerLastSeen = reader?.last_seen
        if let reader, let level = reader.bat_pct, (0...100).contains(level) {
            battery = Sample(value: Double(level), ts: reader.last_seen)
        }
    }

    var temperatureText: String { temperature.map { String(format: "%.1f°", $0.value) } ?? "—" }
    var humidityText: String { humidity.map { String(format: "%.0f%%", $0.value) } ?? "—" }
    var batteryText: String { battery.map { String(format: "%.0f%%", $0.value) } ?? "—" }

    private static let todayFormatter: DateFormatter = {
        let f = DateFormatter()
        f.dateFormat = "HH:mm"
        return f
    }()

    private static let dateFormatter: DateFormatter = {
        let f = DateFormatter()
        f.dateFormat = "M/d HH:mm"
        return f
    }()

    static func time(_ ts: TimeInterval?) -> String {
        guard let ts, ts > 0 else { return "时间未知" }
        let date = Date(timeIntervalSince1970: ts)
        let formatter = Calendar.current.isDateInToday(date) ? todayFormatter : dateFormatter
        return formatter.string(from: date)
    }

    func hasStaleTelemetry(now: TimeInterval = Date().timeIntervalSince1970) -> Bool {
        guard readerName == nil else { return false }
        let values = [temperature, humidity, battery].compactMap { $0 }
        guard !values.isEmpty else { return false }
        for item in values {
            guard let ts = item.ts, ts > 0 else { return true }
            let age = now - ts
            if age > 7200 || age < -300 { return true }
        }
        return false
    }

    func sampleLabel(live: Bool, now: TimeInterval? = nil) -> String {
        if readerName != nil {
            return (live ? "最近请求 · " : "离线 · ") + Self.time(readerLastSeen)
        }
        let values = [temperature, humidity, battery].compactMap { $0 }
        let times = values.compactMap(\.ts)
        let stale = now.map { hasStaleTelemetry(now: $0) } ?? false
        let prefix = !live ? "离线" : (hasCachedTelemetry ? "含缓存" : (stale ? "较旧" : "采样"))
        if values.isEmpty { return live ? "暂无采样" : "离线 · 暂无采样" }
        let oldest = times.count == values.count ? times.min() : nil
        let mixed = Set(times).count > 1 && oldest != nil
        return prefix + " · " + (mixed ? "最早 " : "") + Self.time(oldest)
    }
}

struct LampList: Decodable {
    struct Device: Decodable {
        let did: String
        let name: String
        let online: Bool?
        let controllable: Bool?
        let on: Bool?
    }
    struct Command: Encodable {
        let did: String
        let power: Bool
    }
    let logged_in: Bool
    let devices: [Device]

    func toggleCommand(for id: String) -> Command? {
        guard logged_in, !id.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else { return nil }
        let matches = devices.filter { $0.did == id }
        guard matches.count == 1, let device = matches.first, device.online == true,
              device.controllable == true, let on = device.on else { return nil }
        return Command(did: id, power: !on)
    }
}
