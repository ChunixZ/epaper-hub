import PhotosUI
import SwiftUI
import UniformTypeIdentifiers

struct RemoteView: View {
    @EnvironmentObject var settings: AppSettingsStore
    @EnvironmentObject var bridge: BLEBridgeManager

    // Remote Mode & Persistent Sticky Note State
    @State private var noteText: String = ""
    @State private var pinNoteToLock: Bool = true
    @State private var remoteTip: String = ""

    // Daily Lunar Calendar Cover State
    @State private var dailyCal: DailyCalendarInfo?
    @State private var dailyCalEnabled: Bool = true
    @State private var dailyCalCacheBuster: Int = 0
    @State private var pushingCal: Bool = false

    // Remote Book Upload, Morning Brief & Guest QR State
    @State private var showBookImporter: Bool = false
    @State private var uploadingBook: Bool = false
    @State private var pushingBrief: Bool = false
    @State private var qrMode: Int = 0 // 0=Wi-Fi, 1=URL/文本
    @State private var qrSSID: String = ""
    @State private var qrPass: String = ""
    @State private var qrText: String = ""
    @State private var pushingQR: Bool = false

    // Photo Push State
    @State private var selectedPhotoItem: PhotosPickerItem?
    @State private var sourceUIImage: UIImage?
    @State private var ditherPreview: UIImage?
    @State private var ditherBytes: Data?
    @State private var ditherAlgo: DitherAlgorithm = .atkinson
    @State private var invertPhoto: Bool = false
    @State private var contrast: Double = 1.18
    @State private var setAsStandby: Bool = false
    @State private var pushingPhoto: Bool = false
    @State private var photoFeedback: String = ""
    @State private var ditherTask: Task<Void, Never>?

    // Mi Home State (Optimistic + Async Per-Device Non-Blocking Control)
    @State private var mijiaDevices: [MijiaDeviceItem] = []
    @State private var loadingMijia: Bool = false
    @State private var mijiaError: String = ""
    @State private var busyDids: Set<String> = []
    @State private var showOfflineMijia: Bool = false

    // Oxford Dict State
    @State private var dictQuery: String = ""
    @State private var dictResults: [DictEntry] = []
    @State private var dictCount: Int = 0
    @State private var searchingDict: Bool = false
    @State private var addedWordTip: String = ""

    private let quickModes: [(Int, String, String)] = [
        (0, "时钟", "clock"),
        (1, "监控", "cpu"),
        (2, "语音", "mic"),
        (3, "阅读", "book"),
        (4, "单词", "character.book.closed"),
        (5, "相框", "photo"),
        (6, "设置", "gearshape"),
    ]

    var onlineMijia: [MijiaDeviceItem] { mijiaDevices.filter { $0.online } }
    var offlineMijia: [MijiaDeviceItem] { mijiaDevices.filter { !$0.online } }

