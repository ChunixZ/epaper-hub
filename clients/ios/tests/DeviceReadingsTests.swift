import Foundation

@main
struct DeviceReadingsTests {
    @MainActor
    static func main() async throws {
        let decoder = JSONDecoder()
        let data = Data("""
            {"ts":9999,"alert_banner":"NAS CPU 100%","hosts":[
              {"id":1,"name":"NAS","online":true,"ts":123,"cpu_pct":100,"docker_ok":4,"docker_total":4,"alerts":["cpu"]},
              {"id":2,"name":"PC","online":true,"docker_ok":0,"docker_total":3,"alerts":["docker"]},
              {"id":3,"name":"RPi","online":true,"docker_ok":0,"docker_total":0},
              {"id":4,"name":"Box","online":true,"docker_total":2},
              {"id":5,"name":"Desk","online":true,"docker_ok":1},
              {"id":6,"name":"TV","online":false,"cpu_pct":22,"alerts":["offline"]}
            ]}
            """.utf8)
        let down = try decoder.decode(LANHostSnapshot.self, from: data)
        let hosts = down.hosts
        precondition(hosts[0].readings.first?.contains("CPU 100") == true)
        precondition(hosts[0].dockerText == "Docker 运行 4/4 个容器")
        precondition(hosts[1].dockerText == "Docker 运行 0/3 个容器，有容器未运行")
        precondition(hosts[2].dockerText == "Docker 无容器")
        precondition(hosts[3].dockerText == "Docker 未采集" && hosts[4].dockerText == "Docker 未采集")
        precondition(hosts[5].readings.isEmpty && hosts[5].sampleText == "采样时间未知")

        let first = down.newAlertText(previous: [])
        precondition(first.active == ["1/cpu", "2/docker", "6/offline"])
        let changed = try decoder.decode(LANHostSnapshot.self, from: Data("""
            {"alert_banner":"NAS CPU 99%","hosts":[
             {"id":1,"name":"NAS","online":true,"cpu_pct":99,"alerts":["cpu"]}]}
            """.utf8))
        precondition(changed.newAlertText(previous: first.active).text.isEmpty)

        let feed = DeviceReadings<LANHostSnapshot>()
        await feed.refresh { down }
        await feed.refresh { throw URLError(.timedOut) }
        precondition(feed.failure == "网关请求超时" && feed.value?.alert_banner == down.alert_banner)
        await feed.refresh { throw GatewayError.httpError(401, "") }
        precondition(feed.failure == "网关鉴权失败" && feed.value?.newAlertText(previous: first.active).text == "")
        let normal = LANHostSnapshot(hosts: [hosts[2]], alert_banner: "")
        await feed.refresh { normal }
        precondition(feed.failure == nil && feed.value?.alert_banner == "")
        let cleared = normal.newAlertText(previous: first.active)
        precondition(cleared.active.isEmpty && !down.newAlertText(previous: cleared.active).text.isEmpty)

        let history = try decoder.decode(TelemetryHistoryResponse.self, from: Data("""
            {"hours":24,"points":[
             {"ts":10,"temp_c":0,"hum_pct":40},
             {"ts":20,"bat_pct":0,"hum_pct":null},
             {"ts":30,"temp_c":8},
             {"ts":40,"temp_c":4},
             {"ts":50,"temp_c":null,"hum_pct":0}]}
            """.utf8))
        let temps = TelemetryMetric.temperature.samples(in: history.points)
        precondition(temps.map(\.value) == [0, 8, 4] && temps.map(\.segment) == [0, 1, 1])
        precondition(TelemetryMetric.humidity.samples(in: history.points).map(\.value) == [40, 0])
        precondition(TelemetryMetric.battery.samples(in: history.points).map(\.value) == [0])

        // Suspend a 24h response until after the 7d selection has completed.
        let ranges = DeviceReadings<TelemetryHistoryResponse>()
        var pending: CheckedContinuation<TelemetryHistoryResponse, Never>?
        let old = Task {
            await ranges.refresh { await withCheckedContinuation { pending = $0 } }
        }
        while pending == nil { await Task.yield() }
        await ranges.refresh { TelemetryHistoryResponse(hours: 168, points: []) }
        pending?.resume(returning: history)
        let ignored = await old.value
        precondition(ignored == nil && ranges.value?.hours == 168 && !ranges.loading)
        ranges.invalidate(clear: true)
        precondition(ranges.value == nil && ranges.failure == nil)
        print("Device readings tests passed")
        testNetworkConfig()
        try testBatteryEstimate()
        testPhotoCrop()
        try await testBookLibrary()
        print("Photo crops, bitmaps and library tests passed")
        try await testGatewayStore()
        try testLocalAlerts()
        try testStatusReply()
        try testFirmwareUpdate()
        print("Local alert and OTA verification tests passed")
        try testDeviceNavigation()
        print("Device navigation and firmware tests passed")
        try testWidget()
        await testAIActions()
        await testTransfers()
        print("Widget, AI action and photo queue tests passed")
    }
}

func testBatteryEstimate() throws {
    let now = Date(timeIntervalSince1970: 2000000)
    func estimate(_ levels: [Int?], segment: Int = 0, gap: Int = 7200,
                  age: Int = 0, charging: Bool = false, usbIndex: Int? = nil) throws -> BatteryEstimate? {
        let rows: [[String: Any]] = levels.enumerated().map { index, level in
            var row: [String: Any] = ["ts": 2000000 - age - (levels.count - index - 1) * gap,
                                      "bat_pct": level as Any, "discharge_id": index < segment ? 1 : 2]
            if let usbIndex { row["usb_powered"] = index == usbIndex }
            return row
        }
        let data = try JSONSerialization.data(withJSONObject: rows)
        let points = try JSONDecoder().decode([TelemetryPoint].self, from: data)
        return BatteryEstimate(points: points, charging: charging, now: now)
    }
    let steady = try estimate([98, 70, 84, 83, 82, 80])
    precondition(steady?.hours == 6 && steady?.remainingDays == 5)
    let unplugged = try estimate([99, 94, 92, 91, 90], usbIndex: 0)
    precondition(unplugged?.hours == 6)
    for invalid in try [estimate([94, 92, 91, 90], usbIndex: 1), estimate([94, 92, 91, 90], usbIndex: 3),
                        estimate([94, 70, 85, 80]), estimate([95, 92, 90, 84], segment: 2),
                        estimate([94, 91, nil, 80]), estimate([94, 92, 91, nil]),
                        estimate([94, 93, 93, 92]), estimate([94, 92, 91, 90], gap: 3600),
                        estimate([94, 92, 91, 90], gap: 14400), estimate([94, 92, 91, 90], age: 14400),
                        estimate([94, 92, 91, 90], charging: true), estimate([8, 6, 3, 0])] {
        precondition(invalid == nil)
    }
}
