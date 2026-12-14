import SwiftUI

@main
struct ePaperHubApp: App {
    @Environment(\.scenePhase) private var scenePhase
    @StateObject private var settings: AppSettingsStore
    @StateObject private var bridge: BLEBridgeManager

    init() {
        let s = AppSettingsStore()
        _settings = StateObject(wrappedValue: s)
        _bridge = StateObject(wrappedValue: BLEBridgeManager(settings: s))
    }

    var body: some Scene {
        WindowGroup {
            TabView {
                BridgeView()
                    .tabItem {
                        Label("设备", systemImage: "dot.radiowaves.left.and.right")
                    }
                RemoteView()
                    .tabItem {
                        Label("内容", systemImage: "rectangle.grid.2x2")
                    }
                AIView()
                    .tabItem {
                        Label("AI", systemImage: "sparkles")
                    }
                SettingsView()
                    .tabItem {
                        Label("设置", systemImage: "gearshape")
                    }
            }
            .environmentObject(settings)
            .environmentObject(bridge)
            .onChange(of: scenePhase) { phase in
                if phase == .active {
                    if bridge.isConnected {
                        bridge.requestDeviceStatus()
                    } else if settings.backgroundBridgeEnabled {
                        bridge.startScanning()
                    }
                }
            }
        }
    }
}
