import SwiftUI
import UniformTypeIdentifiers

struct BookLibraryView: View {
    @ObservedObject var library: BookLibrary
    @EnvironmentObject private var gatewayStore: GatewayStore
    @EnvironmentObject private var settings: AppSettingsStore
    @EnvironmentObject private var bridge: BLEBridgeManager
    @State private var showImporter = false
    @State private var commandError: String?
    @State private var articleURL = ""
    @State private var articleBusy = false
    @State private var rssBusy = false
    @State private var toolMessage: String?

    private var gateway: String { settings.normalizedBaseURL }
    private var importTypes: [UTType] {
        [.plainText] + ["epub", "md", "markdown"].compactMap { UTType(filenameExtension: $0) }
    }

    private var sync: ResourceSync.Phase? {
        guard let sync = bridge.resourceSync,
              sync.matches(gateway: gateway, device: bridge.currentDeviceID, after: library.uploadedAt) else { return nil }
        return sync.phase
    }

    var body: some View {
        List {
            Section {
                Button { showImporter = true } label: {
                    Label("从文件上传电子书", systemImage: "doc.badge.plus")
                }.disabled(library.sending)
                if library.sending {
                    if let progress = library.progress {
                        ProgressView(value: progress) {
                            Text(progress == 1 ? "等待网关处理…" : "正在上传 " + progress.formatted(.percent))
                        }
                    } else {
                        ProgressView("读取文件…")
                    }
                }
                if let error = library.uploadFailure {
                    Text(error).font(.footnote).foregroundStyle(.orange)
                }
                if let book = library.uploaded {
                    Label("上次上传成功 · 《\(book.title)》", systemImage: "checkmark.circle")
                        .font(.footnote).foregroundStyle(.secondary)
                }
            } footer: {
                Text("支持 TXT、Markdown 和 EPUB。同名书籍可能覆盖网关已有内容。")
            }
            Section("稍后阅读与 RSS 日报") {
                AdaptiveRow {
                    TextField("粘贴文章 URL 自动抓取入库…", text: $articleURL)
                        .keyboardType(.URL)
                        .textInputAutocapitalization(.never)
                        .autocorrectionDisabled()
                    Button(articleBusy ? "抓取中…" : "收录") {
                        Task { await saveURL() }
                    }
                    .buttonStyle(.borderedProminent)
                    .controlSize(.small)
                    .disabled(articleBusy || articleURL.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
                }
                Button {
                    Task { await triggerRSS() }
                } label: {
                    Label(rssBusy ? "正在生成 RSS 日报…" : "立即生成今日 RSS 精选", systemImage: "newspaper")
                }
                .disabled(rssBusy)
                if let toolMessage {
                    Text(toolMessage).font(.footnote).foregroundStyle(.secondary)
                }
            }
            Section("微雪 1.54") {
                if !bridge.isConnected {
                    AdaptiveRow {
                        Text("蓝牙未连接")
                        Spacer()
                        ConnectionButton()
                    }
                }
                if let sync {
                    if sync.pending { ProgressView(sync.message) }
                    else { Text(sync.message).font(.footnote) }
                } else if library.uploaded != nil {
                    Text("待同步到微雪").font(.footnote).foregroundStyle(.orange)
                }
                Button("同步资源") {
                    commandError = bridge.sendRemoteSync() ? nil : bridge.remoteStatus
                }
                .disabled(!bridge.isConnected || library.sending || bridge.resourceSync?.phase.pending == true)
                if let commandError { Text(commandError).font(.footnote).foregroundStyle(.orange) }
                if bridge.isConnected {
                    if bridge.readingRequest != nil {
                        ProgressView("读取阅读进度…")
                    } else if let position = bridge.readingPosition {
                        let title = library.books.first { $0.id == position.id }?.title ?? "设备上的书籍"
                        ProgressView(value: Double(position.percent), total: 100) {
                            Text("正在读《\(title)》 · \(position.percent)%")
                        }
                    } else {
                        Text("未上报阅读进度。请在微雪上打开书籍后下拉刷新。").font(.footnote).foregroundStyle(.secondary)
                    }
                }
            }
            Section("网关书库 · \(library.books.count) 本") {
                if library.loading { ProgressView("正在加载书库…") }
                if let failure = library.failure {
                    Text(failure + (library.books.isEmpty ? "" : "，显示上次书库")).foregroundStyle(.orange)
                    Button("重新加载") { Task { await refresh() } }
                } else if library.books.isEmpty && !library.loading {
                    Text("暂无电子书").foregroundStyle(.secondary)
                }
                ForEach(library.books) { book in
                    VStack(alignment: .leading, spacing: 5) {
                        Text(book.title)
                        if !book.details.isEmpty {
                            Text(book.details).font(.footnote).foregroundStyle(.secondary)
                        }
                    }
                }
            }
        }
        .task(id: gateway) {
            commandError = nil
            library.selectGateway(gateway)
            await refresh()
        }
        .task(id: bridge.currentDeviceID) { bridge.requestReadingPosition() }
        .refreshable {
            bridge.requestReadingPosition()
            await refresh()
        }
        .fileImporter(isPresented: $showImporter, allowedContentTypes: importTypes, allowsMultipleSelection: false) { result in
            let base = gateway
            Task {
                guard base == gateway else { return }
                await library.importFile(result, api: gatewayStore.api, gateway: base)
            }
        }
    }

    private func refresh() async {
        let base = gateway
        await library.refresh { try await gatewayStore.api.fetchBooks(baseURL: base) }
    }

    private func saveURL() async {
        let target = articleURL.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !target.isEmpty, !articleBusy else { return }
        articleBusy = true
        toolMessage = nil
        defer { articleBusy = false }
        do {
            let book = try await gatewayStore.api.saveArticleURL(
                baseURL: gateway, token: settings.deviceToken, url: target
            )
            articleURL = ""
            toolMessage = "已收录《\(book.title)》，X4 无线书库可直接下载"
            await refresh()
        } catch {
            toolMessage = "收录失败：\(GatewayError.describe(error))"
        }
    }

    private func triggerRSS() async {
        guard !rssBusy else { return }
        rssBusy = true
        toolMessage = nil
        defer { rssBusy = false }
        do {
            let res = try await gatewayStore.api.runRSSDigest(baseURL: gateway)
            toolMessage = res.ok ? "已生成《\(res.title ?? "每日精选")》（\(res.articles ?? 0) 篇）" : (res.error ?? "生成失败")
            if res.ok { await refresh() }
        } catch {
            toolMessage = "生成失败：\(GatewayError.describe(error))"
        }
    }
}
