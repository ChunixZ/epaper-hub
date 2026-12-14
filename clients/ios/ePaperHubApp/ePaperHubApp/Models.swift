import Foundation
import Security

enum KeychainStore {
    private static let service = "com.epaperhub.companion"

    static func save(_ value: String, key: String) {
        let data = Data(value.utf8)
        let query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: key,
        ]
        SecItemDelete(query as CFDictionary)
        var add = query
        add[kSecValueData as String] = data
        SecItemAdd(add as CFDictionary, nil)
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
    @Published var backgroundBridgeEnabled: Bool {
        didSet { UserDefaults.standard.set(backgroundBridgeEnabled, forKey: "backgroundBridgeEnabled") }
    }
    @Published var backupPhotoToPi: Bool {
        didSet { UserDefaults.standard.set(backupPhotoToPi, forKey: "backupPhotoToPi") }
    }

    init() {
        self.gatewayURL = GatewayAddress.savedURL
        self.deviceToken = KeychainStore.load(key: "deviceToken")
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

    var modeName: String {
        switch mode ?? -1 {
        case 0: return "1 时钟天气"
        case 1: return "2 状态监控"
        case 2: return "3 语音助手"
        case 3: return "4 电子书"
        case 4: return "5 背单词"
        case 5: return "6 电子相框"
        case 6: return "7 系统设置"
        default: return "未知"
        }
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

    var id: Int { ts }
    var date: Date { Date(timeIntervalSince1970: TimeInterval(ts)) }
}

struct TelemetryHistoryResponse: Decodable {
    let hours: Int?
    let points: [TelemetryPoint]?
    let alert_banner: String?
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
