import SwiftUI

@main
struct ePaperHubApp: App {
    @Environment(\.scenePhase) private var scenePhase
    @StateObject private var navigation: CompanionNavigation
    @StateObject private var settings: AppSettingsStore
    @StateObject private var bridge: BLEBridgeManager
    @StateObject private var gateway: GatewayStore

    init() {
        let s = AppSettingsStore()
        let navigation = CompanionNavigation()
        let api = GatewayAPI()
        let gateway = GatewayStore(api: api, notify: HostAlertNotifications.post)
        gateway.selectGateway(s.normalizedBaseURL, token: s.deviceToken)
        _navigation = StateObject(wrappedValue: navigation)
        _settings = StateObject(wrappedValue: s)
        _gateway = StateObject(wrappedValue: gateway)
        _bridge = StateObject(wrappedValue: BLEBridgeManager(settings: s, api: api))
    }

    var body: some Scene {
        WindowGroup {
            TabView(selection: $navigation.tab) {
                HomeView()
                    .tag(CompanionTab.home)
                    .tabItem {
                        Label("首页", systemImage: "house")
                    }
                BridgeView()
                    .tag(CompanionTab.device)
                    .tabItem {
                        Label("设备", systemImage: "dot.radiowaves.left.and.right")
                    }
                RemoteView()
                    .tag(CompanionTab.content)
                    .tabItem {
                        Label("内容", systemImage: "rectangle.grid.2x2")
                    }
                AIView()
                    .id([settings.normalizedBaseURL, settings.deviceToken])
                    .tag(CompanionTab.ai)
                    .tabItem {
                        Label("AI", systemImage: "sparkles")
                    }
            }
            .environmentObject(navigation)
            .environmentObject(settings)
            .environmentObject(bridge)
            .environmentObject(gateway)
            .onChange(of: settings.normalizedBaseURL) { address in
                gateway.selectGateway(address, token: settings.deviceToken)
            }
            .onChange(of: settings.deviceToken) { token in
                gateway.selectGateway(settings.normalizedBaseURL, token: token)
            }
            .task(id: GatewayRefreshContext(address: settings.normalizedBaseURL, token: settings.deviceToken,
                                           active: scenePhase == .active,
                                           visible: navigation.tab == .home || navigation.tab == .device)) {
                gateway.selectGateway(settings.normalizedBaseURL, token: settings.deviceToken)
                guard scenePhase == .active, navigation.tab == .home || navigation.tab == .device else {
                    gateway.cancelPending()
                    return
                }
                defer { gateway.cancelPending() }
                while !Task.isCancelled {
                    await gateway.refreshOverview()
                    do { try await Task.sleep(for: .seconds(30)) }
                    catch { return }
                }
            }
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
