import Combine
import RimesCore
import UIKit
#if KEYBOARD_LAYOUT_TESTS
@testable import RIMES
#endif

/// The keyboard's part in passing text between the user's own devices. It asks the service once
/// the keyboard is up, when 信箱 opens and when something is sent, and keeps no connection. None
/// of that happens without Full Access and a sign-in, and typing never waits for it.
@MainActor final class KeyboardDevices {
    /// A computer a text can go to.
    struct Computer: Equatable {
        let id: DeviceID
        let name: String
        /// Whether it can be allowed to type what comes in. Any other would only pile it up.
        let canType: Bool
    }

    /// One for the process: iOS makes a new controller each time the keyboard comes up.
    static let shared = KeyboardDevices()

    /// Texts came in or left, or the devices are different now.
    var onChange: (() -> Void)?
    let inbox: DeviceInboxStore
    /// The received texts, by the names of their files. What they say is read row by row.
    private(set) var items: [DeviceInboxStore.Item] = []
    /// How many of them no list has shown yet, here or in the app.
    private(set) var unread = 0
    private(set) var state = DeviceLinkState()
    /// Where a text can go, the one used last first.
    private(set) var computers: [Computer] = []
    var isSending: Bool { underWay > 0 }
    private var underWay = 0
    /// Ends once the text handed over last has been sealed, or never will be.
    private var lastSealed: AsyncStream<Never>?
    /// Whether a text could be sent to a computer when that was last known: what the plane key does
    /// has to be clear before the devices have been read.
    private(set) var couldSend: Bool

    /// How a text fared. The user has to keep it only after `refused`.
    enum Outcome { case sent, waiting, refused }

    private let defaults: UserDefaults
    private let makeLink: @MainActor (DeviceInboxStore) -> DeviceLink
    private var model: DeviceLinkModel?
    private var modelChanges: AnyCancellable?, inboxChanges: AnyCancellable?
    private static let lastComputerKey = "devices.lastComputer", seenKey = "devices.inboxSeenUntil", couldSendKey = "devices.couldSend"

    init(inbox: DeviceInboxStore = .init(), defaults: UserDefaults = .standard,
         makeLink: @escaping @MainActor (DeviceInboxStore) -> DeviceLink = { .onThisPhone(inbox: $0, backgroundTime: .keyboard) }) {
        self.inbox = inbox
        self.defaults = defaults
        self.makeLink = makeLink
        couldSend = defaults.bool(forKey: Self.couldSendKey)
        DeviceInboxSignal.listen
        inboxChanges = NotificationCenter.default.publisher(for: .deviceInboxChanged).receive(on: DispatchQueue.main)
            .sink { [weak self] _ in self?.reload() }
    }

    // MARK: Receiving

    /// Looks again: the app may have taken texts in, or deleted some.
    func reload() {
        let next = inbox.items()
        guard next != items else { return }
        items = next
        count()
        onChange?()
    }

    private func count() { unread = items.reduce(0) { $0 + (isNew($1) ? 1 : 0) } }

    private func isNew(_ item: DeviceInboxStore.Item) -> Bool {
        item.isNew && item.receivedAt.timeIntervalSince1970 > defaults.double(forKey: Self.seenKey)
    }

    /// The keyboard is up. Without `isAllowed`, Full Access is off or nobody is signed in: then
    /// only what the app has taken in is shown.
    func open(isAllowed: Bool) {
        reload()
        guard isAllowed else {
            model = nil
            modelChanges = nil
            show(DeviceLinkState())
            return
        }
        if model == nil {
            let model = DeviceLinkModel(link: makeLink(inbox))
            self.model = model
            modelChanges = model.$state.sink { [weak self] in self?.show($0) }
        }
        refresh()
    }

    /// Fetches what waits at the service, and sends what could not be sent before.
    func refresh() {
        guard let link = model?.link else { return }
        Task {
            try? await Self.keepingAwake { await link.refresh() }
            reload()
        }
    }

    private func show(_ next: DeviceLinkState) {
        guard next != state else { return }
        state = next
        orderComputers()
        if next.isLoaded {
            couldSend = next.isSignedIn && next.canSend && !computers.isEmpty
            defaults.set(couldSend, forKey: Self.couldSendKey)
        }
        onChange?()
    }

