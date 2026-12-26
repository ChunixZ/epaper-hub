import CoreBluetooth
import Foundation
import UIKit

/// Isolated observable container for high-frequency BLE diagnostics (RSSI & proxy logs)
/// so unrelated SwiftUI tabs observing BLEBridgeManager do not re-render on every packet.
@MainActor
final class BLEProxyDiagnostics: ObservableObject {
    @Published var rssi: Int = 0
    @Published var logs: [ProxyLogEntry] = []

    func append(method: String, path: String, status: Int, ms: Int, bytes: Int, note: String) {
        logs.insert(
            ProxyLogEntry(timestamp: Date(), method: method, path: path, statusCode: status,
                          durationMs: ms, bytes: bytes, note: note),
            at: 0
        )
        if logs.count > 60 { logs.removeLast(logs.count - 60) }
    }
}

@MainActor
final class BLEBridgeManager: NSObject, ObservableObject {
    static weak var shared: BLEBridgeManager?
    static let serviceUUID = CBUUID(string: "E9A90001-5343-4550-4150-455248554200")
    static let txCharUUID  = CBUUID(string: "E9A90002-5343-4550-4150-455248554200")
    static let rxCharUUID  = CBUUID(string: "E9A90003-5343-4550-4150-455248554200")

    private enum FrameType: UInt8 {
        case reqHead      = 0x01
        case reqBody      = 0x02
        case reqEnd       = 0x03
        case rspHead      = 0x11
        case rspBody      = 0x12
        case rspEnd       = 0x13
        case rspErr       = 0x1F
        case pushPhotoBeg = 0x20
        case pushPhotoDat = 0x21
        case pushPhotoEnd = 0x22
        case pushCfg      = 0x23
        case getStatus    = 0x24
        case statusRsp    = 0x25
        case cmdAck       = 0x26
        case remoteCmd    = 0x27
        case getReading   = 0x28
        case readingRsp   = 0x29
    }

    @Published var bluetoothStateText: String = "初始化中..."
    @Published var isConnected: Bool = false
    @Published var isScanning: Bool = false
    @Published var peripheralName: String = "未连接"
    @Published var deviceStatus: DeviceStatusSnapshot?
    @Published private(set) var lastStatusReceivedAt: Date?
    @Published private(set) var configStatus = NetworkConfigStatus()
    let diagnostics = BLEProxyDiagnostics()

    @Published private(set) var resourceSync: ResourceSync?
    @Published private(set) var readingPosition: ReadingPosition?
    @Published private(set) var readingRequest: UInt16?
    @Published private(set) var remoteStatus = ""
    @Published private(set) var firmwareUpdate: FirmwareUpdate?
    @Published private(set) var connectionMS: Int?
    @Published private(set) var lastDisconnect: String?
    @Published private(set) var reconnectStatus: String?
    @Published private var connectionStart: ContinuousClock.Instant?
    var isConnecting: Bool { connectionStart != nil }
    var connectionTitle: String {
        if isConnected { return "蓝牙已连接" }
        if isConnecting { return "正在连接微雪" }
        return isScanning ? "正在搜索微雪" : "蓝牙未连接"
    }
    private var lastDisconnectedID: UUID?
    private var firmwareTimeout: Task<Void, Never>?

    var currentDeviceID: UUID? { isConnected ? peripheral?.identifier : nil }
    var currentUpdate: FirmwareUpdate? {
        guard let update = firmwareUpdate else { return nil }
        if let currentDeviceID { return currentDeviceID == update.deviceID ? update : nil }
        return update.isPending || update.phase == .expired ? update : nil
    }
    private let photos = PhotoTransferQueue()
    private var statusReply = StatusReply()
    private var pendingRemote: (id: UInt16, label: String, note: String, bytes: Int, start: ContinuousClock.Instant)?
    private var central: CBCentralManager!
    private var peripheral: CBPeripheral?
    private var txChar: CBCharacteristic?
    private var rxChar: CBCharacteristic?

    private let settings: AppSettingsStore
    private let gatewayAPI: GatewayAPI

    private struct PendingRequest {
        var method: String = "GET"
        var path: String = "/"
        var contentType: String = ""
        var body = Data()
        var createdAt = Date()
        var oversized = false
    }
    private var pendingReqs: [UInt16: PendingRequest] = [:]
    private var nextCmdId: UInt16 = 100
    private var reliableWriteQueue: [(pkt: Data, cont: CheckedContinuation<Bool, Never>)] = []
    private var reliableWriteInFlight: CheckedContinuation<Bool, Never>?
    private var restoredPendingDiscovery: CBPeripheral?