    var body: some View {
        NavigationStack {
            List {
                // 0. Compact BLE Status Strip
                Section {
                    HStack(spacing: 10) {
                        Circle()
                            .fill(bridge.isConnected ? Color.green : Color.orange)
                            .frame(width: 9, height: 9)
                        if bridge.isConnected {
                            let bat = bridge.deviceStatus?.bat_pct.map { "电量 \($0)%" } ?? "已连接"
                            Text("蓝牙已连 · \(bat) · \(bridge.rssi) dBm")
                                .font(.caption)
                                .foregroundStyle(.secondary)
                        } else {
                            Text(bridge.isScanning ? "后台搜索墨水屏蓝牙中..." : "未连接墨水屏蓝牙")
                                .font(.caption)
                                .foregroundStyle(.secondary)
                        }
                        Spacer()
                        if bridge.isConnected {
                            Button {
                                _ = bridge.sendRemoteLock()
                            } label: {
                                Label("立即锁屏", systemImage: "lock.fill")
                                    .font(.caption.bold())
                            }
                            .buttonStyle(.borderedProminent)
                            .controlSize(.mini)
                        } else {
                            Button(bridge.isScanning ? "停止" : "重连") {
                                if bridge.isScanning { bridge.stopScanning() } else { bridge.startScanning() }
                            }
                            .buttonStyle(.bordered)
                            .controlSize(.mini)
                        }
                    }
                }

                // 1. Remote Mode Switch & Persistent Desktop Sticky Note
                Section("微雪 1.54 · 模式与便签") {
                    if !bridge.remoteStatus.isEmpty {
                        Text(bridge.remoteStatus).font(.callout)
                    }
                    ScrollView(.horizontal, showsIndicators: false) {
                        HStack(spacing: 8) {
                            ForEach(quickModes, id: \.0) { id, label, icon in
                                Button {
                                    _ = bridge.sendRemoteMode(id)
                                } label: {
                                    VStack(spacing: 4) {
                                        Image(systemName: icon).font(.callout)
                                        Text(label).font(.caption2)
                                    }
                                    .frame(width: 48, height: 46)
                                }
                                .buttonStyle(.bordered)
                                .disabled(!bridge.isConnected)
                            }
                        }
                        .padding(.vertical, 2)
                    }

                    HStack(spacing: 8) {
                        Button {
                            _ = bridge.sendRemoteSync()
                        } label: {
                            Label("同步资源", systemImage: "arrow.triangle.2.circlepath")
                                .font(.caption.bold())
                                .frame(maxWidth: .infinity)
                        }
                        .buttonStyle(.bordered)
                        .controlSize(.small)
                        .disabled(!bridge.isConnected)

                        Button {
                            showBookImporter = true
                        } label: {
                            Label(uploadingBook ? "上传中" : "传电子书", systemImage: "doc.badge.plus")
                                .font(.caption.bold())
                                .frame(maxWidth: .infinity)
                        }
                        .buttonStyle(.bordered)
                        .controlSize(.small)
                        .disabled(uploadingBook)
                    }

                    HStack(spacing: 8) {
                        TextField("输入桌面便签/提醒（支持固定在锁屏底部）...", text: $noteText)
                            .submitLabel(.send)
                            .onSubmit { pushStickyNote() }
                        Button {
                            if let clip = UIPasteboard.general.string, !clip.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
                                noteText = clip.trimmingCharacters(in: .whitespacesAndNewlines)
                            }
                        } label: {
                            Image(systemName: "doc.on.clipboard")
                        }
                        .buttonStyle(.bordered)
                        .controlSize(.small)
                        Button("推送") {
                            pushStickyNote()
                        }
                        .buttonStyle(.borderedProminent)
                        .controlSize(.small)
                        .disabled(!bridge.isConnected || noteText.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
                    }

                    HStack {
                        Toggle("固定至锁屏封面底部", isOn: $pinNoteToLock)
                            .font(.caption)
                        Button("清除") {
                            _ = bridge.clearDesktopNote()
                        }
                        .buttonStyle(.bordered)
                        .controlSize(.mini)
                        .disabled(!bridge.isConnected)
                    }

                    if bridge.lastAckMessage.contains("图片") {
                        Text(bridge.lastAckMessage).font(.caption)
                    }
                    if !remoteTip.isEmpty {
                        Text(remoteTip).font(.caption).foregroundStyle(.secondary)
                    }
                }

                // 2. Daily Tear-Off Lunar Calendar Cover
                DisclosureGroup("每日农历撕页日历封面") {
                    HStack(spacing: 14) {
                        let previewURL = URL(string: "\(settings.normalizedBaseURL)/api/admin/daily/calendar.png?v=\(dailyCalCacheBuster)")
                        AsyncImage(url: previewURL) { phase in
                            switch phase {
                            case .success(let image):
                                image
                                    .interpolation(.none)
                                    .resizable()
                                    .frame(width: 96, height: 96)
                                    .clipShape(RoundedRectangle(cornerRadius: 6))
                                    .overlay(RoundedRectangle(cornerRadius: 6).stroke(Color.primary.opacity(0.25), lineWidth: 1))
                            default:
                                RoundedRectangle(cornerRadius: 6)
                                    .fill(Color(white: 0.94))
                                    .frame(width: 96, height: 96)
                                    .overlay(Image(systemName: "calendar").font(.title2).foregroundStyle(.secondary))
                            }
                        }

                        VStack(alignment: .leading, spacing: 5) {
                            if let cal = dailyCal {
                                Text("\(cal.date ?? "") \(cal.weekday ?? "")").font(.subheadline.bold())
                                Text("\(cal.lunar_text ?? "") · \(cal.ganzhi ?? "")\(cal.zodiac ?? "")年")
                                    .font(.caption)
                                    .foregroundStyle(.secondary)
                                if let g = cal.good {
                                    Text("宜 \(g)").font(.caption2).foregroundStyle(.green)
                                }
                            } else {
                                Text("今日撕页日历").font(.subheadline.bold())
                                Text("每天凌晨自动更新为当日农历与宜忌").font(.caption2).foregroundStyle(.secondary)
                            }
                            HStack(spacing: 6) {
                                Button {
                                    Task { await pushDailyCalToEPaper() }
                                } label: {
                                    Label(pushingCal ? "推送中" : "推送日历", systemImage: "calendar.badge.clock")
                                        .font(.caption.bold())
                                        .frame(maxWidth: .infinity)
                                }
                                .buttonStyle(.borderedProminent)
                                .controlSize(.small)
                                .disabled(!bridge.isConnected || pushingCal)

                                Button {
                                    Task { await pushMorningBriefToEPaper() }
                                } label: {
                                    Label(pushingBrief ? "生成中" : "推早报", systemImage: "sun.horizon.fill")
                                        .font(.caption.bold())
                                }
                                .buttonStyle(.bordered)
                                .controlSize(.small)
                                .disabled(!bridge.isConnected || pushingBrief)
                            }
                        }
                    }
                    .padding(.vertical, 3)

                    Toggle("每日自动作为默认锁屏封面", isOn: $dailyCalEnabled)
                        .font(.subheadline)
                        .onChange(of: dailyCalEnabled) { newVal in
                            Task { try? await bridge.gatewayAPI.toggleDailyCalendar(baseURL: settings.normalizedBaseURL, enabled: newVal) }
                        }
                }

                // 3. 0.5s BLE Direct Photo Push (3 Dithering Modes + Invert)
                Section("相册一键直推墨水屏 (200×200 1-bit)") {
                    HStack(spacing: 14) {
                        ZStack {
                            RoundedRectangle(cornerRadius: 10)
                                .fill(Color(white: 0.94))
                                .frame(width: 108, height: 108)
                                .overlay(RoundedRectangle(cornerRadius: 10).stroke(Color.primary.opacity(0.25), lineWidth: 1.5))
                            if let pv = ditherPreview {
                                Image(uiImage: pv)
                                    .interpolation(.none)
                                    .resizable()
                                    .frame(width: 100, height: 100)
                                    .clipShape(RoundedRectangle(cornerRadius: 6))
                            } else {
                                VStack(spacing: 6) {
                                    Image(systemName: "photo.badge.plus").font(.title2)
                                    Text("200×200").font(.caption2)
                                }
                                .foregroundStyle(.secondary)
                            }
                        }

                        VStack(alignment: .leading, spacing: 8) {
                            PhotosPicker(selection: $selectedPhotoItem, matching: .images) {
                                Label("从相册选图", systemImage: "photo.on.rectangle")
                                    .frame(maxWidth: .infinity)
                            }
                            .buttonStyle(.bordered)

                            Button {
                                Task { await pushPhotoNow() }
                            } label: {
                                Label(pushingPhoto ? "传输中..." : "发送至微雪", systemImage: "bolt.horizontal.fill")
                                    .frame(maxWidth: .infinity)
                            }
                            .buttonStyle(.borderedProminent)
                            .disabled(ditherBytes == nil || !bridge.isConnected || pushingPhoto)
                        }
                    }
                    .padding(.vertical, 4)

                    if sourceUIImage != nil {
                        Picker("抖动算法", selection: $ditherAlgo) {
                            ForEach(DitherAlgorithm.allCases) { algo in
                                Text(algo.rawValue).tag(algo)
                            }
                        }
                        .pickerStyle(.segmented)
                        .onChange(of: ditherAlgo) { _ in recomputeDither() }

                        VStack(alignment: .leading, spacing: 4) {
                            HStack {
                                Text("对比度").font(.caption)
                                Spacer()
                                Text(String(format: "%.2f", contrast)).font(.caption.monospacedDigit())
                            }
                            Slider(value: $contrast, in: 0.7...2.0, step: 0.05) { _ in
                                recomputeDither()
                            }
                        }
                        Toggle("黑白反色", isOn: $invertPhoto)
                            .onChange(of: invertPhoto) { _ in recomputeDither() }
                        Toggle("同时设为关机/锁屏待机封面", isOn: $setAsStandby)
                        Toggle("连上树莓派时顺带备份至相册", isOn: $settings.backupPhotoToPi)
                    }
                    if !photoFeedback.isEmpty {
                        Text(photoFeedback).font(.caption).foregroundStyle(.green)
                    }
                }

                // 4. Guest Wi-Fi / URL QR Code 0.5s Push
                DisclosureGroup("访客 Wi-Fi / 二维码名片一键上屏") {
                    Picker("类型", selection: $qrMode) {
                        Text("访客 Wi-Fi 码").tag(0)
                        Text("网址 / 名片文本").tag(1)
                    }
                    .pickerStyle(.segmented)

                    if qrMode == 0 {
                        TextField("Wi-Fi 名称 (SSID)", text: $qrSSID)
                            .textInputAutocapitalization(.never)
                            .autocorrectionDisabled()
                        SecureField("Wi-Fi 密码（开放网络可留空）", text: $qrPass)
                            .textInputAutocapitalization(.never)
                            .autocorrectionDisabled()
                    } else {
                        TextField("输入网址或联系方式文本...", text: $qrText)
                            .textInputAutocapitalization(.never)
                            .autocorrectionDisabled()
                    }

                    Button {
                        Task { await pushQRCodeNow() }
                    } label: {
                        Label(pushingQR ? "生成推送中..." : "生成并发送至微雪", systemImage: "qrcode")
                            .frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.borderedProminent)
                    .controlSize(.small)
                    .disabled(!bridge.isConnected || pushingQR || (qrMode == 0 ? qrSSID.trimmingCharacters(in: .whitespaces).isEmpty : qrText.trimmingCharacters(in: .whitespaces).isEmpty))
                }

                // 5. Mi Home Smart Control (Online First + Offline Collapsed)
                Section {
                    if !mijiaError.isEmpty {
                        Text(mijiaError).font(.caption).foregroundStyle(.red)
                    }
                    if mijiaDevices.isEmpty {
                        Text("下拉或点击右上角刷新加载米家设备").font(.caption).foregroundStyle(.secondary)
                    } else {
                        ForEach(onlineMijia) { dev in
                            MijiaRowView(device: dev, isBusy: busyDids.contains(dev.did)) { power, bri, ct in
                                sendMijiaControlAsync(did: dev.did, power: power, brightness: bri, colorTemp: ct)
                            }
                        }
                        if !offlineMijia.isEmpty {
                            DisclosureGroup("离线设备 (\(offlineMijia.count))", isExpanded: $showOfflineMijia) {
                                ForEach(offlineMijia) { dev in
                                    MijiaRowView(device: dev, isBusy: false) { _, _, _ in }
                                }
                            }
                            .font(.caption)
                            .foregroundStyle(.secondary)
                        }
                    }
                } header: {
                    HStack {
                        Text("小米米家快捷遥控")
                        Spacer()
                        Button(loadingMijia ? "刷新中" : "刷新") {
                            Task { await loadMijia() }
                        }
                        .font(.caption)
                        .disabled(loadingMijia)
                    }
                }

                // 6. Offline Oxford Dictionary Lookup (32,200 entries on Pi)
                DisclosureGroup("牛津英汉大词典 (树莓派 3.2 万词)") {
                    HStack {
                        TextField("输入英文或中文查词...", text: $dictQuery)
                            .textInputAutocapitalization(.never)
                            .autocorrectionDisabled()
                            .onSubmit { Task { await searchDict() } }
                        Button(searchingDict ? "查询中" : "查词") {
                            Task { await searchDict() }
                        }
                        .buttonStyle(.borderedProminent)
                        .controlSize(.small)
                        .disabled(dictQuery.trimmingCharacters(in: .whitespaces).isEmpty || searchingDict)
                    }
                    if !addedWordTip.isEmpty {
                        Text(addedWordTip).font(.caption).foregroundStyle(.green)
                    }
                    ForEach(dictResults) { item in
                        VStack(alignment: .leading, spacing: 4) {
                            HStack {
                                Text(item.word).font(.headline)
                                if let ph = item.phonetic, !ph.isEmpty {
                                    Text("/\(ph)/").font(.caption).foregroundStyle(.secondary)
                                }
                                Spacer()
                                Button("+ 词库") {
                                    Task { await addToVocab(item) }
                                }
                                .buttonStyle(.bordered)
                                .controlSize(.mini)
                            }
                            if let tr = item.translation, !tr.isEmpty {
                                Text(tr.replacingOccurrences(of: "\\n", with: "；"))
                                    .font(.subheadline)
                            }
                        }
                        .padding(.vertical, 2)
                    }
                }
            }
            .navigationTitle("内容")
            .refreshable {
                await loadMijia()
                await loadDailyCal()
                if bridge.isConnected { bridge.requestDeviceStatus() }
            }
            .onChange(of: selectedPhotoItem) { newItem in
                Task { await loadPickedPhoto(newItem) }
            }
            .fileImporter(
                isPresented: $showBookImporter,
                allowedContentTypes: [.plainText, UTType(filenameExtension: "epub") ?? .data],
                allowsMultipleSelection: false
            ) { result in
                Task { await handleBookImport(result) }
            }
            .task {
                await loadMijia()
                await loadDailyCal()
            }
        }
    }

