import SwiftUI

struct DeviceNetworkView: View {
    @EnvironmentObject private var settings: AppSettingsStore
    @EnvironmentObject private var bridge: BLEBridgeManager
    // BLE Zero-Hotspot Wi-Fi Config Push
    @State private var wifiSSID: String = ""
    @State private var wifiPass: String = ""
    @State private var wifiNetMode: Int = 0
    @State private var modeEdited = false
    @State private var bleCfgTip: String = ""
    @State private var submittingWiFi = false


    var body: some View {
        Form {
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
                        ForEach(Array(savedList.enumerated()), id: \.offset) { idx, ssid in
                            HStack(spacing: 8) {
                                Image(systemName: idx == 0 ? "wifi.circle.fill" : "wifi")
                                    .foregroundStyle(idx == 0 ? .blue : .secondary)
                                VStack(alignment: .leading, spacing: 2) {
                                    Text(ssid).font(.subheadline.weight(idx == 0 ? .semibold : .regular))
                                    if ssid == bridge.deviceStatus?.ssid {
                                        Text("最近使用").font(.caption2).foregroundStyle(.green)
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
                                        bleCfgTip = ok ? "" : "操作失败"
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
                                    bleCfgTip = ok ? "" : "删除失败"
                                } label: {
                                    Label("删除", systemImage: "trash")
                                }
                                if idx > 0 {
                                    Button {
                                        let ok = bridge.prioritizeWiFiProfile(ssid: ssid)
                                        bleCfgTip = ok ? "" : "置顶失败"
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
                .onChange(of: wifiNetMode) { newVal in
                    if let current = bridge.deviceStatus?.nmod, newVal != current {
                        modeEdited = true
                    }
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
                        submittingWiFi = ok
                        bleCfgTip = ok ? "" : "未发送，请检查蓝牙连接、网络名称和配置长度"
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
                if bridge.configStatus.pending {
                    ProgressView(bridge.configStatus.message).font(.caption)
                } else if !bleCfgTip.isEmpty {
                    Text(bleCfgTip).font(.caption).foregroundStyle(.secondary)
                } else if !bridge.configStatus.message.isEmpty {
                    Text(bridge.configStatus.message).font(.caption)
                }
            } header: {
                Text("多 Wi-Fi 列表管理（最多 5 组，自动切换）")
            } footer: {
                Text("点击名称修改密码，左滑可删除或设为首选。保存后，支持验证的固件会单独测试首选 Wi-Fi 到网关的连接。")
            }
            .disabled(bridge.configStatus.pending)
            .onReceive(bridge.$configStatus) { status in
                guard submittingWiFi else { return }
                if status.saved {
                    wifiSSID = ""
                    wifiPass = ""
                    modeEdited = false
                }
                if !status.pending { submittingWiFi = false }
            }

        }
        .navigationTitle("微雪网络")
        .task {
            if bridge.isConnected { bridge.requestDeviceStatus() }
            if let mode = bridge.deviceStatus?.nmod { wifiNetMode = mode }
        }
        .onChange(of: bridge.deviceStatus?.nmod) { mode in
            if let mode, !modeEdited { wifiNetMode = mode }
        }
    }
}
