import SwiftUI

struct RemoteView: View {
    @EnvironmentObject private var gatewayStore: GatewayStore
    @EnvironmentObject var navigation: CompanionNavigation
    @EnvironmentObject var settings: AppSettingsStore
    @EnvironmentObject var bridge: BLEBridgeManager

    // Remote Mode & Persistent Sticky Note State
    @State private var noteText: String = ""
    @State private var pinNoteToLock: Bool = true
    @State private var pushingX4Note: Bool = false
    @State private var x4NoteFeedback: String = ""

    // Daily Lunar Calendar Cover State
    @State private var dailyCal: DailyCalendarInfo?
    @State private var dailyCalEnabled = false
    @State private var savingCalendar = false
    @State private var calendarError = ""
    @State private var dailyCalCacheBuster: Int = 0
    @State private var pushingCal: Bool = false

    // Morning Brief & Guest QR State
    @State private var pushingBrief: Bool = false
    @State private var qrMode: Int = 0 // 0=Wi-Fi, 1=URL/文本
    @State private var qrSSID: String = ""
    @State private var qrPass: String = ""
    @State private var qrText: String = ""
    @State private var pushingQR: Bool = false

    @StateObject private var photoDraft = PhotoDraft()
    @StateObject private var library = BookLibrary()
    @State private var calendarResult: PhotoResult?
    @State private var briefResult: PhotoResult?
    @State private var qrResult: PhotoResult?

    var body: some View {
        NavigationStack(path: $navigation.contentPath) {
            List {
                Section("内容与创作") {
                    ForEach(ContentTool.allCases, id: \.self) { tool in toolLink(tool) }
                }
                pushSection
            }
            .navigationTitle("内容")
            .navigationBarTitleDisplayMode(.inline)
            .navigationDestination(for: ContentTool.self) { tool in
                editor(tool).navigationTitle(tool.rawValue)
            }
            .refreshable {
                if bridge.isConnected { bridge.requestDeviceStatus() }
            }
        }
        .task(id: settings.normalizedBaseURL) { library.selectGateway(settings.normalizedBaseURL) }
    }

    private func toolLink(_ tool: ContentTool) -> some View {
        NavigationLink(value: tool) { Label(tool.rawValue, systemImage: tool.icon) }
    }

    @ViewBuilder
    private func editor(_ tool: ContentTool) -> some View {
        switch tool {
        case .photo: PhotoEditor(draft: photoDraft)
        case .note: noteEditor
        case .qr: qrEditor
        case .calendar: calendarEditor
        case .books: BookLibraryView(library: library)
        }
    }

    private var pushSection: some View {
        Section("每日内容 · 发送至微雪 1.54") {
            AdaptiveRow {
                Label(bridge.connectionTitle, systemImage: "dot.radiowaves.left.and.right")
                    .font(.subheadline).foregroundStyle(.secondary)
                Spacer()
                ConnectionButton()
            }
            Button { Task { await pushDailyCalToEPaper() } } label: {
                Label(pushingCal ? "推送中…" : "发送今日日历", systemImage: "calendar")
            }.disabled(!bridge.isConnected || pushingCal)
            Button { Task { await pushMorningBriefToEPaper() } } label: {
                Label(pushingBrief ? "推送中…" : "发送今日早报", systemImage: "sun.horizon")
            }.disabled(!bridge.isConnected || pushingBrief)
            remoteStatus
            transferFeedback("日历", calendarResult)
            transferFeedback("早报", briefResult)
        }
    }

    @ViewBuilder
    private var remoteStatus: some View {
        if !bridge.remoteStatus.isEmpty {
            Text(bridge.remoteStatus).font(.footnote).foregroundStyle(.secondary)
        }
    }

