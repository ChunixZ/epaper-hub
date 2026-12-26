import AVFoundation
import Charts
import Speech
import SwiftUI

struct AIView: View {
    @EnvironmentObject private var gatewayStore: GatewayStore
    @EnvironmentObject var settings: AppSettingsStore
    @EnvironmentObject var bridge: BLEBridgeManager

    @StateObject private var speech = AISpeechRecognizer()
    @StateObject private var speaker = AITTSPlayer()

    @StateObject private var chat = AIConversation()
    @State private var inputText: String = ""
    @State private var sending: Bool = false
    @State private var autoPushToEPaper: Bool = false

    @State private var overview: AIOverviewResponse?
    @State private var availableModels: [String] = []
    @State private var loadingModels: Bool = false
    @State private var showUsageSheet: Bool = false
    @State private var toastTip: String = ""
    @State private var sentExcerpt = false

    private var busy: Bool { sending || chat.pendingAction != nil }

    private func pushReply(_ text: String, pin: Bool) {
        var preview = ""
        for character in text {
            if preview.utf8.count + character.utf8.count > 192 { break }
            preview.append(character)
        }
        sentExcerpt = preview != text
        if sentExcerpt { preview += "…" }
        _ = bridge.sendDesktopNote(title: pin ? "AI 便签" : "AI 回复", body: preview, pin: pin)
        toastTip = (sentExcerpt ? "仅发送开头 · " : "") + bridge.remoteStatus
    }

    private let quickPrompts: [(String, String)] = [
        ("🏠 室内温湿度", "查询一下家里现在的室内温湿度和墨水屏电量"),
        ("💡 打开台灯", "帮我打开台灯"),
        ("🌙 关闭台灯", "帮我关闭台灯"),
        ("📖 查单词", "帮我查一下 ephemeral 的音标和中文意思"),
    ]

