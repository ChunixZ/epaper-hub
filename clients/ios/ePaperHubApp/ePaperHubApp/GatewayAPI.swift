import Foundation

enum GatewayError: LocalizedError {
    case badURL
    case unconfirmed
    case unavailable(String)
    case httpError(Int, String)

    static func describe(_ error: Error) -> String {
        switch error {
        case GatewayError.httpError(401, _), GatewayError.httpError(403, _):
            return "网关鉴权失败"
        case GatewayError.httpError(let code, _):
            return "网关返回 HTTP \(code)"
        case GatewayError.unavailable(let message): return message
        case GatewayError.unconfirmed:
            return "网关未确认操作"
        case GatewayError.badURL:
            return "网关地址无效"
        case URLError.timedOut:
            return "网关请求超时"
        case is DecodingError, URLError.cannotParseResponse:
            return "网关数据格式异常"
        default:
            return "无法连接网关"
        }
    }

    var errorDescription: String? {
        switch self {
        case .unavailable(let message): return message
        case .unconfirmed: return "网关未确认操作"
        case .badURL: return "网关地址格式无效"
        case .httpError(let code, let msg): return "HTTP \(code): \(msg)"
        }
    }
}

enum AIAction: Equatable {
    case selectModel(String)
    case reset

    var title: String {
        switch self {
        case .selectModel(let model): return "切换到 " + model
        case .reset: return "开始新对话"
        }
    }

    func validateReply(_ data: Data) throws {
        struct Reply: Decodable {
            let ok: Bool
            let model: String?
        }
        let reply = try JSONDecoder().decode(Reply.self, from: data)
        guard reply.ok else { throw GatewayError.unconfirmed }
        if case .selectModel(let model) = self, model != reply.model { throw GatewayError.unconfirmed }
    }
}

final class GatewayAPI {
    private let session: URLSession
    private let ownsSession: Bool

    init(session: URLSession? = nil) {
        if let session {
            self.session = session
            self.ownsSession = false
        } else {
            let cfg = URLSessionConfiguration.default
            cfg.timeoutIntervalForRequest = 20
            cfg.timeoutIntervalForResource = 90
            self.session = URLSession(configuration: cfg)
            self.ownsSession = true
        }
    }

    deinit {
        if ownsSession { session.finishTasksAndInvalidate() }
    }

