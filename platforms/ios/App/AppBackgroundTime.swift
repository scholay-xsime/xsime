import RimesCore
import UIKit

extension BackgroundTime {
    /// How the app asks for time. When the time is up UIKit says so on the main thread and ends the
    /// app unless it is given back there and then, so the work gets a moment to stop and let go of
    /// what it holds, and the time goes back whether or not it has.
    @MainActor static let app = BackgroundTime(UIApplication.shared)

    private init(_ application: UIApplication) {
        self.init { reason, expire in
            let stretch = Stretch(application)
            stretch.begin(reason) { expire() }
            return { stretch.finish() }
        }
    }

    /// Time that UIKit gave. It is given back once, by the work or by its end.
    private final class Stretch: @unchecked Sendable {
        private let application: UIApplication
        private let work = DispatchGroup()
        private let lock = NSLock()
        private var task = UIBackgroundTaskIdentifier.invalid
        private var isOver = false

        init(_ application: UIApplication) {
            self.application = application
            work.enter()
        }

        func begin(_ reason: String, _ expire: @escaping @Sendable () -> Void) {
            let given = application.beginBackgroundTask(withName: reason) { [self] in
                expire()
                _ = work.wait(timeout: .now() + 1)
                giveBack()
            }
            guard given != .invalid else { expire(); return }
            let isLate = lock.withLock { () -> Bool in
                if !isOver { task = given }
                return isOver
            }
            if isLate { application.endBackgroundTask(given) }
        }

        func finish() {
            work.leave()
            giveBack()
        }

        private func giveBack() {
            let given = lock.withLock { () -> UIBackgroundTaskIdentifier in
                defer { task = .invalid }
                isOver = true
                return task
            }
            if given != .invalid { application.endBackgroundTask(given) }
        }
    }
}