    var body: some View {
        NavigationStack {
            VStack(spacing: 0) {
                // 1. Top Model & Usage Pill Strip
                HStack(spacing: 8) {
                    Menu {
                        if availableModels.isEmpty {
                            Button("加载可用模型列表...") {
                                Task { await loadAvailableModels() }
                            }
                        } else {
                            ForEach(availableModels, id: \.self) { mdl in
                                Button {
                                    Task { await perform(.selectModel(mdl)) }
                                } label: {
                                    if mdl == chat.selectedModel {
                                        Label(mdl, systemImage: "checkmark")
                                    } else {
                                        Text(mdl)
                                    }
                                }
                            }
                        }
                    } label: {
                        HStack(spacing: 5) {
                            Image(systemName: "sparkles")
                                .font(.caption)
                            Text(chat.selectedModel.isEmpty ? (overview?.model ?? "默认模型") : chat.selectedModel)
                                .font(.caption.bold())
                                .lineLimit(1)
                            Image(systemName: "chevron.down")
                                .font(.caption2)
                        }
                        .padding(.horizontal, 10)
                        .padding(.vertical, 6)
                        .background(Color(.secondarySystemBackground))
                        .clipShape(Capsule())
                    }
                    .disabled(busy || speech.isRecording)

                    Spacer()

                    Button {
                        showUsageSheet = true
                    } label: {
                        HStack(spacing: 4) {
                            Image(systemName: "chart.bar.fill")
                                .font(.caption2)
                            let calls = overview?.today_calls ?? 0
                            let usd = overview?.today_usd ?? 0
                            Text(String(format: "今日 %d次 · $%.3f", calls, usd))
                                .font(.caption2.bold().monospacedDigit())
                        }
                        .padding(.horizontal, 10)
                        .padding(.vertical, 6)
                        .background(Color.blue.opacity(0.12))
                        .foregroundStyle(.blue)
                        .clipShape(Capsule())
                    }
                }
                .padding(.horizontal, 14)
                .padding(.vertical, 8)
                .background(Color(.systemBackground))

                // 2. Quick Prompt Chips
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 8) {
                        quickPromptButton("🖥️ 主机状态") {
                            Task { await sendMessage(hostStatus: true) }
                        }
                        ForEach(quickPrompts, id: \.0) { label, prompt in
                            quickPromptButton(label) {
                                inputText = prompt
                                Task { await sendMessage() }
                            }
                        }
                    }
                    .padding(.horizontal, 14)
                    .padding(.bottom, 8)
                }
                .background(Color(.systemBackground))

                Divider()

                // 3. Chat Bubble Area
                ScrollViewReader { proxy in
                    ScrollView {
                        LazyVStack(spacing: 12) {
                            if chat.messages.isEmpty {
                                VStack(spacing: 10) {
                                    Image(systemName: "sparkles.rectangle.stack.fill")
                                        .font(.system(size: 40))
                                        .foregroundStyle(.secondary)
                                        .padding(.top, 44)
                                    Text("ePaper Hub AI 语音 & 智能家居助手")
                                        .font(.headline)
                                    Text("可以查询主机、控制米家或查词，也可以把回复发送至微雪。")
                                        .font(.caption)
                                        .foregroundStyle(.secondary)
                                        .multilineTextAlignment(.center)
                                        .padding(.horizontal, 28)
                                }
                            } else {
                                ForEach(chat.messages) { msg in
                                    bubbleRow(msg)
                                        .id(msg.id)
                                }
                            }

                            if sending {
                                HStack(spacing: 8) {
                                    ProgressView().controlSize(.small)
                                    Text("正在获取回复…")
                                        .font(.caption)
                                        .foregroundStyle(.secondary)
                                    Spacer()
                                }
                                .padding(.horizontal, 14)
                                .id("typing-indicator")
                            }
                        }
                        .padding(.vertical, 12)
                    }
                    .onChange(of: chat.messages.count) { _ in
                        if let last = chat.messages.last {
                            withAnimation { proxy.scrollTo(last.id, anchor: .bottom) }
                        }
                    }
                }

                if let pendingAction = chat.pendingAction {
                    ProgressView(pendingAction.title + "…").font(.caption)
                } else if let failedAction = chat.failedAction {
                    HStack {
                        Text("\(failedAction.action.title)失败 · \(failedAction.reason)")
                            .foregroundStyle(.red)
                        Button("重试") { Task { await perform(failedAction.action) } }
                            .disabled(busy || speech.isRecording)
                    }
                    .font(.caption)
                    .padding(.horizontal, 12)
                    .padding(.vertical, 4)
                } else if !toastTip.isEmpty {
                    Text(toastTip)
                        .font(.caption2)
                        .foregroundStyle(.green)
                        .padding(.horizontal, 12)
                        .padding(.vertical, 4)
                }
                if !speech.errorMessage.isEmpty {
                    Text(speech.errorMessage)
                        .font(.caption2)
                        .foregroundStyle(.red)
                        .padding(.horizontal, 12)
                        .padding(.vertical, 3)
                }

                Divider()

                // 4. Bottom Input Dock (Voice Mic + TextField + Auto-Push Toggle)
                VStack(spacing: 6) {
                    HStack(spacing: 8) {
                        Button {
                            if speech.isRecording {
                                speech.stopRecording()
                                let spoken = speech.transcript.trimmingCharacters(in: .whitespacesAndNewlines)
                                if !spoken.isEmpty {
                                    inputText = spoken
                                    Task { await sendMessage() }
                                }
                            } else {
                                speech.startRecording { live in
                                    inputText = live
                                }
                            }
                        } label: {
                            Image(systemName: speech.isRecording ? "stop.circle.fill" : "mic.circle.fill")
                                .font(.system(size: 30))
                                .foregroundStyle(speech.isRecording ? .red : .blue)
                        }
                        .disabled(busy)

                        TextField(speech.isRecording ? "正在聆听，说完再点停止发送..." : "向 AI 提问、控米家或查主机...", text: $inputText, axis: .vertical)
                            .lineLimit(1...4)
                            .textFieldStyle(.roundedBorder)
                            .submitLabel(.send)
                            .onSubmit { Task { await sendMessage() } }

                        Button {
                            Task { await sendMessage() }
                        } label: {
                            Image(systemName: "arrow.up.circle.fill")
                                .font(.system(size: 30))
                                .foregroundStyle(canSend ? .blue : .gray.opacity(0.4))
                        }
                        .disabled(!canSend)
                    }

                    Group {
                        Toggle(isOn: $autoPushToEPaper) {
                            Label("回复自动推至微雪（长文截取开头）", systemImage: "display")
                                .font(.caption2)
                                .foregroundStyle(.secondary)
                        }
                        .toggleStyle(.switch)
                        .controlSize(.mini)
                        .disabled(!bridge.isConnected)
                    }
                }
                .padding(.horizontal, 12)
                .padding(.vertical, 8)
                .background(Color(.systemBackground))
            }
            .navigationTitle("AI 助手")
            .onDisappear {
                if speech.isRecording { speech.stopRecording() }
            }
            .onChange(of: bridge.remoteStatus) { value in
                if !toastTip.isEmpty && (toastTip.contains("等待设备确认") || toastTip.contains("设备已收到")) {
                    toastTip = (sentExcerpt ? "仅发送开头 · " : "") + value
                }
            }
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .topBarTrailing) {
                    Button {
                        Task { await perform(.reset) }
                    } label: {
                        Label("新对话", systemImage: "square.and.pencil")
                    }
                    .disabled(busy || speech.isRecording)
                }
            }
            .sheet(isPresented: $showUsageSheet) {
                AIUsageSheetView(overview: overview)
            }
            .task {
                await loadInitialData()
            }
        }
    }

    private var canSend: Bool {
        !busy && !inputText.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
    }

    private func quickPromptButton(_ label: String, action: @escaping () -> Void) -> some View {
        Button(label, action: action)
            .font(.caption.weight(.medium))
            .padding(.horizontal, 11)
            .padding(.vertical, 6)
            .background(Color(.secondarySystemBackground))
            .clipShape(Capsule())
            .disabled(busy)
    }

    @ViewBuilder
    private func bubbleRow(_ msg: AIChatBubble) -> some View {
        HStack {
            if msg.isUser { Spacer(minLength: 48) }
            VStack(alignment: msg.isUser ? .trailing : .leading, spacing: 6) {
                if !msg.toolActions.isEmpty {
                    HStack(spacing: 4) {
                        Image(systemName: "wrench.and.screwdriver.fill").font(.caption2)
                        Text(msg.toolActions.joined(separator: " · ")).font(.caption2.bold())
                    }
                    .padding(.horizontal, 8)
                    .padding(.vertical, 3)
                    .background(Color.green.opacity(0.14))
                    .foregroundStyle(.green)
                    .clipShape(Capsule())
                }

                Text(msg.text)
                    .font(.subheadline)
                    .padding(.horizontal, 12)
                    .padding(.vertical, 9)
                    .background(msg.isUser ? Color.blue : Color(.secondarySystemBackground))
                    .foregroundStyle(msg.isUser ? .white : .primary)
                    .clipShape(RoundedRectangle(cornerRadius: 14, style: .continuous))

                if !msg.isUser {
                    HStack(spacing: 12) {
                        if let m = msg.model, !m.isEmpty {
                            Text(m).font(.caption2).foregroundStyle(.tertiary)
                        }
                        Group {
                            Button {
                                pushReply(msg.text, pin: false)
                            } label: {
                                Label("推至微雪", systemImage: "display")
                            }
                            .disabled(!bridge.isConnected)

                            Button {
                                pushReply(msg.text, pin: true)
                            } label: {
                                Label("固定到微雪", systemImage: "pin")
                            }
                            .disabled(!bridge.isConnected)
                        }

                        Button {
                            speaker.speak(msg.text)
                        } label: {
                            Label("朗读", systemImage: "speaker.wave.2")
                        }

                        Button {
                            UIPasteboard.general.string = msg.text
                            toastTip = "已复制 ✓"
                        } label: {
                            Image(systemName: "doc.on.doc")
                        }
                    }
                    .font(.caption2)
                    .foregroundStyle(.secondary)
                }
            }
            if !msg.isUser { Spacer(minLength: 36) }
        }
        .padding(.horizontal, 14)
    }

    private func loadInitialData() async {
        async let ovTask = try? gatewayStore.api.fetchAIOverview(baseURL: settings.normalizedBaseURL)
        async let histTask = try? gatewayStore.api.fetchVoiceHistory(baseURL: settings.normalizedBaseURL, limit: 15)
        if let ov = await ovTask {
            overview = ov
            if chat.selectedModel.isEmpty { chat.selectedModel = ov.model ?? "" }
        }
        if let hist = await histTask, chat.messages.isEmpty, !chat.didReset, !Task.isCancelled {
            var built: [AIChatBubble] = []
            for item in hist.reversed() {
                if let u = item.user_text, !u.isEmpty {
                    built.append(AIChatBubble(isUser: true, text: u, model: nil, toolActions: []))
                }
                if let a = item.assistant_text, !a.isEmpty {
                    built.append(AIChatBubble(isUser: false, text: a, model: item.model, toolActions: item.tool_actions ?? []))
                }
            }
            chat.messages = built
        }
        await loadAvailableModels()
    }

    private func loadAvailableModels() async {
        guard !loadingModels else { return }
        loadingModels = true
        if let mdls = try? await gatewayStore.api.fetchAvailableAIModels(baseURL: settings.normalizedBaseURL), !mdls.isEmpty {
            availableModels = mdls
        }
        loadingModels = false
    }

    private func sendMessage(hostStatus: Bool = false) async {
        let q = hostStatus ? "查看局域网主机状态" : inputText.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !q.isEmpty, !busy else { return }
        chat.failedAction = nil
        if !hostStatus { inputText = "" }
        toastTip = ""
        chat.messages.append(AIChatBubble(isUser: true, text: q, model: nil, toolActions: []))
        sending = true
        defer { sending = false }
        let baseURL = settings.normalizedBaseURL, token = settings.deviceToken
        do {
            let message: AIChatBubble
            if hostStatus {
                guard let snapshot = await gatewayStore.refreshSnapshot() else {
                    throw GatewayError.unavailable(gatewayStore.snapshot.failure ?? "主机状态暂不可用")
                }
                message = AIChatBubble(isUser: false, text: hostStatusText(snapshot), model: nil, toolActions: [])
            } else {
                let mdl = chat.selectedModel.isEmpty ? nil : chat.selectedModel
                let res = try await gatewayStore.api.askAIText(baseURL: baseURL, text: q, model: mdl)
                let reply = (res.assistant_text?.isEmpty == false ? res.assistant_text : res.reply_text) ?? "(无回复)"
                message = AIChatBubble(isUser: false, text: reply, model: res.model, toolActions: res.tool_actions ?? [])
            }
            guard baseURL == settings.normalizedBaseURL, token == settings.deviceToken else { return }
            chat.messages.append(message)
            if autoPushToEPaper && bridge.isConnected {
                pushReply(message.text, pin: false)
            }
            if !hostStatus, let ov = try? await gatewayStore.api.fetchAIOverview(baseURL: baseURL) {
                if baseURL == settings.normalizedBaseURL, token == settings.deviceToken { overview = ov }
            }
        } catch {
            guard baseURL == settings.normalizedBaseURL, token == settings.deviceToken else { return }
            chat.messages.append(AIChatBubble(isUser: false, text: "请求失败：\(error.localizedDescription)", model: nil, toolActions: []))
        }
    }

    private func hostStatusText(_ snapshot: LANHostSnapshot) -> String {
        let hosts = snapshot.displayHosts
        if hosts.isEmpty { return "网关暂无主机采样。" }
        let warning = snapshot.sourceWarning.map { [$0] } ?? []
        return (warning + hosts.map { host in
            let status = host.online && !host.alertKinds.isEmpty ? "在线 · 有告警" : host.statusText
            return ([host.displayName + " · " + status] + host.readings + [host.sampleText])
                .joined(separator: "\n")
        }).joined(separator: "\n\n")
    }

    private func perform(_ action: AIAction) async {
        guard !busy, !speech.isRecording else { return }
        toastTip = ""
        let base = settings.normalizedBaseURL
        let confirmed = await chat.perform(action) {
            try await gatewayStore.api.performAIAction(action, baseURL: base)
        }
        guard confirmed, base == settings.normalizedBaseURL else { return }
        switch action {
        case .selectModel(let model): toastTip = "已切换模型：\(model) ✓"
        case .reset: toastTip = "已清空多轮上下文，开始新对话 ✓"
        }
    }
}

