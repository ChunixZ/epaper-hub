import Foundation

enum PhotoResult: Error, Equatable {
    case received, rejected, timedOut, disconnected, cancelled, writeFailed, invalidImage
    case preparationFailed(String)

    var message: String {
        switch self {
        case .received: return "设备已确认接收，请核对微雪屏幕"
        case .rejected: return "设备未能完成推图，请重试"
        case .timedOut: return "等待回执超时，请核对屏幕后重试"
        case .disconnected: return "蓝牙已断开，请重连后重试"
        case .cancelled: return "已取消推图"
        case .writeFailed: return "蓝牙写入失败，请重试"
        case .invalidImage: return "图片格式错误，需要 200 × 200 黑白点阵"
        case .preparationFailed(let reason): return "准备图片失败，" + reason
        }
    }
}

// The firmware has one photo buffer. Reserve it before downloading an image,
// and release it only after the matching acknowledgement or a terminal failure.
@MainActor
final class PhotoTransferQueue {
    private struct Job {
        let id: UInt16
        let send: @MainActor () async throws -> Void
        let completion: CheckedContinuation<PhotoResult, Never>
    }

    private let timeout: Duration
    private var jobs: [Job] = []
    private var worker: Task<Void, Never>?
    private(set) var awaitingAck: UInt16?
    var count: Int { jobs.count }

    init(timeout: Duration = .seconds(15)) { self.timeout = timeout }

    func enqueue(id: UInt16, send: @escaping @MainActor () async throws -> Void) async -> PhotoResult {
        guard !Task.isCancelled else { return .cancelled }
        return await withTaskCancellationHandler {
            await withCheckedContinuation { completion in
                if Task.isCancelled {
                    completion.resume(returning: .cancelled)
                    return
                }
                jobs.append(Job(id: id, send: send, completion: completion))
                if jobs.count == 1 { startNext() }
            }
        } onCancel: {
            Task { @MainActor in self.finish(id: id, result: .cancelled) }
        }
    }

    @discardableResult
    func acknowledge(id: UInt16, ok: Bool) -> Bool {
        // A busy device can reject the begin frame, before the last chunk is sent.
        guard jobs.first?.id == id, !ok || awaitingAck == id else { return false }
        finish(id: id, result: ok ? .received : .rejected)
        return true
    }

    func disconnect() {
        worker?.cancel()
        worker = nil
        awaitingAck = nil
        for job in jobs { job.completion.resume(returning: .disconnected) }
        jobs.removeAll()
    }

    private func startNext() {
        guard let job = jobs.first else { return }
        worker = Task {
            do {
                try Task.checkCancellation()
                try await job.send()
                try Task.checkCancellation()
                awaitingAck = job.id
                try await Task.sleep(for: timeout)
                finish(id: job.id, result: .timedOut)
            } catch {
                guard !Task.isCancelled else { return }
                let result = (error as? PhotoResult) ?? .preparationFailed(GatewayError.describe(error))
                finish(id: job.id, result: result)
            }
        }
    }

    private func finish(id: UInt16, result: PhotoResult) {
        guard let index = jobs.firstIndex(where: { $0.id == id }) else { return }
        let job = jobs.remove(at: index)
        job.completion.resume(returning: result)
        if index == 0 {
            worker?.cancel()
            worker = nil
            awaitingAck = nil
            startNext()
        }
    }
}
