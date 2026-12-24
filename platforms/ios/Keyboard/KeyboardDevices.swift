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
    private(set) var isSending = false

    private let defaults: UserDefaults
    private let makeLink: @MainActor (DeviceInboxStore) -> DeviceLink
    private var model: DeviceLinkModel?
    private var modelChanges: AnyCancellable?, inboxChanges: AnyCancellable?
    private static let lastComputerKey = "devices.lastComputer", seenKey = "devices.inboxSeenUntil"

    init(inbox: DeviceInboxStore = .init(), defaults: UserDefaults = .standard,
         makeLink: @escaping @MainActor (DeviceInboxStore) -> DeviceLink = { .onThisPhone(inbox: $0, backgroundTime: .keyboard) }) {
        self.inbox = inbox
        self.defaults = defaults
        self.makeLink = makeLink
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
        let all = state.computers.map { Computer(id: $0.id, name: $0.name) }, last = defaults.string(forKey: Self.lastComputerKey)
        lastComputer = all.first { $0.id.text == last }?.id
        computers = all.filter { $0.id == lastComputer } + all.filter { $0.id != lastComputer }
    }

    /// Hands a text over for one of the user's computers, then calls `completion`. `isPassedOn`: it
    /// is there, on its way, or kept to be sent later. Otherwise it went nowhere, and the user still
    /// needs it. `isSending` is true from this call to that one: with it set only once the task ran,
    /// two taps in a row sent the text twice.
    func send(_ text: String, title: String, to computer: Computer,
              completion: @escaping @MainActor (_ isPassedOn: Bool, _ message: String) -> Void) {
        isSending = true
        onChange?()
        Task {
            let outcome = await passOn(text, title: title, to: computer)
            isSending = false
            onChange?()
            completion(outcome.isPassedOn, outcome.message)
        }
    }

    private func passOn(_ text: String, title: String, to computer: Computer) async -> (isPassedOn: Bool, message: String) {
        let chinese = L("zh", "en") == "zh"
        guard let link = model?.link else { return (false, DeviceLinkText.sending(.signedOut, chinese: chinese)) }
        do {
            let transfer = try await Self.keepingAwake { try await link.send(text, title: title, to: computer.id) }
            let message = DeviceLinkText.transfer(transfer, chinese: chinese)
            switch transfer.state {
            case .waiting, .sent, .delivered:
                defaults.set(computer.id.text, forKey: Self.lastComputerKey)
                orderComputers()
                return (true, message)
            default: return (false, message)
            }
        } catch {
            return (false, DeviceLinkText.sending(error as? DeviceSendError ?? .storage, chinese: chinese))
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
