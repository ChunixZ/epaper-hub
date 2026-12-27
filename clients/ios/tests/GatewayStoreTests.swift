import Foundation

@MainActor
func testGatewayStore() async throws {
    let decoder = JSONDecoder()
    let data = Data("""
        {"ts":10000,"alert_banner":"","hosts":[
         {"id":1,"name":"NAS","online":false,"ts":9990}],
         "weather":{"ok":true,"city":"上海","weather_text":"晴","temp_c":0,"updated_ts":9900},
         "telemetry":{"ts":9990,"temp_c":0,"hum_pct":0,"bat_pct":0},
         "ai_usage":{"today_calls":0,"today_usd":0}}
        """.utf8)
    let sample = try decoder.decode(LANHostSnapshot.self, from: data)
    precondition(sample.weather?.temp_c == 0 && sample.weather?.updated_ts == 9900)
    precondition(sample.telemetry?.temp_c == 0 && sample.telemetry?.hum_pct == 0 && sample.telemetry?.bat_pct == 0)
    precondition(sample.ai_usage?.today_calls == 0 && sample.ai_usage?.today_usd == 0)
    precondition(sample.telemetry?.isFresh(at: Date(timeIntervalSince1970: 10000)) == true)
    precondition(sample.telemetry?.isFresh(at: Date(timeIntervalSince1970: 20000)) == false)
    precondition(sample.telemetry?.isFresh(at: Date(timeIntervalSince1970: 9980)) == false)
    let legacy = try decoder.decode(LANHostSnapshot.self, from: Data(#"{"hosts":[],"alert_banner":""}"#.utf8))
    precondition(legacy.weather == nil && legacy.telemetry == nil && legacy.ai_usage == nil)
    let undated = try decoder.decode(HomeTelemetry.self, from: Data(#"{"temp_c":0}"#.utf8))
    precondition(!undated.isFresh(at: .now))

    let suite = "epaper.redesign.tests." + UUID().uuidString
    let defaults = UserDefaults(suiteName: suite)!
    defer { defaults.removePersistentDomain(forName: suite) }
    var alerts = [String]()
    let store = GatewayStore(defaults: defaults, notify: { alerts.append($0) })
    store.selectGateway("first.test/", token: "a")
    precondition(store.baseURL == "http://first.test")
    await store.refreshSnapshot { sample }
    let received = store.receivedAt
    precondition(store.snapshot.value?.weather?.city == "上海" && alerts.count == 1)
    await store.refreshSnapshot { sample }
    precondition(alerts.count == 1, "A persistent alert must not notify twice")
    let lastSuccess = store.receivedAt
    await store.refreshSnapshot { throw URLError(.timedOut) }
    precondition(store.snapshot.failure == "网关请求超时" && store.snapshot.value?.telemetry?.temp_c == 0)
    precondition(store.receivedAt == lastSuccess && received != nil && alerts.count == 1)
    await store.refreshSnapshot { legacy }
    await store.refreshSnapshot { sample }
    precondition(alerts.count == 2, "A recovered and recurring alert must notify again")

    // Home, AI and diagnostics share a single in-flight snapshot request.
    var pending: CheckedContinuation<LANHostSnapshot, Never>?
    var calls = 0
    let first = Task {
        await store.refreshSnapshot {
            calls += 1
            return await withCheckedContinuation { pending = $0 }
        }
    }
    while pending == nil { await Task.yield() }
    var joined = false
    let second = Task {
        joined = true
        return await store.refreshSnapshot {
            calls += 1
            return legacy
        }
    }
    while !joined { await Task.yield() }
    pending?.resume(returning: sample)
    _ = await (first.value, second.value)
    precondition(calls == 1 && store.snapshot.value?.hosts.count == 1)

    // A late response from the previous gateway cannot publish data or alerts.
    pending = nil
    let old = Task {
        await store.refreshSnapshot { await withCheckedContinuation { pending = $0 } }
    }
    while pending == nil { await Task.yield() }
    store.selectGateway("second.test", token: "a")
    precondition(store.snapshot.value == nil && store.readers.value == nil && store.receivedAt == nil)
    await store.refreshSnapshot { legacy }
    pending?.resume(returning: sample)
    let ignored = await old.value
    precondition(ignored == nil && store.snapshot.value?.hosts.isEmpty == true && alerts.count == 2)

    var readerPending: CheckedContinuation<ReaderList, Never>?
    let records = ReaderList(devices: [ReaderList.Reader(id: "desk", name: "书房", fw_ver: nil,
        fw_release: nil, bat_pct: 0, last_seen: 1000)])
    let oldReaders = Task {
        await store.refreshReaders { await withCheckedContinuation { readerPending = $0 } }
    }
    while readerPending == nil { await Task.yield() }
    store.selectGateway("second.test", token: "b")
    precondition(store.snapshot.value == nil && store.snapshot.failure == nil)
    await store.refreshReaders { ReaderList(devices: []) }
    readerPending?.resume(returning: records)
    let ignoredReaders = await oldReaders.value
    precondition(ignoredReaders == nil && store.readers.value?.devices.isEmpty == true)
    await store.refreshSnapshot { throw GatewayError.httpError(401, "") }
    precondition(store.snapshot.failure == "网关鉴权失败" && store.snapshot.value == nil)

    // Exercise the real API decoder and device-token transport without network access.
    let config = URLSessionConfiguration.ephemeral
    config.protocolClasses = [GatewayStubProtocol.self]
    let session = URLSession(configuration: config)
    defer { session.invalidateAndCancel() }
    let api = GatewayAPI(session: session)
    GatewayStubProtocol.reply = { request in
        precondition(request.value(forHTTPHeaderField: "X-Device-Token") == "secret")
        if request.url?.path == "/api/v1/kiosk/snapshot" { return (200, data) }
        precondition(request.url?.path == "/api/v1/devices/xteink-x4")
        return (200, Data(#"{"devices":[{"id":"desk","name":"书房","bat_pct":0}]}"#.utf8))
    }
    let apiSnapshot = try await api.fetchHostSnapshot(baseURL: "http://gateway.test", token: "secret")
    let apiReaders = try await api.fetchReaders(baseURL: "http://gateway.test", token: "secret")
    precondition(apiSnapshot.weather?.temp_c == 0 && apiReaders.devices.first?.bat_pct == 0)
    for status in [401, 404] {
        GatewayStubProtocol.reply = { _ in (status, Data()) }
        do {
            _ = try await api.fetchReaders(baseURL: "http://gateway.test", token: "secret")
            preconditionFailure("Accepted a failed reader response")
        } catch {
            precondition(GatewayError.describe(error) == (status == 401 ? "网关鉴权失败" : "网关尚不支持 X4 查询"))
        }
    }
    precondition(StatusReportInterval.hour.rawValue == 60 && StatusReportInterval.allCases.count == 7)
    GatewayStubProtocol.reply = { request in
        precondition(request.httpMethod == "GET")
        precondition(request.url?.path == "/api/v1/devices/esp32-s3-epaper-154/reporting")
        precondition(request.value(forHTTPHeaderField: "X-Device-Token") == "secret")
        return (200, Data(#"{"interval_minutes":60,"supported":false,"applied_interval_minutes":null,"last_report":null}"#.utf8))
    }
    let initialReporting = try await api.statusReporting(baseURL: "http://gateway.test", token: "secret")
    precondition(initialReporting.interval_minutes == 60 && !initialReporting.applied)
    GatewayStubProtocol.reply = { request in
        precondition(request.httpMethod == "PUT")
        return (200, Data(#"{"interval_minutes":120,"supported":true,"applied_interval_minutes":60,"last_report":1000}"#.utf8))
    }
    let pendingReporting = try await api.statusReporting(baseURL: "http://gateway.test", token: "secret", interval: .twoHours)
    precondition(!pendingReporting.applied && pendingReporting.last_report == 1000)
    GatewayStubProtocol.reply = { _ in
        (200, Data(#"{"interval_minutes":120,"supported":true,"applied_interval_minutes":120,"last_report":2000}"#.utf8))
    }
    let appliedReporting = try await api.statusReporting(baseURL: "http://gateway.test", token: "secret")
    precondition(appliedReporting.applied)
    do {
        _ = try await api.statusReporting(baseURL: "http://gateway.test", token: "secret", interval: .off)
        preconditionFailure("Saving a different period must not be accepted")
    } catch { precondition(GatewayError.describe(error) == "网关未确认操作") }
    GatewayStubProtocol.reply = { _ in (404, Data()) }
    do {
        _ = try await api.statusReporting(baseURL: "http://gateway.test", token: "secret")
        preconditionFailure("An old gateway must require an upgrade")
    } catch { precondition(GatewayError.describe(error).contains("升级网关")) }
    // Test new Phase 4 APIs: Calendar snapshot, BatteryLifeEstimator, Read-Later, RSS, X4 Note & Power-Saving Reporting
    let calSnap = try decoder.decode(LANHostSnapshot.self, from: Data("""
        {"hosts":[],"alert_banner":"","calendar_events":[{"title":"家庭周会","date":"2026-12-27","start_time":"09:30","all_day":false,"is_today":true}]}
        """.utf8))
    precondition(calSnap.calendar_events?.first?.timeLabel == "今日 09:30")

    let batPoints = [
        TelemetryPoint(ts: 10000, temp_c: 21.0, hum_pct: 40, bat_v: 3.85, bat_pct: 50, discharge_id: 1, usb_powered: false, mode: "clock"),
        TelemetryPoint(ts: 46000, temp_c: 20.5, hum_pct: 41, bat_v: 3.78, bat_pct: 40, discharge_id: 1, usb_powered: false, mode: "clock"),
    ]
    precondition(BatteryLifeEstimator.estimate(points: batPoints) == "预计可用约 40 小时")
    let usbPoints = [TelemetryPoint(ts: 46000, temp_c: 21.0, hum_pct: 40, bat_v: 4.18, bat_pct: 95, discharge_id: nil, usb_powered: true, mode: "clock")]
    precondition(BatteryLifeEstimator.estimate(points: usbPoints) == "USB 供电中")

    GatewayStubProtocol.reply = { req in
        switch (req.httpMethod ?? "GET", req.url?.path ?? "") {
        case ("POST", "/api/v1/books/url"):
            precondition(req.value(forHTTPHeaderField: "X-Device-Token") == "secret")
            return (200, Data(#"{"ok":true,"book":{"id":"rl-1","title":"低功耗指南","size_bytes":2048,"orig_ext":".txt"}}"#.utf8))
        case ("POST", "/api/admin/rss/run"):
            return (200, Data(#"{"ok":true,"title":"每日精选 2026-12-27","articles":6}"#.utf8))
        case ("GET", "/api/admin/x4-dashboard/xteink-x4"):
            return (200, Data(#"{"config":{"weather":true,"refresh_on_open":false,"push":true,"note":"","order":[],"hidden":[]},"hosts":[]}"#.utf8))
        case ("PUT", "/api/admin/x4-dashboard/xteink-x4"):
            return (200, Data(#"{"config":{"note":"早点休息"},"hosts":[]}"#.utf8))
        case ("PUT", "/api/v1/devices/esp32-s3-epaper-154/reporting"):
            return (200, Data(#"{"interval_minutes":60,"quiet_enabled":true,"quiet_start_hour":0,"quiet_end_hour":7,"low_bat_backoff":true,"supported":true,"applied_interval_minutes":60}"#.utf8))
        default:
            return (404, Data())
        }
    }
    let savedBook = try await api.saveArticleURL(baseURL: "http://gateway.test", token: "secret", url: "https://example.test/post")
    precondition(savedBook.title == "低功耗指南")
    let rssRes = try await api.runRSSDigest(baseURL: "http://gateway.test")
    precondition(rssRes.ok && rssRes.articles == 6)
    try await api.pushX4Note(baseURL: "http://gateway.test", note: "早点休息")
    let repCfg = try await api.statusReporting(
        baseURL: "http://gateway.test", token: "secret",
        interval: .hour, quietEnabled: true, quietStartHour: 0, quietEndHour: 7, lowBatBackoff: true
    )
    precondition(repCfg.quiet_enabled == true && repCfg.quiet_end_hour == 7 && repCfg.low_bat_backoff == true)

    GatewayStubProtocol.reply = nil
    print("Shared gateway, freshness, alert and navigation isolation tests passed")
}

private final class GatewayStubProtocol: URLProtocol {
    static var reply: ((URLRequest) -> (Int, Data))?

    override class func canInit(with request: URLRequest) -> Bool { request.url?.host == "gateway.test" }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }
    override func startLoading() {
        guard let reply = Self.reply else { preconditionFailure("No gateway stub response") }
        let (status, data) = reply(request)
        let response = HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: nil, headerFields: nil)!
        client?.urlProtocol(self, didReceive: response, cacheStoragePolicy: .notAllowed)
        client?.urlProtocol(self, didLoad: data)
        client?.urlProtocolDidFinishLoading(self)
    }
    override func stopLoading() {}
}