    init(settings: AppSettingsStore, api: GatewayAPI) {
        self.gatewayAPI = api
        self.settings = settings
        super.init()
        Self.shared = self
        self.central = CBCentralManager(
            delegate: self,
            queue: nil,
            options: [
                CBCentralManagerOptionRestoreIdentifierKey: "com.epaperhub.ble.central",
                CBCentralManagerOptionShowPowerAlertKey: true,
            ]
        )
    }

    func startScanning(manual: Bool = false) {
        guard central.state == .poweredOn else { return }
        guard manual || settings.backgroundBridgeEnabled else { return }
        guard peripheral == nil, !isScanning else { return }
        if lastDisconnectedID != nil { reconnectStatus = "正在搜索" }
        isScanning = true
        central.scanForPeripherals(
            withServices: [Self.serviceUUID],
            options: [CBCentralManagerScanOptionAllowDuplicatesKey: false]
        )
    }

    func stopScanning() {
        central.stopScan()
        isScanning = false
        if lastDisconnectedID != nil { reconnectStatus = "已停止搜索" }
    }

    func disconnect() {
        if let p = peripheral {
            central.cancelPeripheralConnection(p)
        }
        cleanupConnection(reason: "主动断开", autoReconnect: false)
    }

    func requestDeviceStatus() {
        guard let id = currentDeviceID else { return }
        let rid = allocCmdId()
        if firmwareUpdate?.isPending == true { firmwareUpdate?.requestedStatus(from: id, requestID: rid) }
        statusReply = StatusReply(requestID: rid)
        sendFrame(type: .getStatus, reqId: rid, seq: 0, payload: Data([1]))
        peripheral?.readRSSI()
    }

    private func waitForWrite(_ p: CBPeripheral) async -> Bool {
        for _ in 0..<100 {
            guard isConnected, peripheral === p, !Task.isCancelled else { return false }
            if p.canSendWriteWithoutResponse { return true }
            try? await Task.sleep(for: .milliseconds(10))
        }
        return false
    }

    func pushPhoto(setStandby: Bool, prepare: @escaping @MainActor () async throws -> Data) async -> PhotoResult {
        guard isConnected, let p = peripheral, rxChar != nil else { return .disconnected }
        let rid = allocCmdId()
        return await photos.enqueue(id: rid) { [self] in
            let bytes = try await prepare()
            try Task.checkCancellation()
            guard bytes.count == 5000 else { throw PhotoResult.invalidImage }
            try await writePhoto(bytes, standby: setStandby, to: p, rid: rid)
        }
    }

    private func writePhoto(_ epdBytes: Data, standby: Bool, to p: CBPeripheral, rid: UInt16) async throws {
        guard await waitForWrite(p) else { throw PhotoResult.writeFailed }
        let meta = #"{"standby":\#(standby ? 1 : 0)}"#
        sendFrame(type: .pushPhotoBeg, reqId: rid, seq: 0, payload: Data(meta.utf8))

        let chunkCap = maxPayloadSize()
        var offset = 0
        var seq: UInt16 = 0
        while offset < epdBytes.count {
            guard await waitForWrite(p) else { throw PhotoResult.writeFailed }
            let end = min(offset + chunkCap, epdBytes.count)
            sendFrame(type: .pushPhotoDat, reqId: rid, seq: seq, payload: epdBytes[offset..<end])
            offset = end
            seq &+= 1
            if seq % 4 == 0 {
                try await Task.sleep(nanoseconds: 18_000_000)
            }
        }
        guard await waitForWrite(p) else { throw PhotoResult.writeFailed }
        sendFrame(type: .pushPhotoEnd, reqId: rid, seq: seq, payload: Data())
    }

    func pushWiFiConfig(ssid: String, password: String, gatewayURL: String, token: String, netMode: Int) -> Bool {
        guard ssid.utf8.count <= 32, password.utf8.count <= 64, gatewayURL.utf8.count <= 95,
              token.utf8.count <= 47, !ssid.isEmpty || password.isEmpty, (0...2).contains(netMode) else { return false }
        var obj: [String: Any] = ["act": "upsert", "nmod": netMode]
        if !ssid.isEmpty { obj["ssid"] = ssid }
        if !password.isEmpty { obj["pass"] = password }
        if !gatewayURL.isEmpty { obj["gw"] = gatewayURL }
        if !token.isEmpty { obj["tok"] = token }
        return sendConfig(obj)
    }

