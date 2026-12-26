import Combine
import Foundation

/// One gateway context and one in-flight request per feed, shared by every page.
@MainActor
final class GatewayStore: ObservableObject {
    let api: GatewayAPI
    let snapshot = DeviceReadings<LANHostSnapshot>()
    let readers = DeviceReadings<ReaderList>()
    @Published private(set) var latencyMs: Int?
    @Published private(set) var receivedAt: Date?

    private(set) var baseURL = ""
    private var token = ""
    private var generation = 0
    private var snapshotTask: Task<LANHostSnapshot?, Never>?
    private var readerTask: Task<ReaderList?, Never>?
    private var subscriptions = Set<AnyCancellable>()
    private let defaults: UserDefaults
    private let notify: (String) -> Void

    init(api: GatewayAPI = GatewayAPI(), defaults: UserDefaults = .standard,
         notify: @escaping (String) -> Void = { _ in }) {
        self.api = api
        self.defaults = defaults
        self.notify = notify
        snapshot.objectWillChange.sink { [weak self] _ in self?.objectWillChange.send() }
            .store(in: &subscriptions)
        readers.objectWillChange.sink { [weak self] _ in self?.objectWillChange.send() }
            .store(in: &subscriptions)
    }

    deinit {
        snapshotTask?.cancel()
        readerTask?.cancel()
    }

    func cancelPending() {
        snapshotTask?.cancel()
        readerTask?.cancel()
        snapshotTask = nil
        readerTask = nil
    }

    func selectGateway(_ address: String, token: String) {
        let address = GatewayAddress.normalized(address)
        guard baseURL != address || self.token != token else { return }
        generation += 1
        snapshotTask?.cancel()
        readerTask?.cancel()
        snapshotTask = nil
        readerTask = nil
        snapshot.invalidate(clear: true)
        readers.invalidate(clear: true)
        latencyMs = nil
        receivedAt = nil
        baseURL = address
        self.token = token
    }

    func refreshOverview() async {
        async let hosts = refreshSnapshot()
        async let devices = refreshReaders()
        _ = await (hosts, devices)
    }

    @discardableResult
    func refreshSnapshot(fetch: (() async throws -> LANHostSnapshot)? = nil) async -> LANHostSnapshot? {
        if let snapshotTask { return await snapshotTask.value }
        guard !baseURL.isEmpty else { return nil }
        let context = generation
        let address = baseURL, credential = token
        let start = Date()
        let task = Task { [weak self] in
            guard let self else { return nil as LANHostSnapshot? }
            let result = await self.snapshot.refresh {
                if let fetch { return try await fetch() }
                return try await self.api.fetchHostSnapshot(baseURL: address, token: credential)
            }
            guard context == self.generation else { return nil as LANHostSnapshot? }
            if let result {
                self.latencyMs = Int(Date().timeIntervalSince(start) * 1000)
                self.receivedAt = Date()
                self.publishAlerts(result, gateway: address)
            }
            return result
        }
        snapshotTask = task
        let result = await task.value
        if context == generation { snapshotTask = nil }
        return result
    }

    @discardableResult
    func refreshReaders(fetch: (() async throws -> ReaderList)? = nil) async -> ReaderList? {
        if let readerTask { return await readerTask.value }
        guard !baseURL.isEmpty else { return nil }
        let context = generation
        let address = baseURL, credential = token
        let task = Task { [weak self] in
            guard let self else { return nil as ReaderList? }
            return await self.readers.refresh {
                if let fetch { return try await fetch() }
                return try await self.api.fetchReaders(baseURL: address, token: credential)
            }
        }
        readerTask = task
        let result = await task.value
        if context == generation { readerTask = nil }
        return result
    }

    private func publishAlerts(_ value: LANHostSnapshot, gateway: String) {
        let key = "activeHostAlerts." + gateway
        let previous = Set(defaults.stringArray(forKey: key) ?? [])
        let (active, message) = value.newAlertText(previous: previous)
        if active != previous { defaults.set(active.sorted(), forKey: key) }
        if !message.isEmpty { notify(message) }
    }
}

struct GatewayRefreshContext: Hashable {
    let address: String
    let token: String
    let active: Bool
    let visible: Bool
}