    private func pushStickyNote() {
        let text = noteText.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty else { return }
        remoteTip = ""
        _ = bridge.sendDesktopNote(title: "桌面便签", body: text, pin: pinNoteToLock)
    }

    private func loadDailyCal() async {
        if let info = try? await bridge.gatewayAPI.fetchDailyCalendar(baseURL: settings.normalizedBaseURL) {
            dailyCal = info
            dailyCalEnabled = info.enabled
            dailyCalCacheBuster += 1
        }
    }

    private func pushDailyCalToEPaper() async {
        pushingCal = true
        do {
            let bytes = try await bridge.gatewayAPI.downloadDailyCalendarEpimg(baseURL: settings.normalizedBaseURL, token: settings.deviceToken)
            let ok = await bridge.pushPhoto(bytes, setStandby: true)
            remoteTip = ok ? "图片已发送，请核对微雪屏幕" : "蓝牙推送失败，请检查连接"
        } catch {
            remoteTip = "拉取今日日历失败：\(error.localizedDescription)"
        }
        pushingCal = false
    }

    private func pushMorningBriefToEPaper() async {
        pushingBrief = true
        do {
            let bytes = try await bridge.gatewayAPI.downloadMorningBriefEpimg(baseURL: settings.normalizedBaseURL, token: settings.deviceToken)
            let ok = await bridge.pushPhoto(bytes, setStandby: false)
            remoteTip = ok ? "图片已发送，请核对微雪屏幕" : "蓝牙推送失败，请检查连接"
        } catch {
            remoteTip = "生成早报失败：\(error.localizedDescription)"
        }
        pushingBrief = false
    }