    func deleteWiFiProfile(ssid: String) -> Bool {
        !ssid.isEmpty && sendConfig(["act": "delete", "ssid": ssid])
    }

    func prioritizeWiFiProfile(ssid: String) -> Bool {
        !ssid.isEmpty && sendConfig(["act": "prioritize", "ssid": ssid])
    }

    private func sendConfig(_ obj: [String: Any]) -> Bool {
        guard isConnected, !configStatus.pending,
              let p = peripheral, p.canSendWriteWithoutResponse, rxChar != nil,
              let data = try? JSONSerialization.data(withJSONObject: obj, options: [.withoutEscapingSlashes]),
              data.count <= min(359, maxPayloadSize()) else { return false }
        let rid = allocCmdId()
        guard configStatus.begin(rid) else { return false }
        sendFrame(type: .pushCfg, reqId: rid, seq: 0, payload: data)
        Task { [weak self] in
            try? await Task.sleep(for: .seconds(30))
            guard let self, self.configStatus.requestID == rid else { return }
            self.configStatus.interrupt("回执超时")
            self.requestDeviceStatus()
        }
        return true
    }

    private func scheduleStatusRefresh() {
        Task { @MainActor in
            try? await Task.sleep(nanoseconds: 550_000_000)
            self.requestDeviceStatus()
        }
    }

    func sendRemoteLock() -> Bool {
        return sendRemotePayload(["cmd": "lock"], label: "LOCK_COVER", note: "立即锁屏壁纸")
    }

    func sendRemoteMode(_ mode: Int) -> Bool {
        return sendRemotePayload(["cmd": "mode", "mode": mode], label: "SWITCH_MODE(\(mode + 1))", note: "远程切换模式")
    }

    func sendDesktopNote(title: String, body: String, pin: Bool = false) -> Bool {
        let t = title.trimmingCharacters(in: .whitespacesAndNewlines)
        let b = body.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !b.isEmpty else { return false }
        return sendRemotePayload(
            ["cmd": "note", "title": t.isEmpty ? "桌面便签" : t, "body": b, "pin": pin ? 1 : 0],
            label: pin ? "PUSH_NOTE(PIN)" : "PUSH_NOTE",
            note: pin ? "固定便签至锁屏" : "推送桌面便签"
        )
    }

    func clearDesktopNote() -> Bool {
        return sendRemotePayload(["cmd": "clear_note"], label: "CLEAR_NOTE", note: "清除锁屏便签")
    }

    func sendRemoteSync() -> Bool {
        guard let id = currentDeviceID,
              sendRemotePayload(["cmd": "sync"], label: "REMOTE_SYNC", note: "触发墨水屏同步资源") else { return false }
        resourceSync = ResourceSync(gateway: settings.normalizedBaseURL, device: id, started: .now)
        return true
    }

    func sendStatusSync() -> Bool {
        sendRemotePayload(["cmd": "sync_status"], label: "SYNC_STATUS", note: "同步上报设置与设备状态")
    }

    func requestReadingPosition() {
        readingPosition = nil
        guard isConnected else { return }
        let rid = allocCmdId()
        readingRequest = rid
        sendFrame(type: .getReading, reqId: rid, seq: 0, payload: Data())
        Task { [weak self] in
            try? await Task.sleep(for: .seconds(3))
            if self?.readingRequest == rid { self?.readingRequest = nil }
        }
    }

    func sendRemoteOTA(version: String, deviceID: UUID) -> Bool {
        guard currentDeviceID == deviceID, firmwareUpdate?.isPending != true,
              let current = deviceStatus?.ver, current.hasPrefix("v"), version.hasPrefix("v"),
              current.compare(version, options: .numeric) == .orderedAscending else {
            remoteStatus = "设备或版本已变化，请重新检查更新"
            return false
        }
        guard sendRemotePayload(["cmd": "ota", "version": version], label: "REMOTE_OTA", note: "微雪固件升级") else {
            return false
        }
        firmwareUpdate = FirmwareUpdate(deviceID: deviceID, target: version, requestID: pendingRemote?.id)
        remoteStatus = ""
        firmwareTimeout?.cancel()
        firmwareTimeout = Task { [weak self] in
            do { try await Task.sleep(for: .seconds(300)) } catch { return }
            self?.firmwareUpdate?.expire()
        }
        return true
    }

