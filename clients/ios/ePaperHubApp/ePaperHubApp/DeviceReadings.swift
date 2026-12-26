import Combine
import Foundation

extension LANHostStatus {
    var identity: String { id.map(String.init) ?? name }

    var isLocal: Bool { host_type == "local" }
    var displayName: String { isLocal ? name + " · 网关本机" : name }

    var statusText: String { online ? "在线" : "离线" }

    var sampleText: String {
        guard let ts, ts > 0 else { return "采样时间未知" }
        return "采样于 " + Date(timeIntervalSince1970: ts).formatted(.dateTime.month().day().hour().minute().second())
    }

    var dockerText: String {
        guard let running = docker_ok, let total = docker_total else { return "Docker 未采集" }
        if total == 0 { return "Docker 无容器" }
        return "Docker 运行 \(running)/\(total) 个容器" + (running < total ? "，有容器未运行" : "")
    }

    var readings: [String] {
        guard online else { return [] }
        if host_type == "ping" {
            return [ping_ms.map { String(format: "Ping %.1f ms", $0) } ?? "仅检测连通性"]
        }
        var metrics = [("CPU", cpu_pct), ("内存", mem_pct), ("磁盘", disk_pct)]
            .compactMap { label, value in value.map { String(format: "%@ %.1f%%", label, $0) } }
        if let temp_c { metrics.append(String(format: "%.1f°C", temp_c)) }
        return metrics.isEmpty ? [dockerText] : [metrics.joined(separator: " · "), dockerText]
    }

    var alertKinds: [String] {
        guard online else { return ["offline"] }
        return (alerts ?? []).filter { kind in
            if kind == "docker" {
                guard let running = docker_ok, let total = docker_total else { return false }
                return total > 0 && running < total
            }
            return true
        }
    }

    var alertText: String {
        alertKinds.map(alertDescription).joined(separator: "、")
    }

    func alertDescription(_ kind: String) -> String {
        switch kind {
        case "cpu": return cpu_pct.map { String(format: "CPU %.1f%%", $0) } ?? "CPU 使用率过高"
        case "temp": return temp_c.map { String(format: "高温 %.1f°C", $0) } ?? "高温"
        case "disk": return disk_pct.map { String(format: "磁盘 %.1f%%", $0) } ?? "磁盘空间不足"
        case "docker": return dockerText
        case "offline": return "离线"
        default: return kind
        }
    }
}

extension LANHostSnapshot {
    private var localHosts: [LANHostStatus] { hosts.filter(\.isLocal) }
    private var conflictingCPU: Bool { Set(localHosts.compactMap(\.cpu_pct)).count > 1 }

    var sourceWarning: String? {
        guard localHosts.count > 1 else { return nil }
        return "\(localHosts.count) 条记录都在读取网关本机。请在网关主机管理中将其他设备改为 Ping 或 SSH。"
            + (conflictingCPU ? "本轮本机 CPU 读数不一致，暂不判定 CPU 告警。" : "")
    }

    // Earlier gateways sampled one shared counter repeatedly in the same batch.
    // Keep other metrics and remote alarms, but never attribute those CPU spikes to a named device.
    var displayHosts: [LANHostStatus] {
        guard conflictingCPU else { return hosts }
        return hosts.map { sample in
            guard sample.isLocal else { return sample }
            var copy = sample
            copy.cpu_pct = nil
            copy.alerts?.removeAll { $0 == "cpu" }
            return copy
        }
    }

    var legacyBanner: String? {
        guard !alert_banner.isEmpty, hosts.isEmpty || hosts.contains(where: { $0.alerts == nil }) else { return nil }
        return alert_banner
    }

    // A change in the measured value alone should not trigger another notification.
    func newAlertText(previous: Set<String>) -> (active: Set<String>, text: String) {
        var active = Set<String>()
        // A conflicting sample cannot establish that a prior alert has cleared.
        if conflictingCPU && previous.contains("gateway/cpu") { active.insert("gateway/cpu") }
        var messages = [String]()
        for host in displayHosts {
            let added = host.alertKinds.filter { kind in
                let shared = host.isLocal && ["cpu", "temp", "docker"].contains(kind)
                let key = "\(shared ? "gateway" : host.identity)/\(kind)"
                return active.insert(key).inserted && !previous.contains(key)
            }
            if !added.isEmpty {
                messages.append(host.displayName + " · " + added.map(host.alertDescription).joined(separator: "、"))
            }
        }
        return (active, messages.joined(separator: "，"))
    }
}

struct BatteryEstimate {
    let hours: Double
    let remainingDays: Double

    init?(points: [TelemetryPoint], charging: Bool, now: Date = Date()) {
        // Only the newest uninterrupted discharge is relevant. Older gateways have no segment IDs.
        let maxGap: TimeInterval = 3 * 3600
        guard !charging, let last = points.last, last.usb_powered != true,
              let level = last.bat_pct, (1...100).contains(level),
              (0...maxGap).contains(now.timeIntervalSince(last.date)) else { return nil }
        var start = last
        var high = level
        var count = 1
        for point in points.dropLast().reversed() {
            let gap = start.date.timeIntervalSince(point.date)
            guard point.usb_powered != true, point.discharge_id == last.discharge_id,
                  let battery = point.bat_pct, (high...100).contains(battery),
                  gap > 0, gap <= maxGap else { break }
            start = point
            high = battery
            count += 1
        }
        hours = last.date.timeIntervalSince(start.date) / 3600
        guard count >= 4, hours >= 6, high - level >= 3 else { return nil }
        remainingDays = Double(level) * hours / (24 * Double(high - level))
    }
}

enum TelemetryMetric: String, CaseIterable {
    case temperature = "温度 °C"
    case humidity = "湿度 %"
    case battery = "电量 %"

    var unit: String { self == .temperature ? "°C" : "%" }

    func samples(in points: [TelemetryPoint]) -> [ChartSample] {
        var segment = 0
        return points.enumerated().compactMap { index, point in
            let value: Double?
            switch self {
            case .temperature: value = point.temp_c
            case .humidity: value = point.hum_pct
            case .battery: value = point.bat_pct.map(Double.init)
            }
            guard let value else {
                segment += 1
                return nil
            }
            return ChartSample(id: index, date: point.date, value: value, segment: segment)
        }
    }
}

struct ChartSample: Identifiable {
    let id: Int
    let date: Date
    let value: Double
    let segment: Int
}

// Manual refresh and periodic polling may overlap. Only the latest request can publish.
@MainActor
final class DeviceReadings<Value>: ObservableObject {
    @Published private(set) var value: Value?
    @Published private(set) var failure: String?
    @Published private(set) var loading = false
    private var generation = 0

    func invalidate(clear: Bool = false) {
        generation += 1
        loading = false
        if clear {
            value = nil
            failure = nil
        }
    }

    @discardableResult
    func refresh(_ fetch: () async throws -> Value) async -> Value? {
        guard !Task.isCancelled else { return nil }
        generation += 1
        let request = generation
        loading = true
        defer { if generation == request { loading = false } }
        do {
            let result = try await fetch()
            guard generation == request, !Task.isCancelled else { return nil }
            value = result
            failure = nil
            return result
        } catch {
            guard generation == request, !Task.isCancelled else { return nil }
            failure = GatewayError.describe(error)
            return nil
        }
    }
}