    private func pushQRCodeNow() async {
        pushingQR = true
        let payload: String
        let caption: String
        if qrMode == 0 {
            let s = qrSSID.trimmingCharacters(in: .whitespaces)
            let p = qrPass
            payload = p.isEmpty ? "WIFI:T:nopass;S:\(s);;" : "WIFI:T:WPA;S:\(s);P:\(p);;"
            caption = "WiFi: \(s)"
        } else {
            let t = qrText.trimmingCharacters(in: .whitespacesAndNewlines)
            payload = t
            caption = String(t.prefix(18))
        }
        if let res = ImageDitherer.generateQR(payload: payload, caption: caption) {
            let ok = await bridge.pushPhoto(res.epdBytes, setStandby: false)
            remoteTip = ok ? "图片已发送，请核对微雪屏幕" : "蓝牙推送失败，请检查连接"
        } else {
            remoteTip = "二维码生成失败"
        }
        pushingQR = false
    }

    private func handleBookImport(_ result: Result<[URL], Error>) async {
        guard case .success(let urls) = result, let url = urls.first else { return }
        let scoped = url.startAccessingSecurityScopedResource()
        defer { if scoped { url.stopAccessingSecurityScopedResource() } }
        uploadingBook = true
        do {
            let data = try Data(contentsOf: url)
            try await bridge.gatewayAPI.uploadEBook(baseURL: settings.normalizedBaseURL, filename: url.lastPathComponent, data: data)
            remoteTip = "电子书「\(url.lastPathComponent)」已上传至树莓派 ✓（点「同步资源」即可拉入墨水屏）"
        } catch {
            remoteTip = "上传电子书失败：\(error.localizedDescription)"
        }
        uploadingBook = false
    }