private struct AIUsageSheetView: View {
    let overview: AIOverviewResponse?
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            List {
                Section("实时统计") {
                    HStack {
                        VStack(alignment: .leading, spacing: 4) {
                            Text("今日调用").font(.caption).foregroundStyle(.secondary)
                            Text("\(overview?.today_calls ?? 0) 次").font(.title3.bold())
                            Text(String(format: "$%.4f · %d tok", overview?.today_usd ?? 0, overview?.today_tokens ?? 0))
                                .font(.caption2.monospacedDigit()).foregroundStyle(.secondary)
                        }
                        Spacer()
                        Divider()
                        Spacer()
                        VStack(alignment: .leading, spacing: 4) {
                            Text("本月累计").font(.caption).foregroundStyle(.secondary)
                            Text("\(overview?.month_calls ?? 0) 次").font(.title3.bold())
                            Text(String(format: "$%.4f · %d tok", overview?.month_usd ?? 0, overview?.month_tokens ?? 0))
                                .font(.caption2.monospacedDigit()).foregroundStyle(.secondary)
                        }
                    }
                    .padding(.vertical, 4)
                }

                if let daily = overview?.daily, !daily.isEmpty {
                    Section("近 7 天调用趋势") {
                        Chart(daily) { item in
                            BarMark(
                                x: .value("日期", item.day),
                                y: .value("次数", item.calls)
                            )
                            .foregroundStyle(.blue.gradient)
                            .cornerRadius(4)
                        }
                        .frame(height: 150)
                        .padding(.vertical, 6)
                    }
                }

                if let models = overview?.models, !models.isEmpty {
                    Section("按模型分布（近 7 天）") {
                        ForEach(models) { m in
                            HStack {
                                VStack(alignment: .leading, spacing: 2) {
                                    Text(m.model).font(.subheadline.bold())
                                    Text("\(m.provider) · \(m.tokens) tokens").font(.caption2).foregroundStyle(.secondary)
                                }
                                Spacer()
                                VStack(alignment: .trailing, spacing: 2) {
                                    Text("\(m.calls) 次").font(.subheadline.bold().monospacedDigit())
                                    Text(String(format: "$%.4f", m.usd)).font(.caption2.monospacedDigit()).foregroundStyle(.secondary)
                                }
                            }
                        }
                    }
                }
            }
            .navigationTitle("AI 用量与费用")
            .toolbar {
                ToolbarItem(placement: .topBarTrailing) {
                    Button("完成") { dismiss() }
                }
            }
        }
    }
}

