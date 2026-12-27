import Combine
import Foundation
import Security

struct LANHostSnapshot: Decodable {
    let hosts: [LANHostStatus]
    let alert_banner: String
    var ts: TimeInterval? = nil
    var weather: HomeWeather? = nil
    var telemetry: HomeTelemetry? = nil
    var ai_usage: HomeAIUsage? = nil
    var calendar_events: [CalendarEventItem]? = nil
}

struct CalendarEventItem: Identifiable, Decodable {
    let title: String
    let date: String
    let start_time: String?
    let end_time: String?
    let all_day: Bool?
    let location: String?
    let calendar: String?
    let is_today: Bool?
    let start_ts: Int?

    var id: String { "\(date)-\(start_time ?? "all")-\(title)" }
    var timeLabel: String {
        let day = (is_today == true) ? "今日" : String(date.suffix(5))
        if all_day == true { return "\(day) 全天" }
        return "\(day) \(start_time ?? "")"
    }
}

struct RSSRunResponse: Decodable {
    let ok: Bool
    let title: String?
    let articles: Int?
    let error: String?
}

struct NotificationHistoryItem: Identifiable, Decodable {
    let ts: Int
    let event: String?
    let title: String?
    let body: String?

    var id: String { "\(ts)-\(event ?? "")-\(title ?? "")" }
}

struct NotificationSummary: Decodable {
    let enabled: Bool
    let active_count: Int?
    let low_battery_pct: Int?
    let history: [NotificationHistoryItem]?
}

enum BatteryLifeEstimator {
    static func estimate(points: [TelemetryPoint]) -> String? {
        guard let latest = points.last else { return nil }
        if latest.usb_powered == true { return "USB 供电中" }
        var seg: [TelemetryPoint] = []
        for p in points.reversed() {
            guard p.usb_powered != true, let pct = p.bat_pct, p.ts > 0 else { break }
            if let prevPct = seg.last?.bat_pct, pct < prevPct - 3 { break }
            seg.append(p)
        }
        seg.reverse()
        guard seg.count >= 2,
              let first = seg.first, let last = seg.last,
              let startPct = first.bat_pct, let endPct = last.bat_pct else { return nil }
        let hours = Double(last.ts - first.ts) / 3600.0
        let drop = Double(startPct - endPct)
        guard hours >= 0.75, drop >= 2.0 else { return nil }
        let rate = drop / hours
        guard rate > 0.05 else { return nil }
        let left = Double(endPct) / rate
        if left >= 48 {
            return String(format: "预计可用约 %.1f 天", left / 24.0)
        }
        return "预计可用约 \(Int(left.rounded())) 小时"
    }
}

struct HomeWeather: Decodable {
    let ok: Bool?
    let city: String?
    let weather_text: String?
    let temp_c: Double?
    let updated_ts: TimeInterval?
}

struct HomeTelemetry: Decodable {
    let ts: TimeInterval?
    let temp_c: Double?
    let hum_pct: Double?
    let bat_pct: Int?

    func isFresh(at date: Date) -> Bool {
        guard let ts, ts > 0 else { return false }
        return (0...7200).contains(date.timeIntervalSince1970 - ts)
    }
}

struct HomeAIUsage: Decodable {
    let today_calls: Int?
    let today_usd: Double?
}

enum StatusReportInterval: Int, CaseIterable {
    case off = 0, quarterHour = 15, halfHour = 30, hour = 60, twoHours = 120, sixHours = 360, day = 1440

    var title: String {
        switch self {
        case .off: return "关闭"
        case .quarterHour: return "15 分钟"
        case .halfHour: return "30 分钟"
        case .hour: return "1 小时（默认）"
        case .twoHours: return "2 小时"
        case .sixHours: return "6 小时"
        case .day: return "24 小时"
        }
    }
}

struct StatusReportingSettings: Decodable {
    let interval_minutes: Int
    let applied_interval_minutes: Int?
    let supported: Bool
    let last_report: TimeInterval?
    let quiet_enabled: Bool?
    let quiet_start_hour: Int?
    let quiet_end_hour: Int?
    let low_bat_backoff: Bool?

    var applied: Bool { supported && applied_interval_minutes == interval_minutes }
}

struct LANHostStatus: Decodable {
    let id: Int?
    let host_type: String?
    let ping_ms: Double?
    var alerts: [String]?
    let name: String
    let online: Bool
    let ts: TimeInterval?
    var cpu_pct: Double?
    let mem_pct: Double?
    let disk_pct: Double?
    let temp_c: Double?
    let docker_ok: Int?
    let docker_total: Int?
}

