import Foundation
import RimesCore
#if KEYBOARD_LAYOUT_TESTS
@testable import RIMES
#endif

/// 连续打: each sentence the user finishes goes to one of their Macs by itself, for as long as the
/// keyboard shows. Whether it is typed there or goes to the Mailbox is up to the Mac.
///
/// One text is under way at a time, so that they arrive in the order they were written. What is
/// finished meanwhile waits here and then goes as one text. It is not sealed before its turn: the
/// Mac types only what is fresh.
@MainActor final class ContinuousTyping {
    let computer: KeyboardDevices.Computer
    /// False once it has ended. It is still kept then, until the last text has gone.
    private(set) var isOn = true
    /// A text has gone. Says so in words.
    var onSent: ((String) -> Void)?
    /// A text could not go, which ends it. `unsent` went nowhere, so it is the user's to keep.
    var onProblem: ((_ unsent: String, _ words: String) -> Void)?

    private let devices: KeyboardDevices
    private let now: () -> TimeInterval
    private var pace = SendingPace()
    private var waiting = "", unsent = "", problem: String?
    private var underWay = 0
    private var turn: DispatchWorkItem?, look: DispatchWorkItem?
    /// For how long a text is tried again without a connection. The Mac types nothing that is
    /// older than half a minute.
    private static let patience: TimeInterval = 20

    init(to computer: KeyboardDevices.Computer, through devices: KeyboardDevices,
         now: @escaping () -> TimeInterval = { ProcessInfo.processInfo.systemUptime }) {
        self.computer = computer
        self.devices = devices
        self.now = now
    }

    /// The user has finished this.
    func add(_ text: String) {
        guard isOn else { return }
        waiting += text
        sendNext()
    }

    /// Ends it. What is finished still goes, right behind the text that is under way: once it is
    /// sealed it cannot get lost any more. Whoever does not want to hear of it lets go of this.
    func finish() {
        guard isOn else { return }
        isOn = false
        turn?.cancel()
        if !waiting.isEmpty { send() }
    }

    static func ended(_ reason: String = "") -> String { L("连续打停下了。", "Continuous typing has stopped. ") + reason }

    private func sendNext() {
        guard isOn, underWay == 0, turn == nil, !waiting.isEmpty else { return }
        let wait = pace.next(at: now())
        guard wait > 0 else { return send() }
        turn = later(wait) { typing in
            typing.turn = nil
            typing.sendNext()
        }
    }

    private func send() {
        let text = waiting, start = now()
        waiting = ""
        underWay += 1
        devices.send(text, title: "", to: computer, whileWaiting: { [weak self] in
            self.map { $0.isOn && $0.now() - start < Self.patience } ?? false
        }, completion: { [weak self] in self?.passedOn(text, $0, $1) })
    }

    private func passedOn(_ text: String, _ outcome: KeyboardDevices.Outcome, _ message: String) {
        underWay -= 1
        if outcome == .sent {
            onSent?(message)
            lookForReceipts()
        } else {
            // What waits is kept and goes out later. Nothing written after it may get there first.
            // It is no longer in the Buffer, but other text may be, so the words say which one goes.
            if outcome == .refused { unsent += text }
            problem = isOn ? Self.ended(outcome == .waiting ? L("刚才那段连上网络后自动发送", "What you just wrote goes out once there is a connection") : message) : message
            isOn = false
            unsent += waiting
            waiting = ""
        }
        guard let problem else { return sendNext() }
        if underWay == 0 { onProblem?(unsent, problem) }
    }

    /// The keyboard holds no connection that would bring the Mac's receipts, and a text without one
    /// is sent again after a minute. One look is for all that have gone by then.
    private func lookForReceipts() {
        guard look == nil else { return }
        look = later(5) { typing in
            typing.look = nil
            typing.devices.refresh()
        }
    }

    private func later(_ seconds: TimeInterval, _ work: @escaping @MainActor (ContinuousTyping) -> Void) -> DispatchWorkItem {
        let item = DispatchWorkItem { [weak self] in if let self { work(self) } }
        DispatchQueue.main.asyncAfter(deadline: .now() + seconds, execute: item)
        return item
    }
}

/// How fast one text may follow another: a few at once, then one at a time. Each brings a receipt
/// back, and the service takes 60 of both in a minute from one account.
struct SendingPace {
    static let atOnce = 4.0, interval: TimeInterval = 2.5
    private var free = atOnce, last: TimeInterval = 0

    /// 0 if a text may go now, which then counts. Otherwise how long to wait before asking again.
    mutating func next(at now: TimeInterval) -> TimeInterval {
        free = min(Self.atOnce, free + max(0, now - last) / Self.interval)
        last = now
        guard free < 1 else {
            free -= 1
            return 0
        }
        return (1 - free) * Self.interval
    }
}
