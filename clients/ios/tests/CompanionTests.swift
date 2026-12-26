import Foundation

func testWidget() throws {
    let decoder = JSONDecoder()
    var readings = WidgetReadings()
    precondition(readings.temperatureText == "—" && readings.humidityText == "—" && readings.batteryText == "—")
    precondition(readings.sampleLabel(live: false).contains("离线"))
    let first = Data("""
        {"ts":1000,"telemetry":{"ts":10,"temp_c":0,"hum_pct":0,"bat_pct":0},
         "weather":{"ok":true,"temp_c":0},"hosts":[{"online":false,"name":"NAS","ts":8}]}
        """.utf8)
    readings.update(try decoder.decode(WidgetSnapshot.self, from: first))
    precondition(readings.temperatureText == "0.0°" && readings.humidityText == "0%" && readings.batteryText == "0%")
    precondition(readings.host == "NAS 离线" && readings.hostTime == 8 && readings.weather == "0°")
    let cached = try JSONEncoder().encode(readings)
    readings = try decoder.decode(WidgetReadings.self, from: cached)
    let partial = Data(#"{"ts":1020,"telemetry":{"ts":20,"temp_c":12,"hum_pct":null}}"#.utf8)
    readings.update(try decoder.decode(WidgetSnapshot.self, from: partial))
    precondition(readings.hasCachedTelemetry && readings.hasCachedWeather)
    precondition(readings.temperature?.ts == 20 && readings.humidity?.ts == 10 && readings.battery?.ts == 10)
    precondition(readings.sampleLabel(live: true).contains("最早"))
    readings.update(try decoder.decode(WidgetSnapshot.self, from: Data(#"{"ts":2000,"telemetry":{"temp_c":5}}"#.utf8)))
    precondition(readings.sampleLabel(live: true).contains("时间未知"))

    let defaultURL = "http://example.test:8080"
    let a = WidgetGateway(" Example.test:8080/ ", fallback: defaultURL)!
    let b = WidgetGateway("https://second.example.test", fallback: defaultURL)!
    precondition(a.address == defaultURL && WidgetGateway(nil, fallback: defaultURL) == a)
    for invalid in ["ftp://server", "https://user:pass@example.test", "http://host:99999", "http://a/path", "https://host?token=abc"] {
        precondition(WidgetGateway(invalid, fallback: defaultURL) == nil)
    }
    precondition(a.resolve(a.bind("17")) == "17" && b.resolve(a.bind("17")) == nil)
    precondition(a.resolveLamp("legacy", fallback: defaultURL) == "legacy")
    precondition(b.resolveLamp("legacy", fallback: defaultURL) == nil)
    precondition(b.resolveLamp(a.bind("desk"), fallback: defaultURL) == nil)
    precondition(Set([a.cacheKey(reader: nil, host: nil), a.cacheKey(reader: "desk", host: nil),
                      a.cacheKey(reader: nil, host: "1"), b.cacheKey(reader: nil, host: "1")]).count == 4)
    let snapshot = try decoder.decode(WidgetSnapshot.self, from: Data("""
        {"ts":1010,"telemetry":{"bat_pct":87},"alert_banner":"NAS 离线","hosts":[
          {"id":1,"name":"NAS","online":false},{"id":2,"name":"Mac","online":true,"host_type":"ping","ping_ms":2.5}]}
        """.utf8))
    readings.update(snapshot, hostID: "2")
    precondition(readings.host == "Mac 2.5 ms" && readings.banner == nil)
    readings.update(snapshot, hostID: "3")
    precondition(readings.host == "所选主机不可用")
    let readers = try decoder.decode(WidgetReaders.self, from: Data("""
        {"devices":[{"id":"x4","name":"A","last_seen":900,"bat_pct":78,"fw_ver":""},
                    {"id":"desk","name":"B","last_seen":901,"bat_pct":0,"fw_ver":"","fw_release":7}]}
        """.utf8))
    readings.updateReader(readers, id: "desk")
    precondition(readings.readerName == "B" && readings.readerVersion == "r7" && readings.batteryText == "0%")
    precondition(readings.temperature == nil && readings.readerLastSeen == 901)
    readings.updateReader(readers, id: "missing")
    precondition(readings.battery == nil && readings.readerName == "所选 X4 不可用")

    // Verify BLEProxyPolicy strictly allows only normalized /api/v1/* GET/POST paths.
    precondition(BLEProxyPolicy.validatedPath(method: "GET", path: "/api/v1/health") == "/api/v1/health")
    precondition(BLEProxyPolicy.validatedPath(method: "POST", path: "/api/v1/telemetry?device_id=esp") == "/api/v1/telemetry?device_id=esp")
    for (m, p) in [
        ("GET", "/api/admin/overview"),
        ("POST", "/api/admin/mijia/control"),
        ("DELETE", "/api/v1/health"),
        ("GET", "/api/v1/../admin/overview"),
        ("GET", "/api/v1/%2e%2e/admin/overview"),
        ("GET", "//evil.example/api/v1/health"),
        ("GET", "http://evil.example/api/v1/health"),
        ("GET", "/api/v1/"),
    ] {
        precondition(BLEProxyPolicy.validatedPath(method: m, path: p) == nil)
    }

    // Verify WiFiQRFormatter escapes special characters per Wi-Fi QR spec.
    precondition(WiFiQRFormatter.payload(ssid: "My;Home:WiFi", password: "a\\b,c\"d;e") == #"WIFI:T:WPA;S:My\;Home\:WiFi;P:a\\b\,c\"d\;e;;"#)
    precondition(WiFiQRFormatter.payload(ssid: "Guest", password: "") == "WIFI:T:nopass;S:Guest;;")

    // Verify dictionary lookup URL encodes '+', '&', and '=' cleanly.
    let dictURL = GatewayAPI.dictionaryLookupURL(baseURL: "http://example.test:8080", query: "C++ & A=B")!
    let queryItems = URLComponents(url: dictURL, resolvingAgainstBaseURL: false)?.queryItems
    precondition(queryItems?.first(where: { $0.name == "q" })?.value == "C++ & A=B")

    // Verify widget staleness detection (>2h old or >5m in the future).
    var staleCheck = WidgetReadings()
    staleCheck.update(try decoder.decode(WidgetSnapshot.self, from: Data(#"{"ts":10000,"telemetry":{"ts":1000,"temp_c":22}}"#.utf8)))
    precondition(staleCheck.hasStaleTelemetry(now: 10000))
    precondition(staleCheck.sampleLabel(live: true, now: 10000).hasPrefix("较旧"))
    precondition(!staleCheck.hasStaleTelemetry(now: 2000))
    precondition(staleCheck.hasStaleTelemetry(now: 500)) // future reading (>300s ahead)

    let other = LampList.Device(did: "other", name: "desk", online: true, controllable: true, on: true)
    let lamp = LampList.Device(did: "desk", name: "台灯", online: true, controllable: true, on: false)
    for order in [[other, lamp], [lamp, other]] {
        let list = LampList(logged_in: true, devices: order)
        let command = list.toggleCommand(for: "desk")
        precondition(command?.did == "desk" && command?.power == true)
        precondition(list.toggleCommand(for: "") == nil && list.toggleCommand(for: "missing") == nil)
    }
    for device in [
        LampList.Device(did: "desk", name: "台灯", online: false, controllable: true, on: false),
        LampList.Device(did: "desk", name: "台灯", online: true, controllable: false, on: false),
        LampList.Device(did: "desk", name: "台灯", online: true, controllable: true, on: nil)
    ] {
        precondition(LampList(logged_in: true, devices: [device, other]).toggleCommand(for: "desk") == nil)
    }
    precondition(LampList(logged_in: true, devices: [lamp, lamp]).toggleCommand(for: "desk") == nil)
    precondition(LampList(logged_in: false, devices: [lamp]).toggleCommand(for: "desk") == nil)
}

@MainActor
func testAIActions() async {
    let chat = AIConversation()
    chat.selectedModel = "old"
    let message = AIChatBubble(isUser: true, text: "保留", model: nil, toolActions: [])
    chat.messages = [message]
    for action in [AIAction.selectModel("new"), .reset] {
        for error in [URLError(.timedOut) as Error, GatewayError.httpError(401, "")] {
            let success = await chat.perform(action) { throw error }
            precondition(!success && chat.failedAction?.action == action && chat.pendingAction == nil)
            precondition(chat.selectedModel == "old" && chat.messages.first?.id == message.id && !chat.didReset)
        }
        let declined = await chat.perform(action) { try action.validateReply(Data(#"{"ok":false}"#.utf8)) }
        precondition(!declined && chat.failedAction?.reason == "网关未确认操作")
    }
    let select = AIAction.selectModel("new")
    let wrong = await chat.perform(select) { try select.validateReply(Data(#"{"ok":true,"model":"old"}"#.utf8)) }
    precondition(!wrong && chat.selectedModel == "old")
    let changed = await chat.perform(select) { try select.validateReply(Data(#"{"ok":true,"model":"new"}"#.utf8)) }
    precondition(changed && chat.failedAction == nil && chat.selectedModel == "new" && chat.messages.count == 1)
    let reset = await chat.perform(.reset) { try AIAction.reset.validateReply(Data(#"{"ok":true}"#.utf8)) }
    precondition(reset && chat.didReset && chat.messages.isEmpty)
}

@MainActor
func testTransfers() async {
    func waitUntil(_ ready: () -> Bool) async {
        let deadline = ContinuousClock.now + .seconds(2)
        while !ready() {
            precondition(ContinuousClock.now < deadline, "Queue did not advance")
            await Task.yield()
        }
    }

    let queue = PhotoTransferQueue()
    var sent: [Int] = []
    let first = Task { await queue.enqueue(id: 1) { sent.append(1) } }
    await waitUntil { queue.awaitingAck == 1 }
    let second = Task { await queue.enqueue(id: 2) { sent.append(2) } }
    await waitUntil { queue.count == 2 }
    precondition(sent == [1] && !queue.acknowledge(id: 2, ok: true))
    precondition(queue.acknowledge(id: 1, ok: true))
    await waitUntil { queue.awaitingAck == 2 }
    precondition(!queue.acknowledge(id: 1, ok: false) && sent == [1, 2])
    queue.acknowledge(id: 2, ok: false)
    let results = await [first.value, second.value]
    precondition(results == [.received, .rejected])

    let active = Task { await queue.enqueue(id: 3) {} }
    await waitUntil { queue.awaitingAck == 3 }
    let pending = Task { await queue.enqueue(id: 4) { fatalError("Sent after disconnect") } }
    await waitUntil { queue.count == 2 }
    queue.disconnect()
    let disconnected = await [active.value, pending.value]
    precondition(disconnected == [.disconnected, .disconnected] && queue.count == 0)
    let short = PhotoTransferQueue(timeout: .milliseconds(20))
    let timedOut = await short.enqueue(id: 5) {}
    precondition(timedOut == .timedOut && !short.acknowledge(id: 5, ok: true))
    let retry = Task { await short.enqueue(id: 6) {} }
    await waitUntil { short.awaitingAck == 6 }
    short.acknowledge(id: 6, ok: true)
    let retried = await retry.value
    precondition(retried == .received)
    let cancelled = Task { await queue.enqueue(id: 7) {} }
    await waitUntil { queue.awaitingAck == 7 }
    cancelled.cancel()
    let result = await cancelled.value
    precondition(result == .cancelled && queue.count == 0)
}

@MainActor
func testDeviceNavigation() throws {
    let navigation = CompanionNavigation()
    precondition(navigation.tab == .home && navigation.devicePath.isEmpty)
    precondition(ContentTool.allCases.allSatisfy { CompanionDevice.waveshare.supports($0.sendingCapability) })
    precondition(CompanionDevice.x4.supports(.status))
    for capability in [DeviceCapability.image, .note, .mode, .resourceSync, .network, .ota] {
        precondition(!CompanionDevice.x4.supports(capability))
    }
    navigation.open(.photo)
    precondition(navigation.tab == .content && navigation.contentPath == [.photo])
    navigation.openDevice(.x4("desk"))
    precondition(navigation.tab == .device && navigation.devicePath == [.x4("desk")])
    precondition(navigation.contentPath == [.photo], "Inspecting a device must preserve the content editor")
    navigation.open(.note)
    precondition(navigation.tab == .content && navigation.contentPath == [.note])
    navigation.openDevice(.waveshare)
    precondition(navigation.contentPath == [.note] && navigation.devicePath == [.waveshare])
    precondition(DeviceRoute.x4("desk").device == .x4 && DeviceRoute.x4("desk").readerID == "desk")
    precondition(ScreenMode.allCases.map(\.rawValue) == Array(0...6))
    precondition(DeviceStatusSnapshot(mode: 0).modeName == "时钟天气")
    precondition(DeviceStatusSnapshot(mode: 6).modeName == "系统设置")
    precondition(DeviceStatusSnapshot(mode: 99).modeName == "—")

    let decoder = JSONDecoder()
    let data = Data("""
        {"devices":[
            {"id":"x4","name":"X4","last_seen":0},
            {"id":"x4:desk","name":"书房","last_seen":1000,"bat_pct":0,"fw_release":3},
            {"id":"x4:bed","name":"卧室","last_seen":1200,"bat_pct":100,"fw_release":5,"fw_ver":"v0.9.10"}
        ]}
        """.utf8)
    let readers = try decoder.decode(ReaderList.self, from: data).devices
    precondition(readers[0].version == nil && readers[0].lastRequest == "暂无请求记录")
    precondition(readers[1].version == "r3" && readers[1].bat_pct == 0)
    precondition(readers[2].version == "v0.9.10" && readers[2].lastRequest != "暂无请求记录")
    let stable = try decoder.decode(OtaLatestInfo.self, from: Data(#"{"version":"v0.9.9","release":4}"#.utf8))
    precondition(stable.compare(nil) == nil && stable.compare("r3") == .orderedAscending)
    precondition(stable.compare("v0.9.10") == .orderedDescending)
    precondition(stable.compare("v0.9.9") == .orderedSame)
    precondition(stable.compare("v0.9.8") == .orderedAscending)
    precondition(stable.compare("v0.9.8", serial: 5) == .orderedDescending)
    let unpublished = try decoder.decode(OtaLatestInfo.self, from: Data(#"{"available":false,"version":"v0.9.9"}"#.utf8))
    precondition(unpublished.compare("v0.9.8") == nil)
}

func testLocalAlerts() throws {
    let json = Data("""
        {"alert_banner":"LAN CPU 100%","hosts":[
          {"id":1,"name":"Pi","host_type":"local","online":true,"cpu_pct":1.5,"alerts":["docker"],"docker_total":5,"docker_ok":4},
          {"id":2,"name":"LAN","host_type":"local","online":true,"cpu_pct":100,"alerts":["cpu","disk"],"disk_pct":92},
          {"id":3,"name":"Server","host_type":"ssh_linux","online":true,"cpu_pct":100,"alerts":["cpu"]}]}
        """.utf8)
    let snapshot = try JSONDecoder().decode(LANHostSnapshot.self, from: json)
    precondition(snapshot.sourceWarning != nil && snapshot.legacyBanner == nil)
    precondition(snapshot.displayHosts[0].alertText.contains("4/5"))
    precondition(snapshot.displayHosts[1].alertKinds == ["disk"] && snapshot.displayHosts[1].cpu_pct == nil)
    precondition(snapshot.displayHosts[2].cpu_pct == 100)
    let alerts = snapshot.newAlertText(previous: [])
    precondition(alerts.active == ["gateway/docker", "2/disk", "3/cpu"])
    precondition(snapshot.newAlertText(previous: alerts.active).text.isEmpty)
    var both = Array(snapshot.hosts.prefix(2))
    both[0].cpu_pct = 100
    both[0].alerts = ["cpu"]
    let high = LANHostSnapshot(hosts: both, alert_banner: "CPU 100%")
    let active = high.newAlertText(previous: [])
    precondition(active.active.contains("gateway/cpu"))
    precondition(active.text.components(separatedBy: "CPU").count == 2)
    let conflict = snapshot.newAlertText(previous: active.active)
    precondition(!high.newAlertText(previous: conflict.active).text.contains("CPU"))
    let old = try JSONDecoder().decode(LANHostSnapshot.self, from: Data("""
        {"alert_banner":"legacy","hosts":[{"name":"server","online":true}]}
        """.utf8))
    precondition(old.legacyBanner == "legacy")
    let ping = try JSONDecoder().decode(LANHostStatus.self, from: Data("""
        {"name":"Mac","host_type":"ping","online":true,"ping_ms":1.5}
        """.utf8))
    precondition(ping.readings == ["Ping 1.5 ms"])
}

func testFirmwareUpdate() throws {
    let id = UUID(), other = UUID()
    var update = FirmwareUpdate(deviceID: id, target: "v1.1", requestID: 88)
    update.acknowledge(checking: false)
    precondition(update.phase == .received)
    update.acknowledge(checking: true)
    update.requestedStatus(from: id, requestID: 1)
    update.verify("v1.1", from: id, requestID: 1)
    precondition(update.phase == .checking)
    for reason in ["LOW BATTERY", "NO TF", "NETWORK", "CHECK FAILED", "VERSION CHANGED", "SHA256 ERR"] {
        var stopped = update
        precondition(!stopped.receiveOTA(from: other, requestID: 88, event: "failed", percent: nil, reason: reason))
        precondition(!stopped.receiveOTA(from: id, requestID: 87, event: "failed", percent: nil, reason: reason))
        precondition(stopped.receiveOTA(from: id, requestID: 88, event: "failed", percent: nil, reason: reason))
        stopped.disconnected(id)
        stopped.expire()
        precondition(!stopped.isPending && !stopped.message.contains(reason) && stopped.phase != .expired)
    }
    precondition(update.receiveOTA(from: id, requestID: 88, event: "progress", percent: 64, reason: nil))
    precondition(!update.receiveOTA(from: id, requestID: 88, event: "progress", percent: 50, reason: nil))
    precondition(update.phase == .updating(64) && update.message.contains("64%"))
    precondition(update.receiveOTA(from: id, requestID: 88, event: "rebooting", percent: 100, reason: nil))
    precondition(update.phase == .rebooting && update.isPending)
    update.disconnected(id)
    precondition(!update.receiveOTA(from: id, requestID: 88, event: "failed", percent: nil, reason: "NETWORK"))
    update.requestedStatus(from: other, requestID: 2)
    update.verify("v1.1", from: other, requestID: 2)
    precondition(update.phase == .waitingForReconnect)
    update.requestedStatus(from: id, requestID: 3)
    update.verify("v1.1", from: id, requestID: 1)
    update.verify(nil, from: id, requestID: 3)
    update.verify("v1.1", from: other, requestID: 3)
    precondition(update.phase == .verifying)
    var wrong = update
    wrong.verify("v1.0", from: id, requestID: 3)
    precondition(wrong.phase == .mismatch("v1.0") && !wrong.isPending)
    update.verify("v1.1", from: id, requestID: 3)
    update.expire()
    precondition(update.phase == .confirmed && !update.isPending)
    var timeout = FirmwareUpdate(deviceID: id, target: "v1.1")
    timeout.expire()
    timeout.disconnected(id)
    precondition(timeout.phase == .expired && !timeout.isPending)
    var failed = FirmwareUpdate(deviceID: id, target: "v1.1")
    failed.fail("设备拒绝")
    failed.acknowledge(checking: true)
    precondition(failed.phase == .failed("设备拒绝"))
    let info = try JSONDecoder().decode(OtaLatestInfo.self, from: Data(#"{"size":1418304,"notes":"  修复显示  "}"#.utf8))
    precondition(info.packageDescription.contains("MB") && info.releaseNotes == "修复显示")
}

func testStatusReply() throws {
    let names = (1...5).map { "家庭无线网络测试名称\($0)" }
    let json = try JSONSerialization.data(withJSONObject: [
        "ver": "v0.9.24", "bat_pct": 71, "ssid": names[0], "wifi_list": names
    ])
    for mtu in [23, 185, 247, 512] {
        var reply = StatusReply(requestID: 40)
        var index: UInt16 = 0
        for offset in stride(from: 0, to: json.count, by: mtu - 11) {
            let end = min(json.count, offset + mtu - 11)
            let seq = index | (end < json.count ? 0x8000 : 0)
            precondition(reply.receive(id: 39, sequence: seq, payload: json) == nil)
            let value = reply.receive(id: 40, sequence: seq, payload: json.subdata(in: offset..<end))
            if end < json.count {
                precondition(value == nil)
            } else {
                precondition(value?.ver == "v0.9.24" && value?.bat_pct == 71 && value?.wifi_list == names)
            }
            index += 1
        }
        precondition(reply.receive(id: 40, sequence: 0, payload: json) == nil)
    }
    for invalid in [UInt16(1), 0x8002] {
        var reply = StatusReply(requestID: 5)
        precondition(reply.receive(id: 5, sequence: invalid, payload: json) == nil)
        precondition(reply.receive(id: 5, sequence: 0, payload: json) == nil)
    }
    var oversized = StatusReply(requestID: 6)
    precondition(oversized.receive(id: 6, sequence: 0x8000, payload: Data(count: 1536)) == nil)
    precondition(oversized.receive(id: 6, sequence: 0, payload: json) == nil)
}

func testNetworkConfig() {
    var config = NetworkConfigStatus()
    precondition(config.begin(10) && !config.begin(11))
    precondition(!config.receive(11, ok: true, phase: "saved"))
    precondition(config.receive(10, ok: true, phase: "received") && !config.saved && config.pending)
    precondition(config.receive(10, ok: true, phase: "saved") && config.saved && config.pending)
    precondition(!config.receive(10, ok: true, phase: "received") && !config.begin(12))
    precondition(config.receive(10, ok: false, phase: "unreachable") && !config.pending && config.saved)
    precondition(!config.receive(10, ok: true, phase: "verified"))
    for phase in ["busy", "save_failed", "invalid"] {
        precondition(config.begin(12) && config.receive(12, ok: false, phase: phase))
        precondition(!config.pending && !config.saved)
    }
    precondition(config.begin(13) && config.receive(13, ok: true, phase: nil))
    precondition(!config.saved && config.message.contains("旧版"))
    precondition(config.begin(14) && config.receive(14, ok: true, phase: "verified"))
    precondition(config.saved && !config.pending)
    precondition(config.begin(15) && config.receive(15, ok: true, phase: "saved"))
    config.interrupt("蓝牙已断开")
    precondition(!config.pending && config.saved && config.message.contains("联网结果待确认"))
    precondition(config.begin(16))
    config.interrupt("超时")
    precondition(!config.pending && !config.saved)
}
