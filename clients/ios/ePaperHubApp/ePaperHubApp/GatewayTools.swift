import SwiftUI

struct MijiaView: View {
    @EnvironmentObject var settings: AppSettingsStore
    @EnvironmentObject private var gatewayStore: GatewayStore

    // Mi Home State (Optimistic + Async Per-Device Non-Blocking Control)
    @State private var mijiaDevices: [MijiaDeviceItem] = []
    @State private var loadingMijia: Bool = false
    @State private var mijiaError: String = ""
    @State private var busyDids: Set<String> = []
    @State private var showOfflineMijia: Bool = false

    var onlineMijia: [MijiaDeviceItem] { mijiaDevices.filter { $0.online } }
    var offlineMijia: [MijiaDeviceItem] { mijiaDevices.filter { !$0.online } }

    var body: some View {
        List {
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
        }
        .task { await loadMijia() }
        .refreshable { await loadMijia() }
    }

    private func loadMijia() async {
        loadingMijia = true
        mijiaError = ""
        do {
            mijiaDevices = try await gatewayStore.api.fetchMijiaDevices(baseURL: settings.normalizedBaseURL)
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
                try await gatewayStore.api.controlMijia(baseURL: baseURL, did: did, power: power, brightness: brightness, colorTemp: colorTemp)
            } catch {
                if let curIdx = mijiaDevices.firstIndex(where: { $0.did == did }) {
                    mijiaDevices[curIdx] = prev
                }
                mijiaError = "控制失败：\(error.localizedDescription)"
            }
        }
    }

}

struct DictionaryView: View {
    @EnvironmentObject var settings: AppSettingsStore
    @EnvironmentObject private var gatewayStore: GatewayStore

    // Oxford Dict State
    @State private var dictQuery: String = ""
    @State private var dictResults: [DictEntry] = []
    @State private var dictCount: Int = 0
    @State private var searchingDict: Bool = false
    @State private var addedWordTip: String = ""

    var body: some View {
        List {
            AdaptiveRow {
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
                Text(addedWordTip).font(.caption).foregroundStyle(addedWordTip.contains("失败") ? Color.red : .green)
            }
            ForEach(dictResults) { item in
                VStack(alignment: .leading, spacing: 4) {
                    AdaptiveRow {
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

    private func searchDict() async {
        let q = dictQuery.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !q.isEmpty else { return }
        searchingDict = true
        addedWordTip = ""
        do {
            let res = try await gatewayStore.api.lookupDictionary(baseURL: settings.normalizedBaseURL, query: q)
            dictResults = res.results ?? []
            dictCount = res.dict_count ?? 0
        } catch {
            addedWordTip = "查词失败：\(error.localizedDescription)"
        }
        searchingDict = false
    }

    private func addToVocab(_ entry: DictEntry) async {
        do {
            try await gatewayStore.api.addWordToVocab(baseURL: settings.normalizedBaseURL, entry: entry)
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
            AdaptiveRow {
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
                    Text("\(Int(bri))%").font(.caption2.monospacedDigit()).fixedSize()
                }
            }
            if device.online && (device.on ?? false) && (device.has_color_temp ?? false) {
                let lo = Double(device.ct_min ?? 2700)
                let hi = max(lo + 100, Double(device.ct_max ?? 6500))
                HStack {
                    Image(systemName: "thermometer.sun").font(.caption2).foregroundStyle(.secondary)
                    Slider(value: $ct, in: lo...hi, step: 100) { editing in
                        if !editing { onControl(nil, nil, Int(ct)) }
                    }
                    Text("\(Int(ct))K").font(.caption2.monospacedDigit()).fixedSize()
                }
            }
        }
        .padding(.vertical, 3)
        .onChange(of: device.brightness) { newVal in
            if let v = newVal { bri = Double(max(1, min(100, v))) }
        }
        .onChange(of: device.color_temp) { newVal in
            if let v = newVal {
                let lo = Double(device.ct_min ?? 2700)
                let hi = max(lo + 100, Double(device.ct_max ?? 6500))
                ct = min(hi, max(lo, Double(v)))
            }
        }
    }
}
