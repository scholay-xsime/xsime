import Foundation

/// Time asked of the system for a step that must not be cut off half-way when the app goes to the
/// background or the keyboard closes. There are two of them: trading tokens, whose answer would be
/// lost, and whatever is done while holding a lock on a file the app and the keyboard share, since
/// iOS ends a process that it suspends with such a lock (`0xdead10cc`).
///
/// Each process passes its own way of asking, because an extension has no `UIApplication`. One that
/// is never suspended needs none.
public struct BackgroundTime: Sendable {
    /// Asks for time and returns what gives the rest of it back, to be called once. `expire` may be
    /// called on any thread, also before this returns: the time is up, or there was none to have.
    public typealias Begin = @Sendable (_ reason: String, _ expire: @escaping @Sendable () -> Void) -> (@Sendable () -> Void)

    private let begin: Begin

    public init(_ begin: @escaping Begin) { self.begin = begin }

    /// For a process the system does not suspend, such as the Mac's.
    public static let unlimited = BackgroundTime { _, _ in {} }

    /// Runs `work` in time asked for. When the time is up `work` is cancelled, as it is with the
    /// caller; it then has to let go of what it holds and return soon. Where there is no time to
    /// have, it starts cancelled. The time is given back only after `work` has returned.
    public func run<T: Sendable>(_ reason: String, _ work: @escaping @Sendable () async throws -> T) async throws -> T {
        let limit = Limit()
        let end = begin(reason) { limit.reach() }
        defer { end() }
        let task = Task { () async throws -> T in
            if limit.isReached { withUnsafeCurrentTask { $0?.cancel() } }
            return try await work()
        }
        limit.onReach { task.cancel() }
        return try await withTaskCancellationHandler { try await task.value } onCancel: { task.cancel() }
    }

    /// The end of the time, which may come before there is anything to stop.
    private final class Limit: @unchecked Sendable {
        private let lock = NSLock()
        private var reached = false
        private var stop: (@Sendable () -> Void)?

        var isReached: Bool { lock.withLock { reached } }

        func reach() {
            let stop = lock.withLock { () -> (@Sendable () -> Void)? in
                reached = true
                return self.stop
            }
            stop?()
        }

        func onReach(_ stop: @escaping @Sendable () -> Void) {
            let isLate = lock.withLock { () -> Bool in
                self.stop = stop
                return reached
            }
            if isLate { stop() }
        }
    }
}
