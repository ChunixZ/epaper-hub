import SafariServices
import SwiftUI

struct SettingsView: View {
    @EnvironmentObject var settings: AppSettingsStore

    @State private var showSafari: Bool = false

    var body: some View {
        Form {
            Section("树莓派网关 (ZeroTier / 局域网)") {
                TextField("网关地址", text: $settings.gatewayURL, prompt: Text(GatewayAddress.defaultURL))
                    .keyboardType(.URL)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
                SecureField("Device Token (可选，安全存入 Keychain)", text: $settings.deviceToken)
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
                Button {
                    showSafari = true
                } label: {
                    Label("打开树莓派完整 Web 管理后台", systemImage: "safari")
                }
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
        .sheet(isPresented: $showSafari) {
            if let url = URL(string: settings.normalizedBaseURL) {
                SafariWebView(url: url)
            }
        }

    }
}

private struct SafariWebView: UIViewControllerRepresentable {
    let url: URL
    func makeUIViewController(context: Context) -> SFSafariViewController {
        SFSafariViewController(url: url)
    }
    func updateUIViewController(_ uiViewController: SFSafariViewController, context: Context) {}
}
