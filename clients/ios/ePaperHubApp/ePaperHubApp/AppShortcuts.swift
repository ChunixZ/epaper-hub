import AppIntents
import Foundation

// MARK: - 1. Lock ePaper to Standby Cover (Siri / Apple Automation)
struct LockEPaperIntent: AppIntent {
    static var title: LocalizedStringResource = "墨水屏立即锁屏"
    static var description = IntentDescription("通过蓝牙将 ePaper Hub 墨水屏立刻切换至休眠锁屏封面。")
    static var openAppWhenRun: Bool = false

    @MainActor
    func perform() async throws -> some IntentResult & ProvidesDialog {
        guard let bridge = BLEBridgeManager.shared, bridge.isConnected else {
            return .result(dialog: "墨水屏当前未连接蓝牙，请先唤醒设备。")
        }
        let ok = bridge.sendRemoteLock()
        return .result(dialog: ok ? "已发送锁屏指令，等待微雪确认。" : "发送锁屏指令失败。")
    }
}

// MARK: - 2. Push Desktop Sticky Note to ePaper
struct PushEPaperNoteIntent: AppIntent {
    static var title: LocalizedStringResource = "推送便签到墨水屏"
    static var description = IntentDescription("发送一条大字桌面便签到 ePaper Hub 墨水屏显示，可选固定在锁屏封面底部。")
    static var openAppWhenRun: Bool = false

    @Parameter(title: "便签内容")
    var text: String

    @Parameter(title: "固定在锁屏封面", default: true)
    var pinToLockScreen: Bool

    @MainActor
    func perform() async throws -> some IntentResult & ProvidesDialog {
        guard let bridge = BLEBridgeManager.shared, bridge.isConnected else {
            return .result(dialog: "墨水屏未连接蓝牙，暂时无法推送便签。")
        }
        let ok = bridge.sendDesktopNote(title: "Siri 便签", body: text, pin: pinToLockScreen)
        return .result(dialog: ok ? "已发送便签，等待微雪确认。" : "推送便签失败。")
    }
}

// MARK: - 3. Control Mi Home Device via Pi Gateway (Works Anywhere over ZeroTier!)
struct ControlMijiaIntent: AppIntent {
    static var title: LocalizedStringResource = "控制米家设备"
    static var description = IntentDescription("经树莓派网关控制家里的小米米家灯光或插座（支持苹果快捷指令定时自动化）。")
    static var openAppWhenRun: Bool = false

    @Parameter(title: "设备名称（如：台灯、彩光灯泡）")
    var deviceName: String

    @Parameter(title: "开启设备", default: false)
    var turnOn: Bool

    func perform() async throws -> some IntentResult & ProvidesDialog {
        let baseURL = (UserDefaults.standard.string(forKey: "gatewayURL") ?? "http://epaper-hub.local:8080")
            .trimmingCharacters(in: .whitespacesAndNewlines)
        let api = GatewayAPI()
        let devs = try await api.fetchMijiaDevices(baseURL: baseURL)
        guard let match = devs.first(where: { $0.name.localizedCaseInsensitiveContains(deviceName) || deviceName.localizedCaseInsensitiveContains($0.name) }) else {
            return .result(dialog: "未找到名为「\(deviceName)」的米家设备。")
        }
        try await api.controlMijia(baseURL: baseURL, did: match.did, power: turnOn)
        return .result(dialog: "已\(turnOn ? "打开" : "关闭")\(match.name)。")
    }
}

// MARK: - 4. Query Home Indoor Climate & ePaper Battery
struct QueryHomeEnvIntent: AppIntent {
    static var title: LocalizedStringResource = "查看家里温湿度"
    static var description = IntentDescription("读取 ePaper Hub SHTC3 实测室内温湿度、墨水屏电量与室外天气。")
    static var openAppWhenRun: Bool = false

    func perform() async throws -> some IntentResult & ProvidesDialog {
        let baseURL = (UserDefaults.standard.string(forKey: "gatewayURL") ?? "http://epaper-hub.local:8080")
            .trimmingCharacters(in: .whitespacesAndNewlines)
        guard let url = URL(string: baseURL + "/api/v1/kiosk/snapshot") else {
            return .result(dialog: "网关地址无效。")
        }
        let (data, _) = try await URLSession.shared.data(from: url)
        guard let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            return .result(dialog: "无法解析网关数据。")
        }
        let tel = obj["telemetry"] as? [String: Any]
        let weather = obj["weather"] as? [String: Any]
        let t = (tel?["temp_c"] as? Double).map { String(format: "%.1f", $0) } ?? "--"
        let h = (tel?["hum_pct"] as? Double).map { String(format: "%.0f", $0) } ?? "--"
        let bat = (tel?["bat_pct"] as? Int).map { "\($0)%" } ?? "--"
        let wtxt = (weather?["weather_text"] as? String) ?? ""
        let wtemp = (weather?["temp_c"] as? Double).map { String(format: "%.0f度", $0) } ?? ""
        return .result(dialog: "家里室内温度 \(t) 度，湿度 \(h)%，墨水屏电量 \(bat)，室外\(wtxt)\(wtemp)。")
    }
}

// MARK: - Siri App Shortcuts Provider
struct EPaperAppShortcuts: AppShortcutsProvider {
    static var appShortcuts: [AppShortcut] {
        AppShortcut(
            intent: LockEPaperIntent(),
            phrases: [
                "用 \(.applicationName) 锁屏",
                "把 \(.applicationName) 墨水屏锁屏",
            ],
            shortTitle: "墨水屏锁屏",
            systemImageName: "lock.fill"
        )
        AppShortcut(
            intent: QueryHomeEnvIntent(),
            phrases: [
                "用 \(.applicationName) 查家里温湿度",
                "问 \(.applicationName) 室内温度",
            ],
            shortTitle: "家里温湿度",
            systemImageName: "thermometer.medium"
        )
        AppShortcut(
            intent: PushEPaperNoteIntent(),
            phrases: [
                "用 \(.applicationName) 推便签",
            ],
            shortTitle: "推桌面便签",
            systemImageName: "note.text"
        )
        AppShortcut(
            intent: ControlMijiaIntent(),
            phrases: [
                "用 \(.applicationName) 控米家",
            ],
            shortTitle: "控制米家",
            systemImageName: "lightbulb.fill"
        )
    }
}
