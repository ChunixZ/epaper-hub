import AVFoundation
import Charts
import Speech
import SwiftUI

struct AIUsageSheetView: View {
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
final class AITTSPlayer: NSObject, ObservableObject, AVSpeechSynthesizerDelegate {
    private let synth = AVSpeechSynthesizer()

    override init() {
        super.init()
        synth.delegate = self
    }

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

    nonisolated func speechSynthesizer(_ synthesizer: AVSpeechSynthesizer, didFinish utterance: AVSpeechUtterance) {
        try? AVAudioSession.sharedInstance().setActive(false, options: .notifyOthersOnDeactivation)
    }

    nonisolated func speechSynthesizer(_ synthesizer: AVSpeechSynthesizer, didCancel utterance: AVSpeechUtterance) {
        try? AVAudioSession.sharedInstance().setActive(false, options: .notifyOthersOnDeactivation)
    }
}

@MainActor
final class AISpeechRecognizer: ObservableObject {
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