    private func loadPickedPhoto(_ item: PhotosPickerItem?) async {
        guard let item else { return }
        if let data = try? await item.loadTransferable(type: Data.self),
           let img = UIImage(data: data) {
            sourceUIImage = img
            photoFeedback = ""
            recomputeDither()
        }
    }

    private func recomputeDither() {
        guard let src = sourceUIImage else { return }
        let c = contrast
        let algo = ditherAlgo
        let inv = invertPhoto
        ditherTask?.cancel()
        ditherTask = Task.detached(priority: .userInitiated) {
            let res = ImageDitherer.convert(src, contrast: c, algorithm: algo, invert: inv)
            if Task.isCancelled { return }
            await MainActor.run {
                if let res {
                    ditherBytes = res.epdBytes
                    ditherPreview = res.preview
                }
            }
        }
    }

    private func pushPhotoNow() async {
        guard let bytes = ditherBytes else { return }
        pushingPhoto = true
        photoFeedback = ""
        let ok = await bridge.pushPhoto(bytes, setStandby: setAsStandby)
        if ok {
            photoFeedback = "图片已发送，请核对微雪屏幕"
            if settings.backupPhotoToPi, let pv = ditherPreview, let png = pv.pngData() {
                let baseURL = settings.normalizedBaseURL
                Task.detached(priority: .utility) {
                    try? await bridge.gatewayAPI.uploadPhotoBackup(baseURL: baseURL, pngData: png)
                }
            }
        } else {
            photoFeedback = "蓝牙推送失败，请确认设备已连接"
        }
        pushingPhoto = false
    }

