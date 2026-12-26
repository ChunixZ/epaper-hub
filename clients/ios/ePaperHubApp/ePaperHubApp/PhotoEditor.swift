import PhotosUI
import SwiftUI

@MainActor
final class PhotoDraft: ObservableObject {
    @Published private(set) var source: CGImage?
    @Published private(set) var raster: PhotoRaster?
    @Published private(set) var loading = false
    @Published var result: PhotoResult?
    @Published var sending = false
    @Published var standby = false
    @Published var crop: PhotoCrop? { didSet { render() } }
    @Published var contrast = 1.18 { didSet { render() } }
    @Published var algorithm: DitherAlgorithm = .atkinson { didSet { render() } }
    @Published var invert = false { didSet { render() } }

    private var pickerTask: Task<Void, Never>?
    private var renderTask: Task<Void, Never>?

    func select(_ item: PhotosPickerItem) {
        pickerTask?.cancel()
        source = nil
        crop = nil
        loading = true
        pickerTask = Task {
            let data = try? await item.loadTransferable(type: Data.self)
            guard !Task.isCancelled else { return }
            let image = await Task.detached(priority: .userInitiated) {
                data.flatMap(PhotoRaster.decode)
            }.value
            guard !Task.isCancelled else { return }
            loading = false
            guard let image else {
                result = .preparationFailed("无法读取照片，请重新选择")
                return
            }
            source = image
            crop = PhotoCrop(source: CGSize(width: image.width, height: image.height))
        }
    }

    private func render() {
        renderTask?.cancel()
        raster = nil
        result = nil
        guard let source, let crop else { return }
        renderTask = Task.detached(priority: .userInitiated) { [weak self, contrast, algorithm, invert] in
            do { try await Task.sleep(for: .milliseconds(40)) } catch { return }
            let output = PhotoRaster.render(source, crop: crop, contrast: contrast, algorithm: algorithm, invert: invert)
            await self?.publish(output)
        }
    }

    private func publish(_ output: PhotoRaster?) {
        guard !Task.isCancelled else { return }
        raster = output
        if output == nil { result = .preparationFailed("无法转换照片，请重新选择") }
    }
}

struct PhotoEditor: View {
    @ObservedObject var draft: PhotoDraft
    @EnvironmentObject private var gatewayStore: GatewayStore
    @EnvironmentObject private var bridge: BLEBridgeManager
    @EnvironmentObject private var settings: AppSettingsStore
    @State private var selection: PhotosPickerItem?
    @GestureState private var liveCrop: PhotoCrop?

    var body: some View {
        Form {
            WaveshareTargetSection()
            Section {
                if let image = draft.source, let crop = draft.crop {
                    preview(image, crop)
                        .aspectRatio(1, contentMode: .fit)
                        .frame(maxWidth: 300)
                        .frame(maxWidth: .infinity)
                        .disabled(draft.sending)
                    HStack {
                        Text("200 × 200").monospacedDigit()
                        Spacer()
                        Button("重置裁剪") { draft.crop = PhotoCrop(source: crop.source) }
                            .buttonStyle(.borderless)
                            .disabled(draft.sending)
                    }.font(.caption)
                    HStack {
                        Image(systemName: "minus.magnifyingglass")
                        Slider(value: Binding(get: { crop.zoom }, set: { draft.crop = crop.adjusted(zoom: $0) }),
                               in: PhotoCrop.zoomRange)
                            .accessibilityLabel("缩放")
                        Text(String(format: "%.1f×", (liveCrop ?? crop).zoom)).monospacedDigit()
                    }.disabled(draft.sending)
                } else if draft.loading {
                    ProgressView("读取照片…")
                }
                let pickerTitle = draft.source == nil ? "从相册选图" : "更换照片"
                PhotosPicker(selection: $selection, matching: .images) {
                    Label(pickerTitle, systemImage: "photo.on.rectangle")
                }
                .disabled(draft.sending)
                .task(id: selection) {
                    guard let selection else { return }
                    draft.select(selection)
                    self.selection = nil
                }
            } footer: {
                if draft.source != nil { Text("双指缩放，拖动取景。松手后显示微雪黑白预览。") }
            }
            if draft.source != nil {
                Section("黑白效果") {
                    Picker("抖动算法", selection: $draft.algorithm) {
                        ForEach(DitherAlgorithm.allCases) { Text($0.rawValue).tag($0) }
                    }
                    HStack {
                        Text("对比度")
                        Slider(value: $draft.contrast, in: 0.7...2.0).accessibilityLabel("对比度")
                        Text(String(format: "%.2f", draft.contrast)).monospacedDigit()
                    }
                    Toggle("黑白反色", isOn: $draft.invert)
                    Toggle("同时设为待机封面", isOn: $draft.standby)
                    Toggle("备份到网关相册", isOn: $settings.backupPhotoToPi)
                }.disabled(draft.sending)
                Section {
                    if !bridge.isConnected {
                        AdaptiveRow {
                            Text("连接微雪蓝牙后即可发送").font(.footnote)
                            Spacer()
                            ConnectionButton()
                        }
                    }
                    Button { Task { await send() } } label: {
                        Label(draft.sending ? "传输中…" : "发送至微雪", systemImage: "bolt.horizontal.fill")
                            .frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.borderedProminent)
                    .disabled(draft.raster == nil || liveCrop != nil || !bridge.isConnected || draft.sending)
                }
            }
            if let result = draft.result {
                Text(result.message).font(.footnote).foregroundStyle(result == .received ? Color.secondary : .red)
            }
        }
    }

    private func preview(_ source: CGImage, _ crop: PhotoCrop) -> some View {
        GeometryReader { geo in
            let gesture = DragGesture(minimumDistance: 3).simultaneously(with: MagnificationGesture())
            let adjust: (SimultaneousGesture<DragGesture, MagnificationGesture>.Value) -> PhotoCrop = { value in
                crop.adjusted(zoom: crop.zoom * (value.second ?? 1),
                              drag: value.first?.translation ?? .zero, viewport: geo.size.width)
            }
            ZStack {
                if liveCrop == nil, let raster = draft.raster {
                    Image(decorative: raster.preview, scale: 1).resizable().interpolation(.none)
                } else if let cut = source.cropping(to: (liveCrop ?? crop).rect) {
                    Image(decorative: cut, scale: 1).resizable()
                    if liveCrop == nil && draft.result == nil { ProgressView().padding().background(.regularMaterial) }
                }
            }
            .frame(width: geo.size.width, height: geo.size.width)
            .contentShape(Rectangle())
            .gesture(gesture.updating($liveCrop) { value, state, _ in state = adjust(value) }
                .onEnded { draft.crop = adjust($0) })
            .accessibilityElement().accessibilityLabel("微雪照片预览")
        }
    }

    private func send() async {
        guard !draft.sending, let raster = draft.raster else { return }
        draft.sending = true
        draft.result = nil
        let backup = settings.backupPhotoToPi
        let baseURL = settings.normalizedBaseURL
        draft.result = await bridge.pushPhoto(setStandby: draft.standby) { raster.epdBytes }
        draft.sending = false
        if draft.result == .received, backup, let png = UIImage(cgImage: raster.preview).pngData() {
            try? await gatewayStore.api.uploadPhotoBackup(baseURL: baseURL, pngData: png)
        }
    }
}
