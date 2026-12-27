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
        let baseURL = GatewayAddress.savedURL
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
        let baseURL = GatewayAddress.savedURL
        let token = KeychainStore.load(key: "deviceToken")
        let api = GatewayAPI()
        do {
            let snap = try await api.fetchHostSnapshot(baseURL: baseURL, token: token)
            let t = snap.telemetry?.temp_c.map { String(format: "%.1f", $0) } ?? "--"
            let h = snap.telemetry?.hum_pct.map { String(format: "%.0f", $0) } ?? "--"
            let bat = snap.telemetry?.bat_pct.map { "\($0)%" } ?? "--"
            let wtxt = snap.weather?.weather_text ?? ""
            let wtemp = snap.weather?.temp_c.map { String(format: "%.0f度", $0) } ?? ""
            return .result(dialog: "家里室内温度 \(t) 度，湿度 \(h)%，墨水屏电量 \(bat)，室外\(wtxt)\(wtemp)。")
        } catch {
            return .result(dialog: "读取失败：\(GatewayError.describe(error))。")
        }
    }
}

// MARK: - 5. Push Sticky Note to Xteink X4 via Gateway (Works over LAN/ZeroTier!)
struct PushX4NoteIntent: AppIntent {
    static var title: LocalizedStringResource = "推送便签到 X4 阅读器"
    static var description = IntentDescription("经树莓派网关将 32 字以内中文便签直接推送到 Xteink X4 看板，无需蓝牙连接。")
    static var openAppWhenRun: Bool = false

    @Parameter(title: "便签内容（最多 32 字）")
    var text: String

    func perform() async throws -> some IntentResult & ProvidesDialog {
        let baseURL = GatewayAddress.savedURL
        let api = GatewayAPI()
        do {
            try await api.pushX4Note(baseURL: baseURL, note: text)
            return .result(dialog: text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? "已清空 X4 看板便签。" : "已推送便签到 X4 看板。")
        } catch {
            return .result(dialog: "推送失败：\(GatewayError.describe(error))。")
        }
    }
}

// MARK: - 6. Save Web Article to ePaper Book Shelf (Read-Later)
struct SaveURLToEPaperIntent: AppIntent {
    static var title: LocalizedStringResource = "网页保存到墨水屏书库"
    static var description = IntentDescription("自动抓取网页正文并排版生成电子书，同步至 X4 无线书库与微雪书架。")
    static var openAppWhenRun: Bool = false

    @Parameter(title: "文章网址")
    var url: URL

    @Parameter(title: "自定义书名（选填）")
    var title: String?

    func perform() async throws -> some IntentResult & ProvidesDialog {
        let baseURL = GatewayAddress.savedURL
        let token = KeychainStore.load(key: "deviceToken")
        let api = GatewayAPI()
        do {
            let book = try await api.saveArticleURL(baseURL: baseURL, token: token, url: url.absoluteString, title: title)
            return .result(dialog: "已收录《\(book.title)》到墨水屏书库。")
        } catch {
            return .result(dialog: "收录失败：\(GatewayError.describe(error))。")
        }
    }
}

// MARK: - 7. Generate Today's RSS Digest Immediately
struct RunRSSDigestIntent: AppIntent {
    static var title: LocalizedStringResource = "立即生成今日 RSS 精选"
    static var description = IntentDescription("让树莓派网关立刻抓取 RSS 订阅源并打包为今日电子书。")
    static var openAppWhenRun: Bool = false

    func perform() async throws -> some IntentResult & ProvidesDialog {
        let baseURL = GatewayAddress.savedURL
        let api = GatewayAPI()
        do {
            let res = try await api.runRSSDigest(baseURL: baseURL)
            if res.ok {
                return .result(dialog: "已生成《\(res.title ?? "每日精选")》，收录 \(res.articles ?? 0) 篇文章。")
            }
            return .result(dialog: "生成失败：\(res.error ?? "请先在后台添加订阅源")。")
        } catch {
            return .result(dialog: "生成失败：\(GatewayError.describe(error))。")
        }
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
        AppShortcut(
            intent: PushX4NoteIntent(),
            phrases: [
                "用 \(.applicationName) 给 X4 发便签",
            ],
            shortTitle: "发便签到 X4",
            systemImageName: "rectangle.and.pencil.and.ellipsis"
        )
        AppShortcut(
            intent: SaveURLToEPaperIntent(),
            phrases: [
                "用 \(.applicationName) 保存文章到墨水屏",
            ],
            shortTitle: "稍后阅读入库",
            systemImageName: "doc.text.magnifyingglass"
        )
        AppShortcut(
            intent: RunRSSDigestIntent(),
            phrases: [
                "用 \(.applicationName) 生成今日精选",
            ],
            shortTitle: "生成 RSS 日报",
            systemImageName: "newspaper.fill"
        )
    }
}