    private func loadMijia() async {
        loadingMijia = true
        mijiaError = ""
        do {
            mijiaDevices = try await bridge.gatewayAPI.fetchMijiaDevices(baseURL: settings.normalizedBaseURL)
        } catch {
            mijiaError = "加载失败：\(error.localizedDescription)"
        }
        loadingMijia = false
    }

    private func sendMijiaControlAsync(did: String, power: Bool?, brightness: Int?, colorTemp: Int?) {
        guard let idx = mijiaDevices.firstIndex(where: { $0.did == did }) else { return }
        let prev = mijiaDevices[idx]

        if let p = power { mijiaDevices[idx].on = p }
        if let b = brightness { mijiaDevices[idx].brightness = b }
        if let c = colorTemp { mijiaDevices[idx].color_temp = c }
        var parts: [String] = []
        if let on = mijiaDevices[idx].on { parts.append(on ? "开" : "关") }
        if let b = mijiaDevices[idx].brightness, mijiaDevices[idx].on == true { parts.append("亮度 \(b)%") }
        if let c = mijiaDevices[idx].color_temp, mijiaDevices[idx].on == true { parts.append("\(c)K") }
        if !parts.isEmpty { mijiaDevices[idx].summary = parts.joined(separator: " · ") }

        busyDids.insert(did)
        mijiaError = ""
        let baseURL = settings.normalizedBaseURL

        Task {
            defer { busyDids.remove(did) }
            do {
                try await bridge.gatewayAPI.controlMijia(baseURL: baseURL, did: did, power: power, brightness: brightness, colorTemp: colorTemp)
            } catch {
                if let curIdx = mijiaDevices.firstIndex(where: { $0.did == did }) {
                    mijiaDevices[curIdx] = prev
                }
                mijiaError = "控制失败：\(error.localizedDescription)"
            }
        }
    }