@MainActor
private final class AITTSPlayer: ObservableObject {
    private let synth = AVSpeechSynthesizer()
    func speak(_ text: String) {
        if synth.isSpeaking { synth.stopSpeaking(at: .immediate) }
        let session = AVAudioSession.sharedInstance()
        try? session.setCategory(.playback, mode: .spokenAudio, options: .duckOthers)
        try? session.setActive(true)
        let utt = AVSpeechUtterance(string: text)
        utt.voice = AVSpeechSynthesisVoice(language: "zh-CN")
        utt.rate = 0.52
        synth.speak(utt)
    }
}

@MainActor
private final class AISpeechRecognizer: ObservableObject {
    @Published var isRecording = false
    @Published var transcript = ""
    @Published var errorMessage = ""

    private let recognizer = SFSpeechRecognizer(locale: Locale(identifier: "zh-CN"))
    private let audioEngine = AVAudioEngine()
    private var request: SFSpeechAudioBufferRecognitionRequest?
    private var task: SFSpeechRecognitionTask?

    func startRecording(onUpdate: @escaping (String) -> Void) {
        errorMessage = ""
        transcript = ""
        SFSpeechRecognizer.requestAuthorization { [weak self] status in
            Task { @MainActor in
                guard let self else { return }
                guard status == .authorized else {
                    self.errorMessage = "请在系统设置中允许语音识别权限"
                    return
                }
                AVAudioSession.sharedInstance().requestRecordPermission { [weak self] granted in
                    Task { @MainActor in
                        guard let self else { return }
                        guard granted else {
                            self.errorMessage = "请在系统设置中允许麦克风权限"
                            return
                        }
                        self.beginSession(onUpdate: onUpdate)
                    }
                }
            }
        }
    }