    private func adminRequest(_ url: URL, method: String = "GET") -> URLRequest {
        var req = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData)
        req.httpMethod = method
        let pw = KeychainStore.load(key: "adminPassword")
        if !pw.isEmpty { req.setValue(pw, forHTTPHeaderField: "X-Admin-Password") }
        return req
    }

    static func dictionaryLookupURL(baseURL: String, query: String, limit: Int = 20) -> URL? {
        guard var comps = URLComponents(string: baseURL + "/api/admin/dict/lookup") else { return nil }
        comps.queryItems = [
            URLQueryItem(name: "q", value: query),
            URLQueryItem(name: "limit", value: String(limit)),
        ]
        return comps.url
    }

    func fetchReaders(baseURL: String, token: String) async throws -> ReaderList {
        let (code, data) = try await forwardRaw(baseURL: baseURL, token: token,
            method: "GET", path: "/api/v1/devices/xteink-x4", contentType: "", body: nil)
        if code == 404 { throw GatewayError.unavailable("网关尚不支持 X4 查询") }
        guard code == 200 else { throw GatewayError.httpError(code, "网关错误") }
        return try JSONDecoder().decode(ReaderList.self, from: data)
    }

    func statusReporting(
        baseURL: String,
        token: String,
        interval: StatusReportInterval? = nil,
        quietEnabled: Bool? = nil,
        quietStartHour: Int? = nil,
        quietEndHour: Int? = nil,
        lowBatBackoff: Bool? = nil
    ) async throws -> StatusReportingSettings {
        let body: Data?
        if let interval {
            var payload: [String: Any] = ["interval_minutes": interval.rawValue]
            if let quietEnabled { payload["quiet_enabled"] = quietEnabled }
            if let quietStartHour { payload["quiet_start_hour"] = quietStartHour }
            if let quietEndHour { payload["quiet_end_hour"] = quietEndHour }
            if let lowBatBackoff { payload["low_bat_backoff"] = lowBatBackoff }
            body = try JSONSerialization.data(withJSONObject: payload)
        } else {
            body = nil
        }
        let (code, data) = try await forwardRaw(baseURL: baseURL, token: token,
            method: interval == nil ? "GET" : "PUT", path: "/api/v1/devices/esp32-s3-epaper-154/reporting",
            contentType: "application/json", body: body)
        if code == 404 { throw GatewayError.unavailable("网关尚不支持微雪定时上报，请升级网关") }
        guard code == 200 else { throw GatewayError.httpError(code, "网关错误") }
        let result = try JSONDecoder().decode(StatusReportingSettings.self, from: data)
        guard StatusReportInterval(rawValue: result.interval_minutes) != nil else { throw GatewayError.unconfirmed }
        if let interval, result.interval_minutes != interval.rawValue { throw GatewayError.unconfirmed }
        return result
    }

    func saveArticleURL(baseURL: String, token: String, url articleURL: String, title: String? = nil) async throws -> GatewayBook {
        var payload: [String: Any] = ["url": articleURL.trimmingCharacters(in: .whitespacesAndNewlines)]
        if let t = title?.trimmingCharacters(in: .whitespacesAndNewlines), !t.isEmpty {
            payload["title"] = t
        }
        let body = try JSONSerialization.data(withJSONObject: payload)
        let (code, data) = try await forwardRaw(
            baseURL: baseURL, token: token,
            method: "POST", path: "/api/v1/books/url",
            contentType: "application/json", body: body
        )
        guard (200...299).contains(code) else {
            let msg = String(data: data, encoding: .utf8) ?? "网关错误"
            throw GatewayError.httpError(code, msg)
        }
        return try GatewayBook.confirmedUpload(data)
    }

    func runRSSDigest(baseURL: String) async throws -> RSSRunResponse {
        guard let url = URL(string: baseURL + "/api/admin/rss/run") else { throw GatewayError.badURL }
        let (data, resp) = try await session.data(for: adminRequest(url, method: "POST"))
        try validate(resp, data)
        return try JSONDecoder().decode(RSSRunResponse.self, from: data)
    }

    func fetchNotificationSummary(baseURL: String) async throws -> NotificationSummary {
        guard let url = URL(string: baseURL + "/api/admin/notifications") else { throw GatewayError.badURL }
        let (data, resp) = try await session.data(for: adminRequest(url))
        try validate(resp, data)
        return try JSONDecoder().decode(NotificationSummary.self, from: data)
    }

    func pushX4Note(baseURL: String, readerID: String = "xteink-x4", note: String) async throws {
        let trimmed = note.trimmingCharacters(in: .whitespacesAndNewlines)
        guard trimmed.count <= 32 else { throw GatewayError.unavailable("X4 便签最多 32 个字") }
        let encoded = readerID.addingPercentEncoding(withAllowedCharacters: .urlPathAllowed) ?? readerID
        guard let url = URL(string: baseURL + "/api/admin/x4-dashboard/" + encoded) else { throw GatewayError.badURL }
        let (getData, getResp) = try await session.data(for: adminRequest(url, method: "GET"))
        try validate(getResp, getData)
        guard let root = try JSONSerialization.jsonObject(with: getData) as? [String: Any],
              var cfg = root["config"] as? [String: Any] else {
            throw GatewayError.unconfirmed
        }
        cfg["note"] = trimmed
        var putReq = adminRequest(url, method: "PUT")
        putReq.setValue("application/json", forHTTPHeaderField: "Content-Type")
        putReq.httpBody = try JSONSerialization.data(withJSONObject: cfg)
        let (putData, putResp) = try await session.data(for: putReq)
        try validate(putResp, putData)
    }

    func forwardRaw(baseURL: String, token: String, method: String, path: String, contentType: String, body: Data?) async throws -> (Int, Data) {
        let full = baseURL + (path.hasPrefix("/") ? path : "/" + path)
        guard let url = URL(string: full) else { throw GatewayError.badURL }
        var req = URLRequest(url: url)
        req.httpMethod = method.isEmpty ? "GET" : method
        if !token.isEmpty { req.setValue(token, forHTTPHeaderField: "X-Device-Token") }
        if !contentType.isEmpty { req.setValue(contentType, forHTTPHeaderField: "Content-Type") }
        if let body = body, !body.isEmpty { req.httpBody = body }
        let (data, resp) = try await session.data(for: req)
        let code = (resp as? HTTPURLResponse)?.statusCode ?? 500
        return (code, data)
    }

    func fetchHostSnapshot(baseURL: String, token: String) async throws -> LANHostSnapshot {
        guard let url = URL(string: baseURL + "/api/v1/kiosk/snapshot") else { throw GatewayError.badURL }
        var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData)
        if !token.isEmpty { request.setValue(token, forHTTPHeaderField: "X-Device-Token") }
        let (data, response) = try await session.data(for: request)
        try validate(response, data)
        return try JSONDecoder().decode(LANHostSnapshot.self, from: data)
    }

    func fetchMijiaDevices(baseURL: String) async throws -> [MijiaDeviceItem] {
        guard let url = URL(string: baseURL + "/api/admin/mijia") else { throw GatewayError.badURL }
        let (data, resp) = try await session.data(for: adminRequest(url))
        try validate(resp, data)
        let parsed = try JSONDecoder().decode(MijiaResponse.self, from: data)
        return parsed.devices ?? []
    }

    func controlMijia(baseURL: String, did: String, power: Bool? = nil, brightness: Int? = nil, colorTemp: Int? = nil) async throws {
        guard let url = URL(string: baseURL + "/api/admin/mijia/control") else { throw GatewayError.badURL }
        var payload: [String: Any] = ["did": did]
        if let p = power { payload["power"] = p }
        if let b = brightness { payload["brightness"] = b }
        if let c = colorTemp { payload["color_temp"] = c }
        var req = adminRequest(url, method: "POST")
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.httpBody = try JSONSerialization.data(withJSONObject: payload)
        let (data, resp) = try await session.data(for: req)
        try validate(resp, data)
        if let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
           let ok = obj["ok"] as? Bool, !ok {
            let err = (obj["error"] as? String) ?? "设备未响应"
            throw GatewayError.unavailable(err)
        }
    }

    func lookupDictionary(baseURL: String, query: String) async throws -> DictLookupResponse {
        guard let url = Self.dictionaryLookupURL(baseURL: baseURL, query: query, limit: 20) else { throw GatewayError.badURL }
        let (data, resp) = try await session.data(for: adminRequest(url))
        try validate(resp, data)
        return try JSONDecoder().decode(DictLookupResponse.self, from: data)
    }

    func addWordToVocab(baseURL: String, entry: DictEntry, deck: String = "oxford") async throws {
        guard let url = URL(string: baseURL + "/api/admin/vocab/add") else { throw GatewayError.badURL }
        let payload: [String: Any] = [
            "word": entry.word,
            "phonetic": entry.phonetic ?? "",
            "meaning": entry.translation ?? entry.definition ?? "",
            "deck": deck,
        ]
        var req = adminRequest(url, method: "POST")
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.httpBody = try JSONSerialization.data(withJSONObject: payload)
        let (data, resp) = try await session.data(for: req)
        try validate(resp, data)
    }

    func uploadPhotoBackup(baseURL: String, pngData: Data, filename: String = "iphone_push.png") async throws {
        guard let url = URL(string: baseURL + "/api/admin/photos/upload") else { throw GatewayError.badURL }
        let boundary = "Boundary-\(UUID().uuidString)"
        var req = adminRequest(url, method: "POST")
        req.setValue("multipart/form-data; boundary=\(boundary)", forHTTPHeaderField: "Content-Type")
        var body = Data()
        body.append("--\(boundary)\r\n".data(using: .utf8)!)
        body.append("Content-Disposition: form-data; name=\"file\"; filename=\"\(filename)\"\r\n".data(using: .utf8)!)
        body.append("Content-Type: image/png\r\n\r\n".data(using: .utf8)!)
        body.append(pngData)
        body.append("\r\n--\(boundary)--\r\n".data(using: .utf8)!)
        req.httpBody = body
        let (data, resp) = try await session.data(for: req)
        try validate(resp, data)
    }

    func fetchTelemetryHistory(baseURL: String, hours: Int) async throws -> TelemetryHistoryResponse {
        guard let url = URL(string: baseURL + "/api/admin/telemetry/history?hours=\(hours)") else { throw GatewayError.badURL }
        let (data, resp) = try await session.data(for: adminRequest(url))
        try validate(resp, data)
        let history = try JSONDecoder().decode(TelemetryHistoryResponse.self, from: data)
        guard history.hours == hours else { throw URLError(.cannotParseResponse) }
        return history
    }

    func fetchVoiceHistory(baseURL: String, limit: Int = 20) async throws -> [VoiceHistoryItem] {
        guard let url = URL(string: baseURL + "/api/admin/voice/history?limit=\(limit)") else { throw GatewayError.badURL }
        let (data, resp) = try await session.data(for: adminRequest(url))
        try validate(resp, data)
        return try JSONDecoder().decode(VoiceHistoryResponse.self, from: data).items ?? []
    }

    func askAIText(baseURL: String, text: String, model: String? = nil) async throws -> VoiceAskTextResponse {
        guard let url = URL(string: baseURL + "/api/admin/voice/ask_text") else { throw GatewayError.badURL }
        var req = adminRequest(url, method: "POST")
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        var body: [String: Any] = ["text": text]
        if let m = model, !m.isEmpty { body["model"] = m }
        req.httpBody = try JSONSerialization.data(withJSONObject: body)
        let (data, resp) = try await session.data(for: req)
        try validate(resp, data)
        return try JSONDecoder().decode(VoiceAskTextResponse.self, from: data)
    }

    func performAIAction(_ action: AIAction, baseURL: String) async throws {
        let path = action == .reset ? "/api/admin/voice/reset" : "/api/admin/ai/model"
        guard let url = URL(string: baseURL + path) else { throw GatewayError.badURL }
        var req = adminRequest(url, method: action == .reset ? "POST" : "PUT")
        if case .selectModel(let model) = action {
            req.setValue("application/json", forHTTPHeaderField: "Content-Type")
            req.httpBody = try JSONEncoder().encode(["model": model])
        }
        let (data, response) = try await session.data(for: req)
        try validate(response, data)
        try action.validateReply(data)
    }

    func fetchAIOverview(baseURL: String, days: Int = 7) async throws -> AIOverviewResponse {
        guard let url = URL(string: baseURL + "/api/admin/ai/overview?days=\(days)") else { throw GatewayError.badURL }
        let (data, resp) = try await session.data(for: adminRequest(url))
        try validate(resp, data)
        return try JSONDecoder().decode(AIOverviewResponse.self, from: data)
    }

    func fetchAvailableAIModels(baseURL: String) async throws -> [String] {
        guard let url = URL(string: baseURL + "/api/admin/ai/models") else { throw GatewayError.badURL }
        var req = adminRequest(url, method: "POST")
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.httpBody = Data("{}".utf8)
        let (data, resp) = try await session.data(for: req)
        try validate(resp, data)
        if let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
           let list = obj["models"] as? [String] {
            return list
        }
        return []
    }

    func fetchDailyCalendar(baseURL: String) async throws -> DailyCalendarInfo {
        guard let url = URL(string: baseURL + "/api/admin/daily/calendar") else { throw GatewayError.badURL }
        let (data, resp) = try await session.data(for: adminRequest(url))
        try validate(resp, data)
        return try JSONDecoder().decode(DailyCalendarInfo.self, from: data)
    }

    func toggleDailyCalendar(baseURL: String, enabled: Bool) async throws {
        guard let url = URL(string: baseURL + "/api/admin/daily/calendar/toggle") else { throw GatewayError.badURL }
        var req = adminRequest(url, method: "PUT")
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.httpBody = try JSONSerialization.data(withJSONObject: ["enabled": enabled])
        let (data, resp) = try await session.data(for: req)
        try validate(resp, data)
    }

    func regenerateDailyCalendar(baseURL: String) async throws -> DailyCalendarInfo {
        guard let url = URL(string: baseURL + "/api/admin/daily/calendar/generate") else { throw GatewayError.badURL }
        let (data, resp) = try await session.data(for: adminRequest(url, method: "POST"))
        try validate(resp, data)
        return try JSONDecoder().decode(DailyCalendarInfo.self, from: data)
    }

    func downloadDailyCalendarEpimg(baseURL: String, token: String) async throws -> Data {
        guard let url = URL(string: baseURL + "/api/v1/daily/calendar.epimg") else { throw GatewayError.badURL }
        var req = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData)
        if !token.isEmpty { req.setValue(token, forHTTPHeaderField: "X-Device-Token") }
        let (data, resp) = try await session.data(for: req)
        try validate(resp, data)
        return data
    }

    func downloadMorningBriefEpimg(baseURL: String, token: String) async throws -> Data {
        // Trigger fresh generation first, surfacing authentication errors instead of serving stale data silently.
        if let genURL = URL(string: baseURL + "/api/admin/daily/brief") {
            let (genData, genResp) = try await session.data(for: adminRequest(genURL))
            try validate(genResp, genData)
        }
        guard let url = URL(string: baseURL + "/api/v1/daily/brief.epimg") else { throw GatewayError.badURL }
        var req = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData)
        if !token.isEmpty { req.setValue(token, forHTTPHeaderField: "X-Device-Token") }
        let (data, resp) = try await session.data(for: req)
        try validate(resp, data)
        return data
    }

    func fetchBooks(baseURL: String) async throws -> [GatewayBook] {
        struct Library: Decodable { let books: [GatewayBook] }
        guard let url = URL(string: baseURL + "/api/admin/books") else { throw GatewayError.badURL }
        let (data, response) = try await session.data(for: adminRequest(url))
        try validate(response, data)
        return try JSONDecoder().decode(Library.self, from: data).books
    }

    func uploadEBook(baseURL: String, filename: String, data fileData: Data,
                     progress: @escaping @MainActor @Sendable (Double) -> Void) async throws -> GatewayBook {
        guard let url = URL(string: baseURL + "/api/admin/books/upload") else { throw GatewayError.badURL }
        let safeName = filename.components(separatedBy: CharacterSet(charactersIn: "\r\n\\\"")).joined(separator: "_")
        let boundary = "Boundary-\(UUID().uuidString)"
        let tmpURL = FileManager.default.temporaryDirectory.appendingPathComponent("upload-\(UUID().uuidString).tmp")
        defer { try? FileManager.default.removeItem(at: tmpURL) }
        FileManager.default.createFile(atPath: tmpURL.path, contents: nil)
        let handle = try FileHandle(forWritingTo: tmpURL)
        do {
            try handle.write(contentsOf: Data("--\(boundary)\r\n".utf8))
            try handle.write(contentsOf: Data("Content-Disposition: form-data; name=\"file\"; filename=\"\(safeName)\"\r\n".utf8))
            try handle.write(contentsOf: Data("Content-Type: application/octet-stream\r\n\r\n".utf8))
            try handle.write(contentsOf: fileData)
            try handle.write(contentsOf: Data("\r\n--\(boundary)--\r\n".utf8))
            try handle.close()
        } catch {
            try? handle.close()
            throw error
        }

        var req = adminRequest(url, method: "POST")
        req.setValue("multipart/form-data; boundary=\(boundary)", forHTTPHeaderField: "Content-Type")
        let (data, response) = try await session.upload(for: req, fromFile: tmpURL, delegate: BookUploadDelegate(progress))
        try validate(response, data)
        return try GatewayBook.confirmedUpload(data)
    }

    private func validate(_ resp: URLResponse, _ data: Data) throws {
        let code = (resp as? HTTPURLResponse)?.statusCode ?? 500
        if !(200...299).contains(code) {
            let text = String(data: data, encoding: .utf8) ?? ""
            throw GatewayError.httpError(code, text)
        }
    }
}

private final class BookUploadDelegate: NSObject, URLSessionTaskDelegate {
    let report: @MainActor @Sendable (Double) -> Void

    init(_ report: @escaping @MainActor @Sendable (Double) -> Void) {
        self.report = report
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, didSendBodyData bytesSent: Int64,
                    totalBytesSent: Int64, totalBytesExpectedToSend: Int64) {
        guard totalBytesExpectedToSend > 0 else { return }
        let fraction = min(1, Double(totalBytesSent) / Double(totalBytesExpectedToSend))
        Task { @MainActor in report(fraction) }
    }
}