    private func sendRemotePayload(_ obj: [String: Any], label: String, note: String) -> Bool {
        if let pending = pendingRemote {
            remoteStatus = "正在等待「\(pending.note)」回执，新指令未发送"
            return false
        }
        guard isConnected, let p = peripheral, p.canSendWriteWithoutResponse, rxChar != nil else {
            remoteStatus = "蓝牙未就绪，指令未发送"
            return false
        }
        guard let data = try? JSONSerialization.data(withJSONObject: obj),
              data.count <= min(359, maxPayloadSize()),
              (obj["body"] as? String ?? "").utf8.count < 256,
              (obj["title"] as? String ?? "").utf8.count < 48 else {
            remoteStatus = "内容超出蓝牙单包限制，请缩短后重试"
            return false
        }
        let rid = allocCmdId()
        pendingRemote = (rid, label, note, data.count, .now)
        remoteStatus = "\(note) · 已发送，等待设备确认"
        sendFrame(type: .remoteCmd, reqId: rid, seq: 0, payload: data)
        let seconds = label == "REMOTE_SYNC" || label == "SYNC_STATUS" ? 120 : 15
        Task { [weak self] in
            try? await Task.sleep(for: .seconds(seconds))
            guard let self, self.pendingRemote?.id == rid else { return }
            self.finishRemote("回执超时，执行结果未确认", status: 408)
        }
        return true
    }

    private func finishRemote(_ message: String, status: Int) {
        guard let pending = pendingRemote else { return }
        pendingRemote = nil
        if pending.label == "REMOTE_SYNC" {
            resourceSync?.phase = status == 200 ? .applied : .failed(message)
        }
        if pending.label == "REMOTE_OTA" {
            remoteStatus = ""
            if status == 409 || (status == 408 && firmwareUpdate?.phase == .sent) {
                firmwareUpdate?.fail(message)
            }
        } else {
            remoteStatus = "\(pending.note) · \(message)"
        }
        let elapsed = pending.start.duration(to: .now).components
        let ms = Int(elapsed.seconds * 1000 + elapsed.attoseconds / 1_000_000_000_000_000)
        appendLog(method: "BLE", path: pending.label, status: status, ms: ms,
                  bytes: pending.bytes, note: message)
    }

    // MARK: - Frame Codec

    private func allocCmdId() -> UInt16 {
        nextCmdId &+= 1
        if nextCmdId < 100 { nextCmdId = 100 }
        return nextCmdId
    }

    private func maxPayloadSize(reliable: Bool = false) -> Int {
        guard let p = peripheral else { return 180 }
        let att = p.maximumWriteValueLength(for: reliable ? .withResponse : .withoutResponse)
        return max(12, min(480, att - 8))
    }

    private func buildFrame(type: FrameType, reqId: UInt16, seq: UInt16, payload: Data) -> Data {
        var pkt = Data(capacity: 8 + payload.count)
        pkt.append(0xE5)
        pkt.append(type.rawValue)
        pkt.append(UInt8(reqId & 0xFF))
        pkt.append(UInt8((reqId >> 8) & 0xFF))
        pkt.append(UInt8(seq & 0xFF))
        pkt.append(UInt8((seq >> 8) & 0xFF))
        let plen = UInt16(payload.count)
        pkt.append(UInt8(plen & 0xFF))
        pkt.append(UInt8((plen >> 8) & 0xFF))
        pkt.append(payload)
        return pkt
    }

    private func sendFrame(type: FrameType, reqId: UInt16, seq: UInt16, payload: Data) {
        guard let p = peripheral, let rx = rxChar else { return }
        let pkt = buildFrame(type: type, reqId: reqId, seq: seq, payload: payload)
        p.writeValue(pkt, for: rx, type: .withoutResponse)
    }

    private func sendFrameReliable(type: FrameType, reqId: UInt16, seq: UInt16, payload: Data) async -> Bool {
        guard isConnected, peripheral != nil, rxChar != nil else { return false }
        let pkt = buildFrame(type: type, reqId: reqId, seq: seq, payload: payload)
        return await withCheckedContinuation { (cont: CheckedContinuation<Bool, Never>) in
            reliableWriteQueue.append((pkt: pkt, cont: cont))
            drainReliableWriteQueue()
        }
    }