    private func beginSession(onUpdate: @escaping (String) -> Void) {
        stopRecording()
        guard let recognizer, recognizer.isAvailable else {
            errorMessage = "语音识别暂不可用"
            return
        }
        do {
            let session = AVAudioSession.sharedInstance()
            try session.setCategory(.record, mode: .measurement, options: .duckOthers)
            try session.setActive(true, options: .notifyOthersOnDeactivation)

            let req = SFSpeechAudioBufferRecognitionRequest()
            req.shouldReportPartialResults = true
            self.request = req

            let input = audioEngine.inputNode
            let fmt = input.outputFormat(forBus: 0)
            guard fmt.sampleRate > 0, fmt.channelCount > 0 else {
                errorMessage = "当前音频输入不可用，请重试"
                stopRecording()
                return
            }
            input.removeTap(onBus: 0)
            input.installTap(onBus: 0, bufferSize: 1024, format: fmt) { buffer, _ in
                req.append(buffer)
            }
            audioEngine.prepare()
            try audioEngine.start()
            isRecording = true

            task = recognizer.recognitionTask(with: req) { [weak self] result, error in
                Task { @MainActor in
                    guard let self else { return }
                    if let result {
                        self.transcript = result.bestTranscription.formattedString
                        onUpdate(self.transcript)
                    }
                    if error != nil {
                        self.stopRecording()
                    }
                }
            }
        } catch {
            errorMessage = "麦克风启动失败：\(error.localizedDescription)"
            stopRecording()
        }
    }

    func stopRecording() {
        if audioEngine.isRunning {
            audioEngine.stop()
            audioEngine.inputNode.removeTap(onBus: 0)
        }
        request?.endAudio()
        request = nil
        task?.cancel()
        task = nil
        isRecording = false
        try? AVAudioSession.sharedInstance().setActive(false, options: .notifyOthersOnDeactivation)
    }
}