    /// The user is looking at the list. Returns the ones that were new. Without Full Access the
    /// keyboard cannot mark the files, so it keeps to itself how far it has shown them.
    func markSeen(isAllowed: Bool) -> Set<String> {
        let new = items.filter(isNew), unmarked = items.filter(\.isNew)
        if isAllowed, !unmarked.isEmpty {
            // With those shown here before there was Full Access: the app still counts them as new.
            inbox.markSeen(unmarked)
            reload()
        } else if let last = new.map(\.receivedAt).max() {
            defaults.set(last.timeIntervalSince1970, forKey: Self.seenKey)
            count()
            onChange?()
        }
        return Set(new.map(\.id))
    }

    /// False if it is still there.
    func delete(_ id: String) -> Bool {
        guard let item = items.first(where: { $0.id == id }) else { return true }
        let wasFull = inbox.isFull(items)
        inbox.remove([item])
        reload()
        if wasFull, !inbox.isFull(items), let link = model?.link { Task { try? await Self.keepingAwake { await link.inboxHasRoom() } } }
        return !items.contains { $0.id == id }
    }

    // MARK: Sending

    /// Nil until something has been sent, or once that computer has gone.
    private(set) var lastComputer: DeviceID?

    private func orderComputers() {
        let all = state.computers.map { Computer(id: $0.id, name: $0.name, canType: $0.platform == .macos) }, last = defaults.string(forKey: Self.lastComputerKey)
        lastComputer = all.first { $0.id.text == last }?.id
        computers = all.filter { $0.id == lastComputer } + all.filter { $0.id != lastComputer }
    }

    /// Hands a text over for one of the user's computers, then calls `completion`. `sent`: it is
    /// there or on its way. `waiting`: it is kept, to be sent later. `refused`: it went nowhere.
    /// `isSending` is true from this call to that one: with it set only once the task ran, two taps
    /// in a row sent the text twice.
    ///
    /// As long as `whileWaiting` says so, a text that has to wait is tried again every two seconds.
    func send(_ text: String, title: String, to computer: Computer, whileWaiting: @escaping @MainActor () -> Bool = { false },
              completion: @escaping @MainActor (_ outcome: Outcome, _ message: String) -> Void) {
        let order = (before: lastSealed, own: AsyncStream<Never>.makeStream())
        lastSealed = order.own.stream
        underWay += 1
        onChange?()
        Task {
            defer { order.own.continuation.finish() }
            let (outcome, message) = await passOn(text, title: title, to: computer, after: order.before, sealed: order.own.continuation, whileWaiting: whileWaiting)
            underWay -= 1
            onChange?()
            completion(outcome, message)
        }
    }

    private func passOn(_ text: String, title: String, to computer: Computer, after before: AsyncStream<Never>?,
                        sealed: AsyncStream<Never>.Continuation, whileWaiting: @MainActor () -> Bool) async -> (Outcome, String) {
        let chinese = L("zh", "en") == "zh"
        guard let link = model?.link else { return (.refused, DeviceLinkText.sending(.signedOut, chinese: chinese)) }
        do {
            var transfer = try await Self.keepingAwake {
                // However long the one before takes to leave, this one is only sealed after it.
                if let before { for await _ in before {} }
                return try await link.send(text, title: title, to: computer.id) { sealed.finish() }
            }
            while transfer.state == .waiting, whileWaiting() {
                try await Task.sleep(nanoseconds: 2_000_000_000)
                guard whileWaiting() else { break }
                let id = transfer.id, next = try await Self.keepingAwake {
                    await link.refresh()
                    return await link.currentState.transfers.first { $0.id == id }
                }
                // Signing out takes with it what has not been sent.
                guard let next else { throw DeviceSendError.signedOut }
                transfer = next
            }
            let message = DeviceLinkText.transfer(transfer, chinese: chinese)
            switch transfer.state {
            case .waiting, .sent, .delivered:
                defaults.set(computer.id.text, forKey: Self.lastComputerKey)
                orderComputers()
                return (transfer.state == .waiting ? .waiting : .sent, message)
            default: return (.refused, message)
            }
        } catch {
            return (.refused, DeviceLinkText.sending(error as? DeviceSendError ?? .storage, chinese: chinese))
        }
    }

    // MARK: Staying awake

    /// iOS suspends a keyboard as soon as it is put away. This asks for the time to finish what the
    /// user started, so that a text has left before the keyboard does. The link itself sees to it
    /// that the keyboard is never suspended while it holds a file lock.
    private nonisolated static func keepingAwake<T: Sendable>(_ work: @escaping @Sendable () async throws -> T) async throws -> T {
        try await BackgroundTime.keyboard.run("Text between the user's devices", work)
    }
}
