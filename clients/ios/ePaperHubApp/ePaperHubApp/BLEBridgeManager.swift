import CoreBluetooth
import Foundation
import UIKit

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
    }

    @Published var bluetoothStateText: String = "初始化中..."
    @Published var isConnected: Bool = false
    @Published var isScanning: Bool = false
    @Published var peripheralName: String = "未连接"
    @Published var rssi: Int = 0
    @Published var deviceStatus: DeviceStatusSnapshot?
    @Published var logs: [ProxyLogEntry] = []
    @Published var lastAckMessage: String = ""

    @Published private(set) var remoteStatus = ""
    private var lastTransfer: UInt16?
    private var pendingRemote: (id: UInt16, label: String, note: String, bytes: Int, start: ContinuousClock.Instant)?
    private var central: CBCentralManager!
    private var peripheral: CBPeripheral?
    private var txChar: CBCharacteristic?
    private var rxChar: CBCharacteristic?

    private let settings: AppSettingsStore
    let gatewayAPI = GatewayAPI()

    private struct PendingRequest {
        var method: String = "GET"
        var path: String = "/"
        var contentType: String = ""
        var body = Data()
    }
    private var pendingReqs: [UInt16: PendingRequest] = [:]
    private var nextCmdId: UInt16 = 100
    private var writeContinuation: CheckedContinuation<Void, Never>?

    init(settings: AppSettingsStore) {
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

    func startScanning() {
        guard central.state == .poweredOn else { return }
        guard settings.backgroundBridgeEnabled else { return }
        if isConnected { return }
        isScanning = true
        central.scanForPeripherals(
            withServices: [Self.serviceUUID],
            options: [CBCentralManagerScanOptionAllowDuplicatesKey: false]
        )
    }

    func stopScanning() {
        central.stopScan()
        isScanning = false
    }

    func disconnect() {
        if let p = peripheral {
            central.cancelPeripheralConnection(p)
        }
        cleanupConnection()
    }

    func requestDeviceStatus() {
        guard isConnected else { return }
        let rid = allocCmdId()
        sendFrame(type: .getStatus, reqId: rid, seq: 0, payload: Data())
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

    func pushPhoto(_ epdBytes: Data, setStandby: Bool) async -> Bool {
        guard isConnected, let p = peripheral, rxChar != nil, p.canSendWriteWithoutResponse,
              epdBytes.count == 5000 else { return false }
        lastAckMessage = ""
        let rid = allocCmdId()
        let meta = #"{"standby":\#(setStandby ? 1 : 0)}"#
        lastTransfer = rid
        sendFrame(type: .pushPhotoBeg, reqId: rid, seq: 0, payload: Data(meta.utf8))

        let chunkCap = maxPayloadSize()
        var offset = 0
        var seq: UInt16 = 0
        while offset < epdBytes.count {
            guard await waitForWrite(p) else { return false }
            let end = min(offset + chunkCap, epdBytes.count)
            sendFrame(type: .pushPhotoDat, reqId: rid, seq: seq, payload: epdBytes[offset..<end])
            offset = end
            seq &+= 1
            if seq % 4 == 0 {
                try? await Task.sleep(nanoseconds: 18_000_000)
            }
        }
        guard await waitForWrite(p) else { return false }
        sendFrame(type: .pushPhotoEnd, reqId: rid, seq: seq, payload: Data())
        return true
    }

    func pushWiFiConfig(ssid: String, password: String, gatewayURL: String, token: String, netMode: Int) -> Bool {
        guard isConnected else { return false }
        var obj: [String: Any] = ["act": "upsert", "nmod": netMode]
        if !ssid.isEmpty { obj["ssid"] = ssid }
        if !password.isEmpty { obj["pass"] = password }
        if !gatewayURL.isEmpty { obj["gw"] = gatewayURL }
        if !token.isEmpty { obj["tok"] = token }
        guard let data = try? JSONSerialization.data(withJSONObject: obj) else { return false }
        let rid = allocCmdId()
        guard let p = peripheral, p.canSendWriteWithoutResponse, rxChar != nil,
              data.count <= min(359, maxPayloadSize()) else { return false }
        lastAckMessage = ""
        lastTransfer = rid
        sendFrame(type: .pushCfg, reqId: rid, seq: 0, payload: data)
        scheduleStatusRefresh()
        return true
    }

    func deleteWiFiProfile(ssid: String) -> Bool {
        guard isConnected, !ssid.isEmpty else { return false }
        let obj: [String: Any] = ["act": "delete", "ssid": ssid]
        guard let data = try? JSONSerialization.data(withJSONObject: obj) else { return false }
        let rid = allocCmdId()
        guard let p = peripheral, p.canSendWriteWithoutResponse, rxChar != nil,
              data.count <= min(359, maxPayloadSize()) else { return false }
        lastAckMessage = ""
        lastTransfer = rid
        sendFrame(type: .pushCfg, reqId: rid, seq: 0, payload: data)
        scheduleStatusRefresh()
        return true
    }

    func prioritizeWiFiProfile(ssid: String) -> Bool {
        guard isConnected, !ssid.isEmpty else { return false }
        let obj: [String: Any] = ["act": "prioritize", "ssid": ssid]
        guard let data = try? JSONSerialization.data(withJSONObject: obj) else { return false }
        let rid = allocCmdId()
        guard let p = peripheral, p.canSendWriteWithoutResponse, rxChar != nil,
              data.count <= min(359, maxPayloadSize()) else { return false }
        lastAckMessage = ""
        lastTransfer = rid
        sendFrame(type: .pushCfg, reqId: rid, seq: 0, payload: data)
        scheduleStatusRefresh()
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
        return sendRemotePayload(["cmd": "sync"], label: "REMOTE_SYNC", note: "触发墨水屏同步资源")
    }

    func sendRemoteOTA(version: String) -> Bool {
        return sendRemotePayload(["cmd": "ota", "version": version], label: "REMOTE_OTA", note: "触发墨水屏无线升级")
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
        let seconds = label == "REMOTE_SYNC" ? 120 : 15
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
        remoteStatus = "\(pending.note) · \(message)"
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

    private func sendFrameReliable(type: FrameType, reqId: UInt16, seq: UInt16, payload: Data) async {
        guard isConnected, let p = peripheral, let rx = rxChar else { return }
        let pkt = buildFrame(type: type, reqId: reqId, seq: seq, payload: payload)
        await withCheckedContinuation { (cont: CheckedContinuation<Void, Never>) in
            self.writeContinuation = cont
            p.writeValue(pkt, for: rx, type: .withResponse)
        }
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
            var req = PendingRequest()
            if let obj = try? JSONSerialization.jsonObject(with: payload) as? [String: Any] {
                req.method = (obj["m"] as? String) ?? "GET"
                req.path = (obj["p"] as? String) ?? "/"
                req.contentType = (obj["ct"] as? String) ?? ""
            }
            pendingReqs[reqId] = req

        case .reqBody:
            pendingReqs[reqId]?.body.append(payload)

        case .reqEnd:
            guard let req = pendingReqs.removeValue(forKey: reqId) else { return }
            Task { await executeForwardedHTTP(reqId: reqId, req: req) }

        case .statusRsp:
            if let snap = try? JSONDecoder().decode(DeviceStatusSnapshot.self, from: payload) {
                self.deviceStatus = snap
            }

        case .cmdAck:
            if let obj = try? JSONSerialization.jsonObject(with: payload) as? [String: Any] {
                let ok = (obj["ok"] as? Bool) ?? false
                let cmd = (obj["cmd"] as? String) ?? ""
                if pendingRemote?.id == reqId {
                    let phase = obj["phase"] as? String
                    if !ok || phase == "failed" || phase == "rejected" {
                        finishRemote(phase == "rejected" ? "设备拒绝了指令" : "设备执行失败", status: 409)
                    } else if phase == "applied" {
                        finishRemote("设备已执行", status: 200)
                        requestDeviceStatus()
                    } else if phase == "checking" {
                        finishRemote("正在检查更新，请在重启后核对上报版本", status: 202)
                    } else {
                        remoteStatus = "\(pendingRemote?.note ?? "") · 设备已收到，执行结果未确认"
                    }
                } else if lastTransfer == reqId && (cmd == "cfg" || cmd == "photo") {
                    let item = cmd == "cfg" ? "网络配置" : "图片"
                    lastAckMessage = ok ? "设备已收到\(item)" : "设备未能接收\(item)"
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
        do {
            let (status, body) = try await gatewayAPI.forwardRaw(
                baseURL: settings.normalizedBaseURL,
                token: settings.deviceToken,
                method: req.method,
                path: req.path,
                contentType: req.contentType,
                body: req.body.isEmpty ? nil : req.body
            )
            let useReliable = body.count > 16384 || req.path.contains("/ota/")
            let headJSON = #"{"s":\#(status),"len":\#(body.count)}"#
            if useReliable {
                await sendFrameReliable(type: .rspHead, reqId: reqId, seq: 0, payload: Data(headJSON.utf8))
            } else {
                sendFrame(type: .rspHead, reqId: reqId, seq: 0, payload: Data(headJSON.utf8))
            }

            let chunkCap = maxPayloadSize(reliable: useReliable)
            var offset = 0
            var seq: UInt16 = 0
            while offset < body.count {
                guard isConnected else { return }
                let end = min(offset + chunkCap, body.count)
                if useReliable {
                    await sendFrameReliable(type: .rspBody, reqId: reqId, seq: seq, payload: body[offset..<end])
                } else {
                    sendFrame(type: .rspBody, reqId: reqId, seq: seq, payload: body[offset..<end])
                    if seq % 5 == 0 {
                        try? await Task.sleep(nanoseconds: 15_000_000)
                    }
                }
                offset = end
                seq &+= 1
            }
            if useReliable {
                await sendFrameReliable(type: .rspEnd, reqId: reqId, seq: seq, payload: Data())
            } else {
                sendFrame(type: .rspEnd, reqId: reqId, seq: seq, payload: Data())
            }
            let ms = Int(Date().timeIntervalSince(t0) * 1000)
            appendLog(method: req.method, path: req.path, status: status, ms: ms, bytes: body.count, note: useReliable ? "ZeroTier 可靠传输" : "ZeroTier 转发")
        } catch {
            let errMsg = error.localizedDescription
            sendFrame(type: .rspErr, reqId: reqId, seq: 0, payload: Data(errMsg.prefix(120).utf8))
            let ms = Int(Date().timeIntervalSince(t0) * 1000)
            appendLog(method: req.method, path: req.path, status: 599, ms: ms, bytes: 0, note: errMsg)
        }
    }

    private func appendLog(method: String, path: String, status: Int, ms: Int, bytes: Int, note: String) {
        logs.insert(ProxyLogEntry(timestamp: Date(), method: method, path: path, statusCode: status, durationMs: ms, bytes: bytes, note: note), at: 0)
        if logs.count > 60 { logs.removeLast(logs.count - 60) }
    }

    private func cleanupConnection() {
        finishRemote("蓝牙已断开，执行结果未确认", status: 499)
        deviceStatus = nil
        lastTransfer = nil
        lastAckMessage = ""
        isConnected = false
        txChar = nil
        rxChar = nil
        peripheral = nil
        peripheralName = "未连接"
        rssi = 0
        pendingReqs.removeAll()
        if let cont = writeContinuation {
            writeContinuation = nil
            cont.resume()
        }
        if settings.backgroundBridgeEnabled && central.state == .poweredOn {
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
                if settings.backgroundBridgeEnabled { startScanning() }
            case .poweredOff:
                bluetoothStateText = "蓝牙未开启"
                cleanupConnection()
            case .unauthorized:
                bluetoothStateText = "缺少蓝牙权限"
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
            Task { @MainActor in
                self.peripheral = first
                first.delegate = self
                if first.state == .connected {
                    first.discoverServices([Self.serviceUUID])
                }
            }
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didDiscover peripheral: CBPeripheral, advertisementData: [String: Any], rssi RSSI: NSNumber) {
        Task { @MainActor in
            self.stopScanning()
            self.peripheral = peripheral
            self.peripheralName = peripheral.name ?? "ePaperHub"
            self.rssi = RSSI.intValue
            peripheral.delegate = self
            central.connect(peripheral, options: nil)
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
        Task { @MainActor in
            self.peripheralName = peripheral.name ?? "ePaperHub"
            peripheral.discoverServices([Self.serviceUUID])
            peripheral.readRSSI()
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didFailToConnect peripheral: CBPeripheral, error: Error?) {
        Task { @MainActor in
            self.cleanupConnection()
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didDisconnectPeripheral peripheral: CBPeripheral, error: Error?) {
        Task { @MainActor in
            self.cleanupConnection()
        }
    }
}

extension BLEBridgeManager: CBPeripheralDelegate {
    nonisolated func peripheral(_ peripheral: CBPeripheral, didReadRSSI RSSI: NSNumber, error: Error?) {
        Task { @MainActor in
            if error == nil { self.rssi = RSSI.intValue }
        }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didDiscoverServices error: Error?) {
        guard error == nil, let svcs = peripheral.services else { return }
        Task { @MainActor in
            guard peripheral === self.peripheral else { return }
            for svc in svcs where svc.uuid == Self.serviceUUID {
                peripheral.discoverCharacteristics([Self.txCharUUID, Self.rxCharUUID], for: svc)
            }
        }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didDiscoverCharacteristicsFor service: CBService, error: Error?) {
        guard error == nil, let chars = service.characteristics else { return }
        Task { @MainActor in
            for ch in chars {
                if ch.uuid == Self.txCharUUID {
                    self.txChar = ch
                    peripheral.setNotifyValue(true, for: ch)
                } else if ch.uuid == Self.rxCharUUID {
                    self.rxChar = ch
                }
            }
            if self.txChar != nil && self.rxChar != nil {
                self.isConnected = true
                try? await Task.sleep(nanoseconds: 200_000_000)
                self.requestDeviceStatus()
            }
        }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didWriteValueFor characteristic: CBCharacteristic, error: Error?) {
        Task { @MainActor in
            if let cont = self.writeContinuation {
                self.writeContinuation = nil
                cont.resume()
            }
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