    private func drainReliableWriteQueue() {
        guard reliableWriteInFlight == nil, !reliableWriteQueue.isEmpty else { return }
        guard isConnected, let p = peripheral, let rx = rxChar else {
            cancelReliableWrites()
            return
        }
        let next = reliableWriteQueue.removeFirst()
        reliableWriteInFlight = next.cont
        p.writeValue(next.pkt, for: rx, type: .withResponse)
    }

    private func cancelReliableWrites() {
        if let active = reliableWriteInFlight {
            reliableWriteInFlight = nil
            active.resume(returning: false)
        }
        if !reliableWriteQueue.isEmpty {
            let queued = reliableWriteQueue
            reliableWriteQueue.removeAll()
            for item in queued { item.cont.resume(returning: false) }
        }
    }

    private func prunePendingRequests() {
        let cutoff = Date().addingTimeInterval(-BLEProxyPolicy.requestTTLSeconds)
        pendingReqs = pendingReqs.filter { $0.value.createdAt >= cutoff }
    }

    private func handleIncomingFrame(_ data: Data) {
        guard data.count >= 8, data[0] == 0xE5 else { return }
        guard let ftype = FrameType(rawValue: data[1]) else { return }
        let reqId = UInt16(data[2]) | (UInt16(data[3]) << 8)
        let plen = Int(UInt16(data[6]) | (UInt16(data[7]) << 8))
        guard 8 + plen <= data.count else { return }
        let payload = data.subdata(in: 8..<(8 + plen))

        switch ftype {
        case .reqHead:
            prunePendingRequests()
            if pendingReqs.count >= BLEProxyPolicy.maxPendingRequests, pendingReqs[reqId] == nil {
                sendFrame(type: .rspErr, reqId: reqId, seq: 0, payload: Data("too many concurrent requests".utf8))
                return
            }
            var req = PendingRequest()
            if let obj = try? JSONSerialization.jsonObject(with: payload) as? [String: Any] {
                req.method = (obj["m"] as? String) ?? "GET"
                req.path = (obj["p"] as? String) ?? "/"
                req.contentType = (obj["ct"] as? String) ?? ""
            }
            pendingReqs[reqId] = req

        case .reqBody:
            guard var req = pendingReqs[reqId] else { return }
            if req.body.count + payload.count > BLEProxyPolicy.maxRequestBodyBytes {
                req.oversized = true
                req.body.removeAll(keepingCapacity: false)
            } else if !req.oversized {
                req.body.append(payload)
            }
            pendingReqs[reqId] = req

        case .reqEnd:
            guard let req = pendingReqs.removeValue(forKey: reqId) else { return }
            if req.oversized {
                sendFrame(type: .rspErr, reqId: reqId, seq: 0, payload: Data("request body too large".utf8))
                return
            }
            Task { await executeForwardedHTTP(reqId: reqId, req: req) }

        case .statusRsp:
            let sequence = UInt16(data[4]) | (UInt16(data[5]) << 8)
            if let snap = statusReply.receive(id: reqId, sequence: sequence, payload: payload) {
                self.deviceStatus = snap
                self.lastStatusReceivedAt = Date()
                if let id = currentDeviceID, firmwareUpdate?.phase == .verifying {
                    firmwareUpdate?.verify(snap.ver, from: id, requestID: reqId)
                }
            }

        case .readingRsp:
            guard readingRequest == reqId else { return }
            readingRequest = nil
            readingPosition = ReadingPosition(payload)

        case .cmdAck:
            if let obj = try? JSONSerialization.jsonObject(with: payload) as? [String: Any] {
                let ok = (obj["ok"] as? Bool) ?? false
                let cmd = (obj["cmd"] as? String) ?? ""
                if cmd == "photo" {
                    guard let accepted = obj["ok"] as? Bool,
                          photos.acknowledge(id: reqId, ok: accepted) else { return }
                } else if cmd == "ota" {
                    guard let device = currentDeviceID, let phase = obj["phase"] as? String,
                          ok == (phase != "failed"),
                          firmwareUpdate?.receiveOTA(from: device, requestID: reqId, event: phase,
                                                     percent: obj["pct"] as? Int, reason: obj["reason"] as? String) == true else { return }
                    if pendingRemote?.id == reqId && pendingRemote?.label == "REMOTE_OTA" {
                        finishRemote(firmwareUpdate?.message ?? "固件更新", status: ok ? 202 : 409)
                    }
                    if !ok { firmwareTimeout?.cancel() }
                    if phase == "progress" { return }
                } else if pendingRemote?.id == reqId {
                    let phase = obj["phase"] as? String
                    if !ok || phase == "failed" || phase == "rejected" {
                        finishRemote(phase == "rejected" ? "设备拒绝了指令" : "设备执行失败", status: 409)
                    } else if pendingRemote?.label == "REMOTE_OTA" {
                        let checking = phase == "checking" || phase == "applied"
                        firmwareUpdate?.acknowledge(checking: checking)
                        if checking { finishRemote("等待重启后核对版本", status: 202) }
                    } else if phase == "applied" {
                        finishRemote("设备已执行", status: 200)
                        requestDeviceStatus()
                    } else {
                        if pendingRemote?.label == "REMOTE_SYNC" { resourceSync?.phase = .received }
                        remoteStatus = "\(pendingRemote?.note ?? "") · 设备已收到，执行结果未确认"
                    }
                } else if cmd == "cfg" {
                    let phase = obj["phase"] as? String
                    guard configStatus.receive(reqId, ok: ok, phase: phase) else { return }
                    if configStatus.pending { return }
                    if phase == nil { scheduleStatusRefresh() } else { requestDeviceStatus() }
                } else {
                    return
                }
                let gen = UIImpactFeedbackGenerator(style: ok ? .light : .heavy)
                gen.impactOccurred()
            }

        default:
            break
        }
    }

