import Foundation
import RimesCore

extension BackgroundTime {
    /// How the keyboard asks for time: iOS suspends it as soon as it is put away. The system runs the
    /// closure off the main thread and keeps the process awake until it returns. When the time is
    /// up, or there is none to have, it is run (once more) to say so.
    static let keyboard = BackgroundTime { reason, expire in
        let work = DispatchGroup(), isOver = DispatchSemaphore(value: 0)
        work.enter()
        ProcessInfo.processInfo.performExpiringActivity(withReason: reason) { isExpired in
            guard isExpired else { isOver.wait(); return }
            expire()
            // A moment for the work to stop and let go of what it holds.
            _ = work.wait(timeout: .now() + 1)
            isOver.signal()
        }
        return {
            work.leave()
            isOver.signal()
        }
    }
}
