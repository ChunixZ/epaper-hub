import SafariServices
import SwiftUI

struct SettingsView: View {
    @EnvironmentObject var settings: AppSettingsStore

    @State private var draftGatewayURL = ""
    @State private var draftDeviceToken = ""
    @State private var draftAdminPassword = ""
    @State private var saveNotice = ""
    @State private var safariURL: URL?

    private var hasUnsavedChanges: Bool {
        draftGatewayURL != settings.gatewayURL
            || draftDeviceToken != settings.deviceToken
            || draftAdminPassword != settings.adminPassword
    }

    private var validWebAdminURL: URL? {
        guard let url = URL(string: GatewayAddress.normalized(draftGatewayURL.isEmpty ? settings.gatewayURL : draftGatewayURL)),
              let scheme = url.scheme?.lowercased(),
              ["http", "https"].contains(scheme),
              let host = url.host, !host.isEmpty else { return nil }
        return url
    }

    var body: some View {
        Form {
            Section("树莓派网关 (ZeroTier / 局域网)") {
                TextField("网关地址", text: $draftGatewayURL, prompt: Text(GatewayAddress.defaultURL))
                    .keyboardType(.URL)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
                    .onSubmit { saveGatewaySettings() }
                SecureField("Device Token (可选，安全存入 Keychain)", text: $draftDeviceToken)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
                    .onSubmit { saveGatewaySettings() }
                SecureField("管理员密码 (启用网关密码保护时填写)", text: $draftAdminPassword)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
                    .onSubmit { saveGatewaySettings() }
                Button("保存网关配置") {
                    saveGatewaySettings()
                }
                .disabled(!hasUnsavedChanges)
                if !saveNotice.isEmpty {
                    Text(saveNotice)
                        .font(.caption)
                        .foregroundStyle(saveNotice.contains("无效") ? .orange : .secondary)
                }
                Button {
                    if let url = validWebAdminURL { safariURL = url }
                } label: {
                    Label("打开树莓派完整 Web 管理后台", systemImage: "safari")
                }
                .disabled(validWebAdminURL == nil)
            }

            Section("内容偏好") {
                Toggle("发送照片后备份到网关", isOn: $settings.backupPhotoToPi)
            }

            Section("关于伴侣 App") {
                LabeledContent("App 版本", value: Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "—")
                LabeledContent("BLE 服务", value: "E9A90001-...HUB0")
                LabeledContent("后台模式", value: "bluetooth-central")
            }
        }
        .navigationTitle("设置")
        .onAppear {
            draftGatewayURL = settings.gatewayURL
            draftDeviceToken = settings.deviceToken
            draftAdminPassword = settings.adminPassword
        }
        .sheet(item: $safariURL) { url in
            SafariWebView(url: url)
        }
    }

    private func saveGatewaySettings() {
        let normalized = GatewayAddress.normalized(draftGatewayURL)
        guard let url = URL(string: normalized),
              let scheme = url.scheme?.lowercased(),
              ["http", "https"].contains(scheme),
              let host = url.host, !host.isEmpty else {
            saveNotice = "网关地址格式无效，请检查协议和主机名"
            return
        }
        settings.gatewayURL = normalized
        settings.deviceToken = draftDeviceToken.trimmingCharacters(in: .whitespacesAndNewlines)
        settings.adminPassword = draftAdminPassword.trimmingCharacters(in: .whitespacesAndNewlines)
        draftGatewayURL = settings.gatewayURL
        draftDeviceToken = settings.deviceToken
        draftAdminPassword = settings.adminPassword
        saveNotice = "已保存网关配置"
    }
}

extension URL: @retroactive Identifiable {
    public var id: String { absoluteString }
}

private struct SafariWebView: UIViewControllerRepresentable {
    let url: URL
    func makeUIViewController(context: Context) -> SFSafariViewController {
        SFSafariViewController(url: url)
    }
    func updateUIViewController(_ uiViewController: SFSafariViewController, context: Context) {}
}