    private func executeForwardedHTTP(reqId: UInt16, req: PendingRequest) async {
        let t0 = Date()
        guard let safePath = BLEProxyPolicy.validatedPath(method: req.method, path: req.path) else {
            let reason = "blocked proxy path"
            sendFrame(type: .rspErr, reqId: reqId, seq: 0, payload: Data(reason.utf8))
            appendLog(method: req.method, path: req.path, status: 403, ms: 0, bytes: 0, note: "拒绝非 /api/v1/ 转发")
            return
        }
        do {
            let (status, body) = try await gatewayAPI.forwardRaw(
                baseURL: settings.normalizedBaseURL,
                token: settings.deviceToken,
                method: req.method.isEmpty ? "GET" : req.method.uppercased(),
                path: safePath,
                contentType: req.contentType,
                body: req.body.isEmpty ? nil : req.body
            )
            let useReliable = body.count > 16384 || safePath.contains("/ota/")
            let headJSON = #"{"s":\#(status),"len":\#(body.count)}"#
            if useReliable {
                guard await sendFrameReliable(type: .rspHead, reqId: reqId, seq: 0, payload: Data(headJSON.utf8)) else {
                    sendFrame(type: .rspErr, reqId: reqId, seq: 0, payload: Data("ble write failed".utf8))
                    return
                }
            } else {
                guard let p = peripheral, await waitForWrite(p) else { return }
                sendFrame(type: .rspHead, reqId: reqId, seq: 0, payload: Data(headJSON.utf8))
            }

            let chunkCap = maxPayloadSize(reliable: useReliable)
            var offset = 0
            var seq: UInt16 = 0
            while offset < body.count {
                guard isConnected, let p = peripheral else { return }
                let end = min(offset + chunkCap, body.count)
                if useReliable {
                    guard await sendFrameReliable(type: .rspBody, reqId: reqId, seq: seq, payload: body[offset..<end]) else {
                        sendFrame(type: .rspErr, reqId: reqId, seq: 0, payload: Data("ble write failed".utf8))
                        return
                    }
                } else {
                    guard await waitForWrite(p) else { return }
                    sendFrame(type: .rspBody, reqId: reqId, seq: seq, payload: body[offset..<end])
                    if seq % 5 == 0 {
                        try? await Task.sleep(nanoseconds: 15_000_000)
                    }
                }
                offset = end
                seq &+= 1
            }
            if useReliable {
                _ = await sendFrameReliable(type: .rspEnd, reqId: reqId, seq: seq, payload: Data())
            } else {
                if let p = peripheral, await waitForWrite(p) {
                    sendFrame(type: .rspEnd, reqId: reqId, seq: seq, payload: Data())
                }
            }
            let ms = Int(Date().timeIntervalSince(t0) * 1000)
            appendLog(method: req.method, path: safePath, status: status, ms: ms, bytes: body.count, note: useReliable ? "ZeroTier 可靠传输" : "ZeroTier 转发")
        } catch {
            let errMsg = error.localizedDescription
            sendFrame(type: .rspErr, reqId: reqId, seq: 0, payload: Data(errMsg.prefix(120).utf8))
            let ms = Int(Date().timeIntervalSince(t0) * 1000)
            appendLog(method: req.method, path: safePath, status: 599, ms: ms, bytes: 0, note: errMsg)
        }
    }