    private func searchDict() async {
        let q = dictQuery.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !q.isEmpty else { return }
        searchingDict = true
        addedWordTip = ""
        do {
            let res = try await bridge.gatewayAPI.lookupDictionary(baseURL: settings.normalizedBaseURL, query: q)
            dictResults = res.results ?? []
            dictCount = res.dict_count ?? 0
        } catch {
            addedWordTip = "查词失败：\(error.localizedDescription)"
        }
        searchingDict = false
    }

    private func addToVocab(_ entry: DictEntry) async {
        do {
            try await bridge.gatewayAPI.addWordToVocab(baseURL: settings.normalizedBaseURL, entry: entry)
            addedWordTip = "已将「\(entry.word)」加入墨水屏牛津词库 ✓"
        } catch {
            addedWordTip = "加入失败：\(error.localizedDescription)"
        }
    }
}

private struct MijiaRowView: View {
    let device: MijiaDeviceItem
    let isBusy: Bool
    let onControl: (Bool?, Int?, Int?) -> Void

    @State private var bri: Double
    @State private var ct: Double

    init(device: MijiaDeviceItem, isBusy: Bool, onControl: @escaping (Bool?, Int?, Int?) -> Void) {
        self.device = device
        self.isBusy = isBusy
        self.onControl = onControl
        _bri = State(initialValue: Double(device.brightness ?? 50))
        _ct = State(initialValue: Double(device.color_temp ?? 4000))
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack {
                VStack(alignment: .leading, spacing: 2) {
                    HStack(spacing: 6) {
                        Circle()
                            .fill(device.online ? Color.green : Color.gray.opacity(0.5))
                            .frame(width: 8, height: 8)
                        Text(device.name).font(.subheadline.bold())
                        if isBusy {
                            ProgressView().controlSize(.mini)
                        }
                    }
                    Text("\(device.summary ?? (device.online ? "在线" : "离线")) · \(device.localip ?? "")")
                        .font(.caption2)
                        .foregroundStyle(.secondary)
                }
                Spacer()
                if device.online {
                    Toggle("", isOn: Binding(
                        get: { device.on ?? false },
                        set: { newVal in onControl(newVal, nil, nil) }
                    ))
                    .labelsHidden()
                }
            }

            if device.online && (device.on ?? false) && (device.has_brightness ?? false) {
                HStack {
                    Image(systemName: "sun.max").font(.caption2).foregroundStyle(.secondary)
                    Slider(value: $bri, in: 1...100, step: 5) { editing in
                        if !editing { onControl(nil, Int(bri), nil) }
                    }
                    Text("\(Int(bri))%").font(.caption2.monospacedDigit()).frame(width: 34)
                }
            }
            if device.online && (device.on ?? false) && (device.has_color_temp ?? false) {
                let lo = Double(device.ct_min ?? 2700)
                let hi = Double(device.ct_max ?? 6500)
                HStack {
                    Image(systemName: "thermometer.sun").font(.caption2).foregroundStyle(.secondary)
                    Slider(value: $ct, in: lo...hi, step: 100) { editing in
                        if !editing { onControl(nil, nil, Int(ct)) }
                    }
                    Text("\(Int(ct))K").font(.caption2.monospacedDigit()).frame(width: 44)
                }
            }
        }
        .padding(.vertical, 3)
    }
}