    private var noteEditor: some View {
        Form {
            WaveshareTargetSection()
            Section("便签内容") {
                TextField("输入便签或提醒", text: $noteText, axis: .vertical)
                    .lineLimit(3...10)
                Button {
                    if let clip = UIPasteboard.general.string, !clip.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
                        noteText = clip.trimmingCharacters(in: .whitespacesAndNewlines)
                    }
                } label: {
                    Label("从剪贴板粘贴", systemImage: "doc.on.clipboard")
                }
                Toggle("固定到锁屏底部", isOn: $pinNoteToLock)
            }
            Section {
                Button("发送至微雪（蓝牙）", action: pushStickyNote)
                    .disabled(!bridge.isConnected || noteText.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
                Button(pushingX4Note ? "正在推送至 X4…" : "经网关发送至 Xteink X4（最多 32 字）") {
                    Task { await pushX4StickyNote() }
                }
                .disabled(pushingX4Note || noteText.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
                Button("清除微雪屏幕便签", role: .destructive) { _ = bridge.clearDesktopNote() }
                    .disabled(!bridge.isConnected)
                if !x4NoteFeedback.isEmpty {
                    Text(x4NoteFeedback).font(.footnote).foregroundStyle(.secondary)
                }
                remoteStatus
            }
        }
    }

    private var qrEditor: some View {
        Form {
            WaveshareTargetSection()
            Picker("类型", selection: $qrMode) {
                Text("访客 Wi-Fi 码").tag(0)
                Text("网址 / 名片文本").tag(1)
            }
            .pickerStyle(.menu)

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
            transferFeedback("二维码", qrResult)
        }
    }

    private var calendarEditor: some View {
        Form {
            WaveshareTargetSection()
            AdaptiveRow {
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
                }
            }
            if !calendarError.isEmpty {
                Text(calendarError).font(.footnote).foregroundStyle(.red)
            }
            Toggle("每日自动作为锁屏封面", isOn: Binding(
                get: { dailyCalEnabled },
                set: { enabled in Task { await saveCalendar(enabled) } }
            ))
            .disabled(dailyCal == nil || savingCalendar)
            Button(pushingCal ? "推送中…" : "发送今日日历至微雪") { Task { await pushDailyCalToEPaper() } }
                .disabled(!bridge.isConnected || pushingCal)
            transferFeedback("日历", calendarResult)
        }
        .task(id: settings.normalizedBaseURL) { await loadDailyCal() }
        .refreshable { await loadDailyCal() }
    }

    private func pushStickyNote() {
        let text = noteText.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty else { return }
        _ = bridge.sendDesktopNote(title: "桌面便签", body: text, pin: pinNoteToLock)
    }

    private func pushX4StickyNote() async {
        let text = noteText.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty, !pushingX4Note else { return }
        pushingX4Note = true
        x4NoteFeedback = ""
        defer { pushingX4Note = false }
        do {
            try await gatewayStore.api.pushX4Note(baseURL: settings.normalizedBaseURL, note: text)
            x4NoteFeedback = "已通过网关推送至 X4 看板 ✓"
        } catch {
            x4NoteFeedback = "X4 推送失败：\(GatewayError.describe(error))"
        }
    }

    private func loadDailyCal() async {
        let base = settings.normalizedBaseURL
        dailyCal = nil
        calendarError = ""
        do {
            let info = try await gatewayStore.api.fetchDailyCalendar(baseURL: base)
            guard !Task.isCancelled, base == settings.normalizedBaseURL else { return }
            dailyCal = info
            dailyCalEnabled = info.enabled
            dailyCalCacheBuster += 1
        } catch {
            if !Task.isCancelled { calendarError = GatewayError.describe(error) }
        }
    }

    private func saveCalendar(_ enabled: Bool) async {
        guard !savingCalendar else { return }
        savingCalendar = true
        defer { savingCalendar = false }
        let base = settings.normalizedBaseURL
        do {
            try await gatewayStore.api.toggleDailyCalendar(baseURL: base, enabled: enabled)
            guard base == settings.normalizedBaseURL else { return }
            dailyCalEnabled = enabled
            calendarError = ""
        } catch {
            calendarError = GatewayError.describe(error)
        }
    }

    @ViewBuilder
    private func transferFeedback(_ name: String, _ result: PhotoResult?) -> some View {
        if let result {
            Text("\(name) · \(result.message)")
                .font(.caption)
                .foregroundStyle(result == .received ? Color.secondary : .red)
        }
    }

    private func pushDailyCalToEPaper() async {
        pushingCal = true
        calendarResult = nil
        let base = settings.normalizedBaseURL
        let token = settings.deviceToken
        calendarResult = await bridge.pushPhoto(setStandby: true) {
            try await gatewayStore.api.downloadDailyCalendarEpimg(baseURL: base, token: token)
        }
        pushingCal = false
    }

    private func pushMorningBriefToEPaper() async {
        pushingBrief = true
        briefResult = nil
        let base = settings.normalizedBaseURL
        let token = settings.deviceToken
        briefResult = await bridge.pushPhoto(setStandby: false) {
            try await gatewayStore.api.downloadMorningBriefEpimg(baseURL: base, token: token)
        }
        pushingBrief = false
    }

    private func pushQRCodeNow() async {
        pushingQR = true
        qrResult = nil
        let payload: String
        let caption: String
        if qrMode == 0 {
            let s = qrSSID.trimmingCharacters(in: .whitespaces)
            payload = WiFiQRFormatter.payload(ssid: s, password: qrPass)
            caption = "WiFi: \(s)"
        } else {
            let t = qrText.trimmingCharacters(in: .whitespacesAndNewlines)
            payload = t
            caption = String(t.prefix(18))
        }
        qrResult = await bridge.pushPhoto(setStandby: false) {
            let bytes = await Task.detached(priority: .userInitiated) {
                ImageDitherer.generateQR(payload: payload, caption: caption)?.epdBytes
            }.value
            guard let bytes else { throw PhotoResult.preparationFailed("二维码生成失败") }
            return bytes
        }
        pushingQR = false
    }
}
