import Combine
import Foundation

enum CompanionDevice: String, CaseIterable {
    case waveshare = "微雪 1.54"
    case x4 = "Xteink X4"

    func supports(_ capability: DeviceCapability) -> Bool {
        capability == .status || self == .waveshare
    }
    var firmwarePath: String {
        self == .x4 ? "/api/v1/ota/xteink-x4/latest" : "/api/v1/ota/latest"
    }
}

enum DeviceCapability: Hashable {
    case status, image, note, mode, resourceSync, network, ota
}

enum DeviceRoute: Hashable {
    case waveshare
    case x4(String?)

    var device: CompanionDevice {
        if case .waveshare = self { return .waveshare }
        return .x4
    }

    var readerID: String? {
        if case .x4(let id) = self { return id }
        return nil
    }
}

enum CompanionTab: Hashable { case home, device, content, ai }

enum ContentTool: String, Hashable, CaseIterable {
    case photo = "照片编辑"
    case note = "桌面便签"
    case qr = "二维码"
    case calendar = "日历封面"
    case books = "电子书"

    var icon: String {
        switch self {
        case .photo: return "photo"
        case .note: return "note.text"
        case .qr: return "qrcode"
        case .calendar: return "calendar"
        case .books: return "book"
        }
    }

    var sendingCapability: DeviceCapability {
        switch self {
        case .note: return .note
        case .books: return .resourceSync
        default: return .image
        }
    }
}

@MainActor
final class CompanionNavigation: ObservableObject {
    @Published var tab: CompanionTab = .home
    @Published var devicePath: [DeviceRoute] = []
    @Published var contentPath: [ContentTool] = []

    func open(_ tool: ContentTool) {
        contentPath = [tool]
        tab = .content
    }

    func openDevice(_ route: DeviceRoute) {
        devicePath = [route]
        tab = .device
    }
}

enum ScreenMode: Int, CaseIterable {
    case clock, monitor, voice, reader, vocabulary, photo, settings

    var title: String {
        switch self {
        case .clock: return "时钟天气"
        case .monitor: return "状态监控"
        case .voice: return "语音助手"
        case .reader: return "电子书"
        case .vocabulary: return "背单词"
        case .photo: return "电子相框"
        case .settings: return "系统设置"
        }
    }
}

struct ReaderList: Decodable {
    struct Reader: Decodable, Identifiable {
        let id: String
        let name: String
        let fw_ver: String?
        let fw_release: Int?
        let bat_pct: Int?
        let last_seen: Double?

        var version: String? {
            if let fw_ver, !fw_ver.isEmpty { return fw_ver }
            return fw_release.map { "r\($0)" }
        }

        var lastRequest: String {
            guard let last_seen, last_seen > 0 else { return "暂无请求记录" }
            return Date(timeIntervalSince1970: last_seen).formatted(date: .abbreviated, time: .standard)
        }
    }
    let devices: [Reader]
}

extension OtaLatestInfo {
    var stableVersion: String? {
        guard available != false else { return nil }
        if let version, !version.isEmpty { return version }
        return release.map { "r\($0)" }
    }

    func compare(_ current: String?, serial: Int? = nil) -> ComparisonResult? {
        guard let stableVersion else { return nil }
        let legacySerial = current.flatMap { $0.hasPrefix("r") ? Int($0.dropFirst()) : nil }
        if let serial = serial ?? legacySerial, let release {
            if serial == release { return .orderedSame }
            return serial < release ? .orderedAscending : .orderedDescending
        }
        guard let current, current.hasPrefix("v"), stableVersion.hasPrefix("v") else { return nil }
        return current.compare(stableVersion, options: .numeric)
    }
}
