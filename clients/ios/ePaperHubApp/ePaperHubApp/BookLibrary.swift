import Combine
import Foundation

struct GatewayBook: Decodable, Identifiable {
    let id: String
    let title: String
    let orig_ext: String?
    let chapters: Int?
    let size_bytes: Int64?

    var details: String {
        var parts = [String]()
        if let orig_ext, !orig_ext.isEmpty { parts.append(orig_ext) }
        if let chapters, chapters > 0 { parts.append("\(chapters) 章") }
        if let size_bytes, size_bytes >= 0 {
            parts.append("正文 " + ByteCountFormatter.string(fromByteCount: size_bytes, countStyle: .file))
        }
        return parts.joined(separator: " · ")
    }

    static func confirmedUpload(_ data: Data) throws -> Self {
        struct Reply: Decodable {
            let ok: Bool
            let book: GatewayBook?
        }
        let reply = try JSONDecoder().decode(Reply.self, from: data)
        guard reply.ok, let book = reply.book, !book.id.isEmpty else { throw GatewayError.unconfirmed }
        return book
    }
}

// A resource-sync acknowledgement covers the batch, never an individual file.
struct ResourceSync {
    let gateway: String
    let device: UUID
    let started: ContinuousClock.Instant
    var phase: Phase = .sent

    enum Phase: Equatable {
        case sent, received, applied, failed(String)
        var pending: Bool { self == .sent || self == .received }
        var message: String {
            switch self {
            case .sent: return "已发送同步请求，等待微雪确认"
            case .received: return "微雪已收到请求，等待同步结果"
            case .applied: return "微雪已确认资源同步完成，请在设备书架核对书目"
            case .failed(let reason): return reason
            }
        }
    }

    func matches(gateway: String, device: UUID?, after upload: ContinuousClock.Instant?) -> Bool {
        self.gateway == gateway && (device == nil || self.device == device) && (upload.map { started >= $0 } ?? true)
    }
}

struct ReadingPosition: Equatable {
    let id: String
    let percent: Int

    // One percentage byte, then the gateway book ID in UTF-8. Empty means no book open.
    init?(_ payload: Data) {
        guard let value = payload.first, value <= 100, (2...64).contains(payload.count),
              let id = String(data: payload.dropFirst(), encoding: .utf8), !id.contains("\0") else { return nil }
        self.id = id
        percent = Int(value)
    }
}

@MainActor
final class BookLibrary: ObservableObject {
    @Published private(set) var books = [GatewayBook]()
    @Published private(set) var loading = false
    @Published private(set) var failure: String?
    @Published private(set) var uploadFailure: String?
    @Published private(set) var uploaded: GatewayBook?
    @Published private(set) var uploadedAt: ContinuousClock.Instant?
    @Published private(set) var sending = false
    @Published private(set) var progress: Double?
    private var activeGateway: String?
    private var revision = 0
    private var transfer = 0

    func selectGateway(_ gateway: String) {
        guard gateway != activeGateway else { return }
        activeGateway = gateway
        revision += 1
        transfer += 1
        books = []
        loading = false
        failure = nil
        uploadFailure = nil
        uploaded = nil
        uploadedAt = nil
        sending = false
        progress = nil
    }

    func refresh(_ fetch: () async throws -> [GatewayBook]) async {
        revision += 1
        let request = revision
        loading = true
        defer { if request == revision { loading = false } }
        do {
            let result = try await fetch()
            guard request == revision, !Task.isCancelled else { return }
            books = result
            failure = nil
        } catch {
            guard request == revision, !Task.isCancelled else { return }
            failure = GatewayError.describe(error)
        }
    }

    func importFile(_ result: Result<[URL], Error>, api: GatewayAPI, gateway: String) async {
        guard !sending else { return }
        guard case .success(let files) = result, let file = files.first else {
            if case .failure(let error) = result, (error as? CocoaError)?.code != .userCancelled {
                uploadFailure = "无法打开所选文件"
            }
            return
        }
        guard ["txt", "epub", "md", "markdown"].contains(file.pathExtension.lowercased()) else {
            uploadFailure = "请选择 TXT、Markdown 或 EPUB 文件"
            return
        }
        sending = true
        transfer += 1
        let ticket = transfer
        uploadFailure = nil
        progress = nil
        defer { if ticket == transfer { sending = false } }
        do {
            let data = try await Task.detached(priority: .userInitiated) {
                let scoped = file.startAccessingSecurityScopedResource()
                defer { if scoped { file.stopAccessingSecurityScopedResource() } }
                return try Data(contentsOf: file, options: .mappedIfSafe)
            }.value
            guard ticket == transfer else { return }
            guard !data.isEmpty else { throw GatewayError.unavailable("电子书文件为空") }
            progress = 0
            let book = try await api.uploadEBook(baseURL: gateway, filename: file.lastPathComponent, data: data) { [weak self] fraction in
                guard let self, self.transfer == ticket, self.sending else { return }
                self.progress = max(self.progress ?? 0, fraction)
            }
            guard ticket == transfer else { return }
            uploaded = book
            uploadedAt = .now
            books.removeAll { $0.id == book.id }
            books.insert(book, at: 0)
            sending = false
            await refresh { try await api.fetchBooks(baseURL: gateway) }
        } catch {
            guard ticket == transfer else { return }
            if error is CocoaError { uploadFailure = "无法读取文件，请检查文件权限" }
            else if case GatewayError.httpError(400, _) = error { uploadFailure = "网关转换失败，请检查电子书格式" }
            else { uploadFailure = GatewayError.describe(error) }
        }
    }
}
