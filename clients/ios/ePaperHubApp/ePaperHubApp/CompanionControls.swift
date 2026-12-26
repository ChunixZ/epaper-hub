import SwiftUI

struct AdaptiveRow<Content: View>: View {
    @Environment(\.dynamicTypeSize) private var typeSize
    @ViewBuilder let content: () -> Content

    var body: some View {
        let layout = typeSize >= .xxLarge
            ? AnyLayout(VStackLayout(alignment: .leading, spacing: 8))
            : AnyLayout(HStackLayout(spacing: 8))
        layout { content() }
    }
}

struct ActionLabel: View {
    @Environment(\.dynamicTypeSize) private var typeSize
    let title: String
    let icon: String

    init(_ title: String, _ icon: String) {
        self.title = title
        self.icon = icon
    }

    var body: some View {
        Group {
            if typeSize >= .xxLarge {
                Label(title, systemImage: icon)
            } else {
                VStack(spacing: 4) {
                    Image(systemName: icon).font(.body)
                    Text(title).font(.caption.weight(.medium)).fixedSize(horizontal: false, vertical: true)
                }
            }
        }
        .frame(maxWidth: .infinity, minHeight: 44)
        .accessibilityElement(children: .combine)
    }
}

struct ModeMenu: View {
    @EnvironmentObject private var bridge: BLEBridgeManager

    @State private var choosingMode = false

    var body: some View {
        Button { choosingMode = true } label: {
            ActionLabel("切换模式", "rectangle.3.group")
        }
        .disabled(!bridge.isConnected)
        .confirmationDialog("微雪显示模式", isPresented: $choosingMode, titleVisibility: .visible) {
            ForEach(ScreenMode.allCases, id: \.self) { mode in
                let current = bridge.deviceStatus?.mode == mode.rawValue
                Button(mode.title + (current ? "（当前）" : "")) {
                    _ = bridge.sendRemoteMode(mode.rawValue)
                }
            }
            Button("取消", role: .cancel) {}
        }
    }
}

struct ConnectionButton: View {
    @EnvironmentObject private var bridge: BLEBridgeManager

    var body: some View {
        if bridge.isConnecting {
            ProgressView().controlSize(.small)
        } else {
            scanButton
        }
    }

    private var scanButton: some View {
        Button(bridge.isConnected ? "刷新" : bridge.isScanning ? "停止" : "扫描") {
            if bridge.isConnected {
                bridge.requestDeviceStatus()
            } else if bridge.isScanning {
                bridge.stopScanning()
            } else {
                bridge.startScanning(manual: true)
            }
        }
        .buttonStyle(.bordered)
    }
}
