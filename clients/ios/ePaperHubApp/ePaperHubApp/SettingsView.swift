import SafariServices
import SwiftUI

struct SettingsView: View {
    @EnvironmentObject var settings: AppSettingsStore
    @EnvironmentObject var bridge: BLEBridgeManager

    // BLE Zero-Hotspot Wi-Fi Config Push
    @State private var wifiSSID: String = ""
    @State private var wifiPass: String = ""
    @State private var wifiNetMode: Int = 0
    @State private var bleCfgTip: String = ""

    // OTA Status & Web Portal
    @State private var showSafari: Bool = false

    var body: some View {
        NavigationStack {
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

                Section {
                    let savedList = bridge.deviceStatus?.wifi_list ?? []
                    if bridge.isConnected {
                        if savedList.isEmpty {
                            HStack {
                                Text("墨水屏暂未保存 Wi-Fi（或点击刷新）")
                                    .font(.caption)
                                    .foregroundStyle(.secondary)
                                Spacer()
                                Button("刷新") { bridge.requestDeviceStatus() }
                                    .font(.caption)
                            }
                        } else {
                            ForEach(Array(savedList.enumerated()), id: \.element) { idx, ssid in
                                HStack(spacing: 8) {
                                    Image(systemName: idx == 0 ? "wifi.circle.fill" : "wifi")
                                        .foregroundStyle(idx == 0 ? .blue : .secondary)
                                    VStack(alignment: .leading, spacing: 2) {
                                        Text(ssid).font(.subheadline.weight(idx == 0 ? .semibold : .regular))
                                        if ssid == bridge.deviceStatus?.ssid {
                                            Text("当前连接/主网").font(.caption2).foregroundStyle(.green)
                                        }
                                    }
                                    Spacer()
                                    if idx == 0 {
                                        Text("首选")
                                            .font(.caption2.bold())
                                            .padding(.horizontal, 6)
                                            .padding(.vertical, 2)
                                            .background(Color.blue.opacity(0.14))
                                            .foregroundStyle(.blue)
                                            .clipShape(Capsule())
                                    } else {
                                        Button("置顶") {
                                            let ok = bridge.prioritizeWiFiProfile(ssid: ssid)
                                            bleCfgTip = ok ? "已发送首选网络指令，等待设备确认" : "操作失败"
                                        }
                                        .font(.caption)
                                        .buttonStyle(.bordered)
                                    }
                                }
                                .contentShape(Rectangle())
                                .onTapGesture {
                                    wifiSSID = ssid
                                    wifiPass = ""
                                    bleCfgTip = "已填入「\(ssid)」，输入新密码后点击保存即可修改"
                                }
                                .swipeActions(edge: .trailing, allowsFullSwipe: false) {
                                    Button(role: .destructive) {
                                        let ok = bridge.deleteWiFiProfile(ssid: ssid)
                                        bleCfgTip = ok ? "已发送删除指令，等待设备确认" : "删除失败"
                                    } label: {
                                        Label("删除", systemImage: "trash")
                                    }
                                    if idx > 0 {
                                        Button {
                                            let ok = bridge.prioritizeWiFiProfile(ssid: ssid)
                                            bleCfgTip = ok ? "已发送首选网络指令，等待设备确认" : "置顶失败"
                                        } label: {
                                            Label("首选", systemImage: "arrow.up.to.line")
                                        }
                                        .tint(.blue)
                                    }
                                }
                            }
                        }
                    } else {
                        Text("连接墨水屏蓝牙后，可在此查看/增删改最多 5 组 Wi-Fi")
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    }

                    TextField("添加或修改 Wi-Fi 名称 (SSID)", text: $wifiSSID)
                        .textInputAutocapitalization(.never)
                        .autocorrectionDisabled()
                    SecureField("Wi-Fi 密码（留空可仅修改网关/联网方式）", text: $wifiPass)
                        .textInputAutocapitalization(.never)
                        .autocorrectionDisabled()
                    Picker("墨水屏联网方式", selection: $wifiNetMode) {
                        Text("自动 (多Wi-Fi扫描→BLE兜底)").tag(0)
                        Text("仅 Wi-Fi").tag(1)
                        Text("仅蓝牙 (BLE)").tag(2)
                    }
                    HStack {
                        Button {
                            let trimmed = wifiSSID.trimmingCharacters(in: .whitespaces)
                            let ok = bridge.pushWiFiConfig(
                                ssid: trimmed,
                                password: wifiPass,
                                gatewayURL: settings.normalizedBaseURL,
                                token: settings.deviceToken,
                                netMode: wifiNetMode
                            )
                            if ok {
                                bleCfgTip = trimmed.isEmpty
                                    ? "已发送网关配置，等待设备确认"
                                    : "已发送网络配置，等待设备确认"
                                wifiSSID = ""
                                wifiPass = ""
                            } else {
                                bleCfgTip = "发送失败：请先连接墨水屏蓝牙"
                            }
                        } label: {
                            Label("蓝牙保存至墨水屏", systemImage: "wave.3.right.circle.fill")
                        }
                        .disabled(!bridge.isConnected)

                        Spacer()
                        if bridge.isConnected {
                            Button {
                                bridge.requestDeviceStatus()
                            } label: {
                                Image(systemName: "arrow.clockwise")
                            }
                            .buttonStyle(.borderless)
                        }
                    }
                    if !bridge.lastAckMessage.isEmpty { Text(bridge.lastAckMessage).font(.caption) }
                    if !bleCfgTip.isEmpty {
                        Text(bleCfgTip).font(.caption).foregroundStyle(bleCfgTip.contains("✓") ? .green : .secondary)
                    }
                } header: {
                    Text("多 Wi-Fi 列表管理（最多 5 组，自动切换）")
                } footer: {
                    Text("墨水屏最多保存 5 组 Wi-Fi：优先 0.6 秒直连上次网络，连不上时自动扫描并切换信号最强的已保存 Wi-Fi；点击列表项可快速修改密码，左滑可删除或设为首选。")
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
            .task {
                if bridge.isConnected { bridge.requestDeviceStatus() }
                if let nm = bridge.deviceStatus?.nmod { wifiNetMode = nm }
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
