import Foundation

enum GatewayError: LocalizedError {
    case badURL
    case httpError(Int, String)

    var errorDescription: String? {
        switch self {
        case .badURL: return "网关地址格式无效"
        case .httpError(let code, let msg): return "HTTP \(code): \(msg)"
        }
    }
}

final class GatewayAPI {
    private let session: URLSession

    init() {
        let cfg = URLSessionConfiguration.default
        cfg.timeoutIntervalForRequest = 20
        cfg.timeoutIntervalForResource = 90
        self.session = URLSession(configuration: cfg)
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

    func checkHealth(baseURL: String) async -> (Bool, Int) {
        let t0 = Date()
        guard let url = URL(string: baseURL + "/api/v1/health") else { return (false, 0) }
        do {
            let (_, resp) = try await session.data(from: url)
            let ms = Int(Date().timeIntervalSince(t0) * 1000)
            let ok = (resp as? HTTPURLResponse)?.statusCode == 200
            return (ok, ms)
        } catch {
            return (false, 0)
        }
    }

    func fetchMijiaDevices(baseURL: String) async throws -> [MijiaDeviceItem] {
        guard let url = URL(string: baseURL + "/api/admin/mijia") else { throw GatewayError.badURL }
        let (data, resp) = try await session.data(from: url)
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
        var req = URLRequest(url: url)
        req.httpMethod = "POST"
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.httpBody = try JSONSerialization.data(withJSONObject: payload)
        let (data, resp) = try await session.data(for: req)
        try validate(resp, data)
        if let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
           let ok = obj["ok"] as? Bool, !ok {
            let err = (obj["error"] as? String) ?? "设备未响应"
            throw GatewayError.httpError(200, err)
        }
    }

    func lookupDictionary(baseURL: String, query: String) async throws -> DictLookupResponse {
        let q = query.addingPercentEncoding(withAllowedCharacters: .urlQueryAllowed) ?? query
        guard let url = URL(string: baseURL + "/api/admin/dict/lookup?q=\(q)&limit=20") else { throw GatewayError.badURL }
        let (data, resp) = try await session.data(from: url)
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
        var req = URLRequest(url: url)
        req.httpMethod = "POST"
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.httpBody = try JSONSerialization.data(withJSONObject: payload)
        let (data, resp) = try await session.data(for: req)
        try validate(resp, data)
    }

    func uploadPhotoBackup(baseURL: String, pngData: Data, filename: String = "iphone_push.png") async throws {
        guard let url = URL(string: baseURL + "/api/admin/photos/upload") else { throw GatewayError.badURL }
        let boundary = "Boundary-\(UUID().uuidString)"
        var req = URLRequest(url: url)
        req.httpMethod = "POST"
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
        let (data, resp) = try await session.data(from: url)
        try validate(resp, data)
        return try JSONDecoder().decode(TelemetryHistoryResponse.self, from: data)
    }

    func fetchVoiceHistory(baseURL: String, limit: Int = 20) async throws -> [VoiceHistoryItem] {
        guard let url = URL(string: baseURL + "/api/admin/voice/history?limit=\(limit)") else { throw GatewayError.badURL }
        let (data, resp) = try await session.data(from: url)
        try validate(resp, data)
        return try JSONDecoder().decode(VoiceHistoryResponse.self, from: data).items ?? []
    }

    func askAIText(baseURL: String, text: String, model: String? = nil) async throws -> VoiceAskTextResponse {
        guard let url = URL(string: baseURL + "/api/admin/voice/ask_text") else { throw GatewayError.badURL }
        var req = URLRequest(url: url)
        req.httpMethod = "POST"
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        var body: [String: Any] = ["text": text]
        if let m = model, !m.isEmpty { body["model"] = m }
        req.httpBody = try JSONSerialization.data(withJSONObject: body)
        let (data, resp) = try await session.data(for: req)
        try validate(resp, data)
        return try JSONDecoder().decode(VoiceAskTextResponse.self, from: data)
    }

    func resetAIConversation(baseURL: String) async throws {
        guard let url = URL(string: baseURL + "/api/admin/voice/reset") else { throw GatewayError.badURL }
        var req = URLRequest(url: url)
        req.httpMethod = "POST"
        let (data, resp) = try await session.data(for: req)
        try validate(resp, data)
    }

    func fetchAIOverview(baseURL: String, days: Int = 7) async throws -> AIOverviewResponse {
        guard let url = URL(string: baseURL + "/api/admin/ai/overview?days=\(days)") else { throw GatewayError.badURL }
        let (data, resp) = try await session.data(from: url)
        try validate(resp, data)
        return try JSONDecoder().decode(AIOverviewResponse.self, from: data)
    }

    func fetchAvailableAIModels(baseURL: String) async throws -> [String] {
        guard let url = URL(string: baseURL + "/api/admin/ai/models") else { throw GatewayError.badURL }
        var req = URLRequest(url: url)
        req.httpMethod = "POST"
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

    func setActiveAIModel(baseURL: String, model: String) async throws {
        guard let url = URL(string: baseURL + "/api/admin/ai/model") else { throw GatewayError.badURL }
        var req = URLRequest(url: url)
        req.httpMethod = "PUT"
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.httpBody = try JSONSerialization.data(withJSONObject: ["model": model])
        let (data, resp) = try await session.data(for: req)
        try validate(resp, data)
    }

    func fetchDailyCalendar(baseURL: String) async throws -> DailyCalendarInfo {
        guard let url = URL(string: baseURL + "/api/admin/daily/calendar") else { throw GatewayError.badURL }
        let (data, resp) = try await session.data(from: url)
        try validate(resp, data)
        return try JSONDecoder().decode(DailyCalendarInfo.self, from: data)
    }

    func toggleDailyCalendar(baseURL: String, enabled: Bool) async throws {
        guard let url = URL(string: baseURL + "/api/admin/daily/calendar/toggle") else { throw GatewayError.badURL }
        var req = URLRequest(url: url)
        req.httpMethod = "PUT"
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.httpBody = try JSONSerialization.data(withJSONObject: ["enabled": enabled])
        let (data, resp) = try await session.data(for: req)
        try validate(resp, data)
    }

    func regenerateDailyCalendar(baseURL: String) async throws -> DailyCalendarInfo {
        guard let url = URL(string: baseURL + "/api/admin/daily/calendar/generate") else { throw GatewayError.badURL }
        var req = URLRequest(url: url)
        req.httpMethod = "POST"
        let (data, resp) = try await session.data(for: req)
        try validate(resp, data)
        return try JSONDecoder().decode(DailyCalendarInfo.self, from: data)
    }

    func downloadDailyCalendarEpimg(baseURL: String, token: String) async throws -> Data {
        guard let url = URL(string: baseURL + "/api/v1/daily/calendar.epimg") else { throw GatewayError.badURL }
        var req = URLRequest(url: url)
        if !token.isEmpty { req.setValue(token, forHTTPHeaderField: "X-Device-Token") }
        let (data, resp) = try await session.data(for: req)
        try validate(resp, data)
        return data
    }

    func downloadMorningBriefEpimg(baseURL: String, token: String) async throws -> Data {
        // Trigger fresh generation first, then download 5000B 1-bit epimg
        if let genURL = URL(string: baseURL + "/api/admin/daily/brief") {
            _ = try? await session.data(from: genURL)
        }
        guard let url = URL(string: baseURL + "/api/v1/daily/brief.epimg") else { throw GatewayError.badURL }
        var req = URLRequest(url: url)
        if !token.isEmpty { req.setValue(token, forHTTPHeaderField: "X-Device-Token") }
        let (data, resp) = try await session.data(for: req)
        try validate(resp, data)
        return data
    }

    func uploadEBook(baseURL: String, filename: String, data fileData: Data) async throws {
        guard let url = URL(string: baseURL + "/api/admin/books/upload") else { throw GatewayError.badURL }
        let boundary = "Boundary-\(UUID().uuidString)"
        var body = Data()
        body.append("--\(boundary)\r\n".data(using: .utf8)!)
        body.append("Content-Disposition: form-data; name=\"file\"; filename=\"\(filename)\"\r\n".data(using: .utf8)!)
        body.append("Content-Type: application/octet-stream\r\n\r\n".data(using: .utf8)!)
        body.append(fileData)
        body.append("\r\n--\(boundary)--\r\n".data(using: .utf8)!)

        var req = URLRequest(url: url)
        req.httpMethod = "POST"
        req.setValue("multipart/form-data; boundary=\(boundary)", forHTTPHeaderField: "Content-Type")
        req.httpBody = body
        let (respData, resp) = try await session.data(for: req)
        try validate(resp, respData)
    }

    private func validate(_ resp: URLResponse, _ data: Data) throws {
        let code = (resp as? HTTPURLResponse)?.statusCode ?? 500
        if !(200...299).contains(code) {
            let text = String(data: data, encoding: .utf8) ?? ""
            throw GatewayError.httpError(code, text)
        }
    }
}
