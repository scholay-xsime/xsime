import Foundation
import RimesCore
import WatchConnectivity

/// The watch's side of WatchAIHandoff: one message to the iPhone app, which the system wakes
/// in the background to answer it.
final class PhoneLink: NSObject, WCSessionDelegate, @unchecked Sendable {
    private let lock = NSLock()
    private var waiting: [CheckedContinuation<Void, Never>] = []
    private var activated = false

    override init() {
        super.init()
        guard WCSession.isSupported() else { return }
        WCSession.default.delegate = self
        WCSession.default.activate()
    }

    func grant() async throws -> WatchAIHandoff.Grant {
        guard WCSession.isSupported() else { throw WatchAIHandoff.Refusal.unreachable }
        await activation()
        let session = WCSession.default
        guard session.activationState == .activated, session.isReachable else { throw WatchAIHandoff.Refusal.unreachable }
        let reply: [String: Any] = try await withCheckedThrowingContinuation { continuation in
            session.sendMessage(WatchAIHandoff.request, replyHandler: { continuation.resume(returning: $0) },
                                errorHandler: { _ in continuation.resume(throwing: WatchAIHandoff.Refusal.unreachable) })
        }
        return try WatchAIHandoff.decode(reply).get()
    }

    private func activation() async {
        await withCheckedContinuation { (continuation: CheckedContinuation<Void, Never>) in
            lock.lock()
            if activated { lock.unlock(); continuation.resume(); return }
            waiting.append(continuation)
            lock.unlock()
        }
    }

    func session(_ session: WCSession, activationDidCompleteWith state: WCSessionActivationState, error: Error?) {
        lock.lock()
        activated = true
        let ready = waiting; waiting.removeAll()
        lock.unlock()
        ready.forEach { $0.resume() }
    }
}