    private func appendLog(method: String, path: String, status: Int, ms: Int, bytes: Int, note: String) {
        diagnostics.append(method: method, path: path, status: status, ms: ms, bytes: bytes, note: note)
    }

    private func beginSetup(_ device: CBPeripheral) {
        peripheral = device
        peripheralName = device.name ?? "ePaperHub"
        device.delegate = self
        let start = ContinuousClock.now
        connectionStart = start
        if lastDisconnectedID != nil { reconnectStatus = "正在连接" }
        Task { [weak self] in
            try? await Task.sleep(for: .seconds(20))
            guard let self, self.connectionStart == start else { return }
            self.abortSetup("蓝牙连接或服务发现超时")
        }
    }

    private func abortSetup(_ reason: String) {
        if let peripheral { central.cancelPeripheralConnection(peripheral) }
        cleanupConnection(reason: reason)
    }

    private func finishSetup(_ device: CBPeripheral, tx: CBCharacteristic) async {
        guard let start = connectionStart else { return }
        let duration = start.duration(to: .now).components
        connectionMS = Int(duration.seconds * 1000 + duration.attoseconds / 1_000_000_000_000_000)
        connectionStart = nil
        if let previous = lastDisconnectedID {
            reconnectStatus = previous == device.identifier ? "原设备已重连" : "已连接其他设备"
        }
        configStatus = NetworkConfigStatus()
        isConnected = true
        // During boot the peripheral may initially return an empty status object.
        for delay in [200, 1000, 3000] {
            try? await Task.sleep(for: .milliseconds(delay))
            guard device === peripheral, tx === txChar, isConnected else { return }
            let phase = currentUpdate?.phase
            if deviceStatus?.ver?.isEmpty == false && phase != .waitingForReconnect && phase != .verifying { break }
            requestDeviceStatus()
        }
    }

    private func cleanupConnection(reason: String, autoReconnect: Bool = true) {
        restoredPendingDiscovery = nil
        if let id = peripheral?.identifier {
            firmwareUpdate?.disconnected(id)
            lastDisconnectedID = id
            lastDisconnect = Date().formatted(date: .omitted, time: .standard) + " · " + reason
            reconnectStatus = "未连接"
        }
        connectionStart = nil
        if central.state != .poweredOn { isScanning = false }
        finishRemote("蓝牙已断开，执行结果未确认", status: 499)
        photos.disconnect()
        statusReply = StatusReply()
        deviceStatus = nil
        readingPosition = nil
        readingRequest = nil
        configStatus.interrupt("蓝牙已断开")
        isConnected = false
        txChar = nil
        rxChar = nil
        peripheral = nil
        peripheralName = "未连接"
        diagnostics.rssi = 0
        pendingReqs.removeAll()
        cancelReliableWrites()
        if autoReconnect && settings.backgroundBridgeEnabled && central.state == .poweredOn {
            startScanning()
        }
    }
}