enum KeychainStore {
    private static let service = "com.epaperhub.companion"

    static func save(_ value: String, key: String) {
        let baseQuery: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: key,
        ]
        if value.isEmpty {
            SecItemDelete(baseQuery as CFDictionary)
            return
        }
        let data = Data(value.utf8)
        let update: [String: Any] = [
            kSecValueData as String: data,
            kSecAttrAccessible as String: kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly,
        ]
        let status = SecItemUpdate(baseQuery as CFDictionary, update as CFDictionary)
        if status == errSecItemNotFound {
            var add = baseQuery
            add[kSecValueData as String] = data
            add[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
            SecItemAdd(add as CFDictionary, nil)
        } else if status != errSecSuccess {
            SecItemDelete(baseQuery as CFDictionary)
            var add = baseQuery
            add[kSecValueData as String] = data
            add[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
            SecItemAdd(add as CFDictionary, nil)
        }
    }

    static func load(key: String) -> String {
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

enum BLEProxyPolicy {
    static let maxPendingRequests = 4
    static let maxRequestBodyBytes = 512 * 1024
    static let requestTTLSeconds: TimeInterval = 30

    /// Restricts BLE-forwarded HTTP requests to normalized `/api/v1/*` GET/POST paths
    /// so an unverified nearby peripheral cannot pivot to `/api/admin/*` or arbitrary hosts.
    static func validatedPath(method: String, path: String) -> String? {
        let verb = method.trimmingCharacters(in: .whitespacesAndNewlines).uppercased()
        guard verb.isEmpty || verb == "GET" || verb == "POST" else { return nil }
        let trimmed = path.trimmingCharacters(in: .whitespacesAndNewlines)
        guard trimmed.hasPrefix("/"), !trimmed.hasPrefix("//"),
              !trimmed.contains("\\"), !trimmed.contains("\r"), !trimmed.contains("\n") else { return nil }
        guard let comps = URLComponents(string: trimmed),
              comps.scheme == nil, comps.host == nil, comps.user == nil else { return nil }
        let rawPath = comps.percentEncodedPath
        if rawPath.localizedCaseInsensitiveContains("%2e") || rawPath.localizedCaseInsensitiveContains("%2f") ||
           rawPath.localizedCaseInsensitiveContains("%5c") { return nil }
        let segments = comps.path.split(separator: "/", omittingEmptySubsequences: false)
        if segments.contains("..") || segments.contains(".") { return nil }
        guard comps.path.hasPrefix("/api/v1/"), comps.path.count > "/api/v1/".count else { return nil }
        return comps.string
    }
}

enum WiFiQRFormatter {
    static func escape(_ value: String) -> String {
        var out = ""
        out.reserveCapacity(value.count)
        for ch in value {
            if "\\;,:\"".contains(ch) { out.append("\\") }
            out.append(ch)
        }
        return out
    }

    static func payload(ssid: String, password: String) -> String {
        let s = escape(ssid.trimmingCharacters(in: .whitespaces))
        if password.isEmpty { return "WIFI:T:nopass;S:\(s);;" }
        return "WIFI:T:WPA;S:\(s);P:\(escape(password));;"
    }
}

enum GatewayAddress {
    private static let sampleURL = "http://epaper-hub.local:8080"

    static var defaultURL: String {
        guard let configured = Bundle.main.object(forInfoDictionaryKey: "EPaperGatewayURL") as? String,
              let url = URL(string: configured),
              let scheme = url.scheme,
              ["http", "https"].contains(scheme), url.host != nil else {
            return sampleURL
        }
        return normalized(configured)
    }

    static func normalized(_ value: String) -> String {
        var address = value.trimmingCharacters(in: .whitespacesAndNewlines)
        while address.hasSuffix("/") { address.removeLast() }
        if !address.isEmpty && !address.hasPrefix("http://") && !address.hasPrefix("https://") {
            address = "http://" + address
        }
        return address
    }

    static var savedURL: String {
        let saved = normalized(UserDefaults.standard.string(forKey: "gatewayURL") ?? "")
        return saved.isEmpty || saved == sampleURL ? defaultURL : saved
    }
}

final class AppSettingsStore: ObservableObject {
    @Published var gatewayURL: String {
        didSet { UserDefaults.standard.set(gatewayURL, forKey: "gatewayURL") }
    }
    @Published var deviceToken: String {
        didSet { KeychainStore.save(deviceToken, key: "deviceToken") }
    }
    @Published var adminPassword: String {
        didSet { KeychainStore.save(adminPassword, key: "adminPassword") }
    }
    @Published var backgroundBridgeEnabled: Bool {
        didSet { UserDefaults.standard.set(backgroundBridgeEnabled, forKey: "backgroundBridgeEnabled") }
    }
    @Published var backupPhotoToPi: Bool {
        didSet { UserDefaults.standard.set(backupPhotoToPi, forKey: "backupPhotoToPi") }
    }

    init() {
        self.gatewayURL = GatewayAddress.savedURL
        self.deviceToken = KeychainStore.load(key: "deviceToken")
        self.adminPassword = KeychainStore.load(key: "adminPassword")
        if UserDefaults.standard.object(forKey: "backgroundBridgeEnabled") == nil {
            self.backgroundBridgeEnabled = true
        } else {
            self.backgroundBridgeEnabled = UserDefaults.standard.bool(forKey: "backgroundBridgeEnabled")
        }
        if UserDefaults.standard.object(forKey: "backupPhotoToPi") == nil {
            self.backupPhotoToPi = true
        } else {
            self.backupPhotoToPi = UserDefaults.standard.bool(forKey: "backupPhotoToPi")
        }
    }

    var normalizedBaseURL: String {
        GatewayAddress.normalized(gatewayURL)
    }
}

struct NetworkConfigStatus {
    private(set) var requestID: UInt16?
    private(set) var saved = false
    private(set) var message = ""
    var pending: Bool { requestID != nil }

    mutating func begin(_ id: UInt16) -> Bool {
        guard !pending else { return false }
        requestID = id
        saved = false
        message = "已发送配置，等待设备接收"
        return true
    }

    mutating func receive(_ id: UInt16, ok: Bool, phase: String?) -> Bool {
        guard id == requestID else { return false }
        switch phase {
        case "received" where ok && !saved:
            message = "设备已收到配置，正在保存"
            return true
        case "saved" where ok:
            saved = true
            message = "配置已保存，等待联网验证"
            return true
        case "verified" where ok:
            saved = true
            message = "配置已保存，已通过首选 Wi-Fi 连接网关"
        case "unverified" where ok:
            saved = true
            message = "配置已保存，当前没有启用可验证的 Wi-Fi"
        case "unreachable" where !ok:
            saved = true
            message = "配置已保存，但首选 Wi-Fi 未连通网关，请检查密码和网关地址"
        case "busy" where !ok: message = "设备仍在处理上一条配置，请稍后重试"
        case "invalid" where !ok: message = "配置无效或网络已移除，请刷新后重试"
        case "save_failed" where !ok: message = "设备保存失败，请重试"
        case nil: message = ok ? "旧版固件已接收配置，保存和联网结果待确认" : "设备未接收配置"
        default: return false
        }
        requestID = nil
        return true
    }

    mutating func interrupt(_ reason: String) {
        guard pending else { return }
        requestID = nil
        message = reason + (saved ? "，配置已保存，联网结果待确认" : "，配置是否保存待确认")
    }
}

// The high sequence bit means more bytes follow. Decode only complete
// snapshots, as a frame boundary can split a UTF-8 character.
struct StatusReply {
    private var requestID: UInt16?
    private var next: UInt16 = 0
    private var bytes = Data()

    init(requestID: UInt16? = nil) { self.requestID = requestID }

    mutating func receive(id: UInt16, sequence: UInt16, payload: Data) -> DeviceStatusSnapshot? {
        guard id == requestID else { return nil }
        guard (sequence & 0x7fff) == next, !payload.isEmpty, bytes.count + payload.count < 1536 else {
            self = StatusReply()
            return nil
        }
        bytes.append(payload)
        next += 1
        guard sequence & 0x8000 == 0 else { return nil }
        defer { self = StatusReply() }
        return try? JSONDecoder().decode(DeviceStatusSnapshot.self, from: bytes)
    }
}

struct DeviceStatusSnapshot: Codable {
    var ver: String?
    var slot: String?
    var bat_v: Double?
    var bat_pct: Int?
    var chg: Bool?
    var temp_c: Double?
    var hum_pct: Double?
    var mode: Int?
    var nmod: Int?
    var ssid: String?
    var wifi_list: [String]?
    var clock_ts: Int?
    var telemetry_ts: Int?
    var diag_ts: Int?
    var report_interval_minutes: Int?

    var modeName: String {
        mode.flatMap(ScreenMode.init(rawValue:))?.title ?? "—"
    }

    var netModeName: String {
        guard let nmod else { return "—" }
        switch nmod {
        case 1: return "仅 Wi-Fi"
        case 2: return "仅蓝牙"
        default: return "自动回退"
        }
    }
}

struct ProxyLogEntry: Identifiable {
    let id = UUID()
    let timestamp: Date
    let method: String
    let path: String
    let statusCode: Int
    let durationMs: Int
    let bytes: Int
    let note: String
}

struct MijiaDeviceItem: Identifiable, Decodable {
    let did: String
    let name: String
    let model: String?
    let online: Bool
    var on: Bool?
    var summary: String?
    let localip: String?
    var brightness: Int?
    let has_brightness: Bool?
    var color_temp: Int?
    let has_color_temp: Bool?
    let ct_min: Int?
    let ct_max: Int?

    var id: String { did }
}

struct MijiaResponse: Decodable {
    let logged_in: Bool?
    let devices: [MijiaDeviceItem]?
}

struct DictEntry: Identifiable, Decodable {
    let word: String
    let phonetic: String?
    let translation: String?
    let definition: String?
    let pos: String?
    let tag: String?

    var id: String { word }
}

struct DictLookupResponse: Decodable {
    let query: String?
    let dict_count: Int?
    let results: [DictEntry]?
}

struct OtaLatestInfo: Decodable {
    let available: Bool?
    let release: Int?
    let version: String?
    let size: Int?
    let sha256: String?
    let notes: String?
    let uploaded_at: Int?
}

struct TelemetryPoint: Identifiable, Decodable {
    let ts: Int
    let temp_c: Double?
    let hum_pct: Double?
    let bat_v: Double?
    let bat_pct: Int?
    let discharge_id: Int?
    let usb_powered: Bool?
    let mode: String?

    var id: Int { ts }
    var date: Date { Date(timeIntervalSince1970: TimeInterval(ts)) }
}

struct TelemetryHistoryResponse: Decodable {
    let hours: Int
    let points: [TelemetryPoint]
}

struct AIChatBubble: Identifiable {
    let id = UUID()
    let isUser: Bool
    let text: String
    let model: String?
    let toolActions: [String]
}

@MainActor
final class AIConversation: ObservableObject {
    @Published var selectedModel = ""
    @Published var messages: [AIChatBubble] = []
    @Published private(set) var pendingAction: AIAction?
    @Published var failedAction: (action: AIAction, reason: String)?
    // Reset clears the gateway conversation context but not its history endpoint.
    private(set) var didReset = false

    func perform(_ action: AIAction, request: () async throws -> Void) async -> Bool {
        guard pendingAction == nil else { return false }
        pendingAction = action
        failedAction = nil
        defer { pendingAction = nil }
        do {
            try await request()
            try Task.checkCancellation()
            switch action {
            case .selectModel(let model):
                selectedModel = model
            case .reset:
                didReset = true
                messages.removeAll()
            }
            return true
        } catch {
            failedAction = (action, GatewayError.describe(error))
            return false
        }
    }
}

struct VoiceHistoryItem: Identifiable, Decodable {
    let id: Int
    let ts: Int
    let provider: String?
    let model: String?
    let user_text: String?
    let assistant_text: String?
    let tool_actions: [String]?

    var date: Date { Date(timeIntervalSince1970: TimeInterval(ts)) }
}

struct VoiceHistoryResponse: Decodable {
    let items: [VoiceHistoryItem]?
}

struct VoiceAskTextResponse: Decodable {
    let user_text: String?
    let assistant_text: String?
    let reply_text: String?
    let tool_actions: [String]?
    let model: String?
}

struct AIDailyStat: Identifiable, Decodable {
    let day: String
    let calls: Int
    let tokens: Int
    let usd: Double
    var id: String { day }
}

struct AIModelStat: Identifiable, Decodable {
    let model: String
    let provider: String
    let calls: Int
    let tokens: Int
    let usd: Double
    var id: String { model }
}

struct AIOverviewResponse: Decodable {
    let provider: String?
    let model: String?
    let today_calls: Int?
    let today_tokens: Int?
    let today_usd: Double?
    let month_calls: Int?
    let month_tokens: Int?
    let month_usd: Double?
    let daily: [AIDailyStat]?
    let models: [AIModelStat]?
}

struct DailyCalendarInfo: Decodable {
    let enabled: Bool
    let date: String?
    let weekday: String?
    let lunar_text: String?
    let ganzhi: String?
    let zodiac: String?
    let solar_term: String?
    let good: String?
    let avoid: String?
    let quote: String?
}

// The ESP32 confirms receipt before running OTA. Only a new status response
// from the original peripheral after a disconnect can confirm the installed version.
struct FirmwareUpdate {
    enum Phase: Equatable {
        case sent, received, checking, updating(Int), rebooting, waitingForReconnect, verifying
        case confirmed, mismatch(String), failed(String), expired
    }

    let deviceID: UUID
    let target: String
    private(set) var phase: Phase = .sent
    private var verificationID: UInt16?
    private let otaRequestID: UInt16?

    init(deviceID: UUID, target: String, requestID: UInt16? = nil) {
        self.otaRequestID = requestID
        self.deviceID = deviceID
        self.target = target
    }

    var isPending: Bool {
        switch phase {
        case .sent, .received, .checking, .updating, .rebooting, .waitingForReconnect, .verifying: return true
        default: return false
        }
    }

    var message: String {
        switch phase {
        case .sent: return "已发送升级请求，等待设备确认"
        case .received: return "设备已收到升级请求，等待检查"
        case .checking: return "微雪正在检查更新"
        case .updating(let pct): return "固件升级 \(pct)%，请勿断电"
        case .rebooting: return "固件已写入，等待微雪重启并核对版本"
        case .waitingForReconnect: return "等待原设备重新连接，目标版本 \(target)"
        case .verifying: return "已重连，正在核对固件版本"
        case .confirmed: return "升级成功，已核实 \(target)"
        case .mismatch(let version): return "重连后上报 \(version)，与目标 \(target) 不符"
        case .failed(let reason): return reason
        case .expired: return "未能在 5 分钟内核实 \(target)，请检查微雪屏幕和上报版本"
        }
    }

    mutating func acknowledge(checking: Bool) {
        guard phase == .sent || phase == .received else { return }
        phase = checking ? .checking : .received
    }

    mutating func receiveOTA(from id: UUID, requestID: UInt16, event: String,
                             percent: Int?, reason: String?) -> Bool {
        guard id == deviceID, requestID == otaRequestID, isPending,
              phase != .waitingForReconnect, phase != .verifying, phase != .rebooting else { return false }
        switch event {
        case "progress":
            guard let percent, (0...100).contains(percent) else { return false }
            if case .updating(let last) = phase, percent <= last { return false }
            phase = .updating(percent)
        case "rebooting":
            phase = .rebooting
        case "failed":
            switch reason {
            case "LOW BATTERY": fail("电量低于 30%，请接入电源再升级")
            case "NETWORK": fail("微雪未能连接 Wi-Fi 或蓝牙中转")
            case "NO TF": fail("蓝牙升级需要 TF 卡，请插卡后重试")
            case "CHECK FAILED": fail("无法从网关获取固件信息")
            case "NO FIRMWARE": fail("网关没有可用固件")
            case "VERSION CHANGED": fail("目标版本已变化，请重新检查更新")
            case "CANCELLED": fail("微雪已取消升级")
            case "SHA256 ERR": fail("固件摘要校验失败，请检查网关上的固件")
            case "BLE DL FAIL", "TIMEOUT", "INCOMPLETE": fail("固件下载中断，请检查连接后重试")
            case "FLASH ERR": fail("固件写入失败")
            default: fail("升级失败（\(reason ?? "原因未知")）")
            }
        default: return false
        }
        return true
    }

    mutating func fail(_ reason: String) {
        if isPending { phase = .failed(reason) }
    }

    mutating func disconnected(_ id: UUID) {
        guard id == deviceID, isPending else { return }
        verificationID = nil
        phase = .waitingForReconnect
    }

    mutating func requestedStatus(from id: UUID, requestID: UInt16) {
        guard id == deviceID, phase == .waitingForReconnect || phase == .verifying else { return }
        verificationID = requestID
        phase = .verifying
    }

    mutating func verify(_ version: String?, from id: UUID, requestID: UInt16) {
        guard phase == .verifying, id == deviceID, requestID == verificationID,
              let version, !version.isEmpty else { return }
        phase = version == target ? .confirmed : .mismatch(version)
    }

    mutating func expire() {
        if isPending { phase = .expired }
    }
}

extension OtaLatestInfo {
    var packageDescription: String {
        guard let size, size > 0 else { return "大小未知" }
        return ByteCountFormatter.string(fromByteCount: Int64(size), countStyle: .file)
    }

    var releaseNotes: String {
        guard let text = notes?.trimmingCharacters(in: .whitespacesAndNewlines), !text.isEmpty else {
            return "暂无更新说明"
        }
        return text
    }
}