extension BLEBridgeManager: CBCentralManagerDelegate {
    nonisolated func centralManagerDidUpdateState(_ central: CBCentralManager) {
        Task { @MainActor in
            switch central.state {
            case .poweredOn:
                bluetoothStateText = "蓝牙已就绪"
                if let restored = restoredPendingDiscovery, restored === self.peripheral {
                    restoredPendingDiscovery = nil
                    if restored.state == .connected {
                        restored.discoverServices([Self.serviceUUID])
                    } else if restored.state != .connecting {
                        cleanupConnection(reason: "后台恢复连接已断开")
                    }
                } else if settings.backgroundBridgeEnabled {
                    startScanning()
                }
            case .poweredOff:
                bluetoothStateText = "蓝牙未开启"
                cleanupConnection(reason: "系统蓝牙关闭", autoReconnect: false)
            case .resetting:
                bluetoothStateText = "蓝牙正在重置..."
                cleanupConnection(reason: "系统蓝牙重置", autoReconnect: false)
            case .unauthorized:
                bluetoothStateText = "缺少蓝牙权限"
                cleanupConnection(reason: "缺少蓝牙权限", autoReconnect: false)
            case .unsupported:
                bluetoothStateText = "设备不支持 BLE"
            default:
                bluetoothStateText = "蓝牙状态更新中..."
            }
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager, willRestoreState dict: [String: Any]) {
        if let peripherals = dict[CBCentralManagerRestoredStatePeripheralsKey] as? [CBPeripheral],
           let first = peripherals.first {
            MainActor.assumeIsolated {
                guard self.peripheral == nil, first.state == .connected || first.state == .connecting else { return }
                if self.isScanning { self.stopScanning() }
                self.beginSetup(first)
                if central.state == .poweredOn {
                    if first.state == .connected {
                        first.discoverServices([Self.serviceUUID])
                    }
                } else {
                    self.restoredPendingDiscovery = first
                }
            }
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didDiscover peripheral: CBPeripheral, advertisementData: [String: Any], rssi RSSI: NSNumber) {
        Task { @MainActor in
            guard self.isScanning, self.peripheral == nil else { return }
            self.stopScanning()
            self.beginSetup(peripheral)
            self.diagnostics.rssi = RSSI.intValue
            central.connect(peripheral, options: nil)
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
        Task { @MainActor in
            guard peripheral === self.peripheral else { return }
            self.peripheralName = peripheral.name ?? "ePaperHub"
            peripheral.discoverServices([Self.serviceUUID])
            peripheral.readRSSI()
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didFailToConnect peripheral: CBPeripheral, error: Error?) {
        Task { @MainActor in
            guard peripheral === self.peripheral else { return }
            self.cleanupConnection(reason: error?.localizedDescription ?? "连接失败")
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didDisconnectPeripheral peripheral: CBPeripheral, error: Error?) {
        Task { @MainActor in
            guard peripheral === self.peripheral else { return }
            self.cleanupConnection(reason: error?.localizedDescription ?? "设备断开连接")
        }
    }
}

extension BLEBridgeManager: CBPeripheralDelegate {
    nonisolated func peripheral(_ peripheral: CBPeripheral, didReadRSSI RSSI: NSNumber, error: Error?) {
        Task { @MainActor in
            if peripheral === self.peripheral, error == nil { self.diagnostics.rssi = RSSI.intValue }
        }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didDiscoverServices error: Error?) {
        Task { @MainActor in
            guard peripheral === self.peripheral else { return }
            guard error == nil, let service = peripheral.services?.first(where: { $0.uuid == Self.serviceUUID }) else {
                self.abortSetup(error?.localizedDescription ?? "未找到微雪蓝牙服务")
                return
            }
            peripheral.discoverCharacteristics([Self.txCharUUID, Self.rxCharUUID], for: service)
        }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didDiscoverCharacteristicsFor service: CBService, error: Error?) {
        Task { @MainActor in
            guard peripheral === self.peripheral, service.uuid == Self.serviceUUID else { return }
            guard error == nil, let chars = service.characteristics,
                  let tx = chars.first(where: { $0.uuid == Self.txCharUUID }),
                  let rx = chars.first(where: { $0.uuid == Self.rxCharUUID }) else {
                self.abortSetup(error?.localizedDescription ?? "微雪蓝牙收发通道不完整")
                return
            }
            self.txChar = tx
            self.rxChar = rx
            if tx.isNotifying {
                await self.finishSetup(peripheral, tx: tx)
            } else {
                peripheral.setNotifyValue(true, for: tx)
            }
        }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didUpdateNotificationStateFor characteristic: CBCharacteristic, error: Error?) {
        Task { @MainActor in
            guard peripheral === self.peripheral, characteristic === self.txChar else { return }
            guard error == nil, characteristic.isNotifying, self.rxChar != nil else {
                self.abortSetup(error?.localizedDescription ?? "蓝牙通知未就绪")
                return
            }
            await self.finishSetup(peripheral, tx: characteristic)
        }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didWriteValueFor characteristic: CBCharacteristic, error: Error?) {
        Task { @MainActor in
            guard peripheral === self.peripheral, characteristic === self.rxChar else { return }
            if let cont = self.reliableWriteInFlight {
                self.reliableWriteInFlight = nil
                cont.resume(returning: error == nil)
            }
            self.drainReliableWriteQueue()
        }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didUpdateValueFor characteristic: CBCharacteristic, error: Error?) {
        guard error == nil, let data = characteristic.value else { return }
        Task { @MainActor in
            guard peripheral === self.peripheral, characteristic === self.txChar else { return }
            self.handleIncomingFrame(data)
        }
    }
}
