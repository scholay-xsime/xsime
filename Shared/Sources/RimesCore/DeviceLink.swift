import CryptoKit
import Foundation

// One device's part in its account: pairing, sending and receiving text, settings sync.
// The rules are docs/protocols/pairing.md, envelope.md and settings-sync.md.

// MARK: What the screens show

/// A device of the account as this one knows it. Its name is its own claim.
public struct LinkedDevice: Identifiable, Equatable, Sendable {
    public enum Status: Equatable, Sendable {
        case paired
        /// Allowed here, but nothing has arrived from it yet. Nothing is sent to it before.
        case waiting
        /// Paired, but not signed in to the account at the moment.
        case away
        /// In the account, and not paired with this device.
        case unpaired
    }

    public let id: DeviceID
    public let name: String
    public let platform: DevicePlatform
    public let status: Status
    public let pairedAt: Date?
    public let lastSeen: Date?

    public init(id: DeviceID, name: String, platform: DevicePlatform, status: Status, pairedAt: Date? = nil, lastSeen: Date? = nil) {
        self.id = id
        self.name = name
        self.platform = platform
        self.status = status
        self.pairedAt = pairedAt
        self.lastSeen = lastSeen
    }
}

public enum DevicePairingFailure: Equatable, Sendable {
    /// The other side said no.
    case declined
    case expired
    /// The two clocks are more than ten minutes apart.
    case clocksDiffer
    /// The computer had removed this phone. The phone is signed out now and has to sign in anew.
    case removedBefore
    /// This phone had removed the computer. It is the computer that has to sign in anew.
    case computerRemovedBefore
    /// Two devices used one code: somebody else saw it. Neither is trusted.
    case codeSeenElsewhere
    /// What was scanned is not a pairing code.
    case notACode
    /// The code is from a newer version of the app.
    case needsUpdate
    /// The computer is not signed in to the same account.
    case otherAccount
    case storage
    case service(DeviceCloudError)
}

public enum DevicePairingState: Equatable, Sendable, CustomStringConvertible, CustomDebugStringConvertible, CustomReflectable {
    case idle
    /// On the computer: show this as a QR code until then.
    case showing(code: String, until: Date)
    /// On the computer: a phone has scanned the code. Its name is its own claim.
    case asking(name: String, platform: DevicePlatform)
    /// On the computer: allowed, and the phone has not answered yet.
    case confirming(name: String)
    /// On the phone: waiting for somebody to allow it on the computer.
    case waiting
    case paired(name: String)
    case failed(DevicePairingFailure)

    /// Never prints the code: it lets a phone in.
    public var description: String {
        switch self {
        case .idle: return "idle"
        case .showing: return "showing"
        case .asking: return "asking"
        case .confirming: return "confirming"
        case .waiting: return "waiting"
        case .paired: return "paired"
        case .failed(let failure): return "failed(\(failure))"
        }
    }
    public var debugDescription: String { description }
    public var customMirror: Mirror { Mirror(self, children: [:]) }
}

public enum DeviceTransferFailure: String, Codable, Equatable, Sendable {
    /// The other device is not signed in to the account.
    case recipientAway
    /// Too much is waiting for the other device already.
    case recipientFull
    case tooLarge
    case membership
    /// This device's clock is days behind, so that a text has expired before it is sent.
    case clockBehind
}

/// One text sent from here, by how far it got. The text itself is not kept.
public struct DeviceTransfer: Identifiable, Equatable, Sendable {
    public enum State: Equatable, Sendable {
        /// Not at the service yet; tried again until it expires.
        case waiting
        /// At the service, until the other device fetches it.
        case sent
        /// The other device has it, to be confirmed there.
        case delivered
        case tooLong
        case blocked
        /// The other device needs an update.
        case unsupported
        /// The other device did not take it: it had lost its record of what it has had, and
        /// cannot tell whether this was in it. In ten minutes it can.
        case uncertain
        case refused
        /// Nobody fetched it in seven days.
        case expired
        case failed(DeviceTransferFailure)
    }

    public let id: String
    public let device: DeviceID
    public let deviceName: String
    public let createdAt: Date
    public let state: State
}

public enum SettingsSyncProblem: Equatable, Sendable {
    /// What the service holds is older than what this device has seen, or gone. Nothing here
    /// was changed. Resetting puts this device's settings in its place.
    case rolledBack
    case needsUpdate
    case unreadable
    /// The settings could not be changed here; they are as they were.
    case couldNotApply
    case membership
    case storage
    case service(DeviceCloudError)
}

public enum SettingsSyncState: Equatable, Sendable {
    case off
    case working
    case upToDate(Date)
    /// Other devices have the key and have been asked. One of them has to be running.
    case waitingForKey
    case failed(SettingsSyncProblem)
}

public enum DeviceLinkProblem: Equatable, Sendable {
    /// Something waits at the service that by this device's clock has expired or is not yet
    /// written. It is taken in once the clocks of the two devices agree.
    case clock
    /// This device's clock is days behind the service's. What the other devices have to hear from
    /// it goes out once the clock is right.
    case clockBehind
    case storage
    /// A newer version of the app wrote what is stored here.
    case newerData
    case service(DeviceCloudError)
}

public struct DeviceLinkState: Equatable, Sendable {
    /// False until the first look at what is stored.
    public internal(set) var isLoaded = false
    public internal(set) var isSignedIn = false
    /// Whether the account may send to its devices, and whether it may sync. Members only.
    /// Receiving, listing and removing devices need neither.
    public internal(set) var canSend = false
    public internal(set) var canSync = false
    /// The name other devices see for this one.
    public internal(set) var name = ""
    /// The devices this one trusts, the latest first.
    public internal(set) var devices: [LinkedDevice] = []
    /// The account's other devices, not paired with this one.
    public internal(set) var unpaired: [LinkedDevice] = []
    public internal(set) var pairing = DevicePairingState.idle
    /// Texts sent from here in the last days, the latest first.
    public internal(set) var transfers: [DeviceTransfer] = []
    public internal(set) var sync = SettingsSyncState.off
    public internal(set) var problem: DeviceLinkProblem?
    /// Rises with every change, so that a late one can be told apart.
    var revision = 0

    public init() {}

    /// The devices a text can be sent to now. One that signed out and came back is a new device.
    /// The old one, which nothing reaches any more, is not offered beside it under the same name.
    public var recipients: [LinkedDevice] {
        let here = devices.filter { $0.status == .paired }
        return devices.filter { device in
            device.status == .paired || device.status == .away && !here.contains { $0.name == device.name && $0.platform == device.platform }
        }
    }
    public var phones: [LinkedDevice] { recipients.filter { !$0.platform.isComputer } }
    public var computers: [LinkedDevice] { recipients.filter(\.platform.isComputer) }
}

// MARK: What the apps provide

/// A text from another device, already decrypted and checked.
public struct ReceivedDeviceText: Equatable, Sendable, CustomStringConvertible, CustomDebugStringConvertible, CustomReflectable {
    /// The same for the same message, should it arrive again after a crash.
    public let id: String
    public let text: String
    public let title: String
    public let device: DeviceID
    public let deviceName: String
    public let platform: DevicePlatform
    public let sentAt: Date

    public init(id: String, text: String, title: String, device: DeviceID, deviceName: String, platform: DevicePlatform, sentAt: Date) {
        self.id = id
        self.text = text
        self.title = title
        self.device = device
        self.deviceName = deviceName
        self.platform = platform
        self.sentAt = sentAt
    }

    public var description: String { "ReceivedDeviceText" }
    public var debugDescription: String { description }
    public var customMirror: Mirror { Mirror(self, children: [:]) }
}

public enum DeviceInboxAnswer: Equatable, Sendable {
    /// It is on disk, waiting for the user.
    case accepted
    case tooLarge
    /// The user does not want anything from this device.
    case blocked
    /// There is no room, or it cannot be written now. The text stays at the service.
    case later
}

/// Where received texts go on this device.
public protocol DeviceTextInbox: Sendable {
    /// Stores a text for the user to look at. It has to be on disk before this answers
    /// `.accepted`. A text must never be typed, or put into the buffer, without the user.
    func receive(_ text: ReceivedDeviceText) async -> DeviceInboxAnswer
}

public enum DeviceSendError: Error, Equatable, Sendable {
    case empty
    case tooLong
    case notPaired
    /// The phone has not confirmed the pairing yet.
    case notConfirmed
    case membership
    case signedOut
    case storage
}

// MARK: The device

/// Runs this device's part. One per process; the app and its keyboard may both have one over
/// the same storage. Nothing here runs unless the user is signed in and uses it, and nothing
/// here can hold up typing: all of it happens away from the main thread.
public actor DeviceLink {
    public static let maximumCharacters = 20_000

    let cloud: DeviceCloud
    let storage: DeviceLinkStorage
    let inbox: DeviceTextInbox?
    let settings: SyncedSettingsSource?
    /// This computer's clipboard, for the phones of its user. Nil on a phone.
    let clipboard: DeviceClipboardSource?
    let now: @Sendable () -> Date
    let platform: DevicePlatform
    private let systemName: String
    private let backgroundTime: BackgroundTime
    /// Seconds between two looks at the inbox while a pairing is open, and before the first
    /// new attempt after a connection broke. Everything else that waits is counted in minutes
    /// of thirty of these, so that a test need not take that long.
    let pace: TimeInterval
    private var minute: TimeInterval { pace * 30 }

    private(set) var state = DeviceLinkState()
    private var observers: [@Sendable (DeviceLinkState) -> Void] = []

    /// What was last read or written. Another process may have changed the stored one since.
    var vault: DeviceVault?
    private var entitlements: Set<String>?
    /// Whether the service knows which device this sign-in runs on, as far as this process has seen.
    private var isRegistered = false
    private var registering: Task<DeviceVault, Error>?
    private var listed: [DeviceID: LinkedDevice]?

    private var isRunning = false
    private var connection: Task<Void, Never>?
    /// Another process of this app has the connection. Two that took it back from each other
    /// would do so for ever: this one asks now and then, until there is a new reason to connect.
    private var isReplaced = false
    /// Whether something cannot be sent because of this device's clock.
    private var isClockBehind = false
    private(set) var isFetching = false, flushing: Task<Void, Never>?
    private var fetchAgain = false, flushAgain = false
    /// Whatever has not been answered is sent again when the app starts, and when a connection stands anew.
    private var isFreshStart = true
    var isSyncing = false, syncAgain = false, wantsReset = false
    var syncDelay: Task<Void, Never>?
    /// The next look that nothing at the service will prompt.
    private var alarm: (at: ContinuousClock.Instant, task: Task<Void, Never>)?

    private var host: PairingHost?
    /// When the user was asked about a phone.
    private var askedAt: ContinuousClock.Instant?
    /// Codes that have done their work. They are watched until their time is up, in case a
    /// second device turns up with one.
    private var usedHosts: [PairingHost] = []
    private var guest: PairingGuest?
    /// On the phone: pairings that the computer can still take back, for that reason.
    private var usedGuests: [PairingGuest] = []
    private var pairingDevice: DeviceID?
    private var pairingWatch: Task<Void, Never>?

    /// Requests for a computer's clipboard that this process waits on, by their numbers.
    var clipboardWaiters: [Data: ClipboardWaiter] = [:]
    /// The computers that are being asked, from the tap on.
    var clipboardAsking: Set<DeviceID> = []
    /// On a computer: when each phone last got past the limit on how often it may ask.
    var clipboardAsked: [DeviceID: ContinuousClock.Instant] = [:]

    init(cloud: DeviceCloud, storage: DeviceLinkStorage, platform: DevicePlatform, name: String, inbox: DeviceTextInbox?,
         settings: SyncedSettingsSource?, clipboard: DeviceClipboardSource? = nil, backgroundTime: BackgroundTime = .unlimited, pace: TimeInterval = 2,
         now: @escaping @Sendable () -> Date = { Date() }) {
        self.cloud = cloud
        self.storage = storage
        self.platform = platform
        systemName = DeviceRecord.displayName(name, fallback: platform.rawValue)
        self.inbox = inbox
        self.settings = settings
        self.clipboard = clipboard
        self.backgroundTime = backgroundTime
        self.pace = pace
        self.now = now
    }

    var clock: UInt64 { UInt64(max(0, now().timeIntervalSince1970)) }

    // MARK: State

    /// Calls the handler with the state now and after every change, in order, on no particular thread.
    public func observe(_ handler: @escaping @Sendable (DeviceLinkState) -> Void) {
        observers.append(handler)
        handler(state)
    }

    public var currentState: DeviceLinkState { state }

    func publish(_ change: (inout DeviceLinkState) -> Void = { _ in }) {
        var next = state
        change(&next)
        next.isSignedIn = entitlements != nil
        next.canSend = entitlements?.contains(DeviceEntitlement.relay) ?? false
        next.canSync = entitlements?.contains(DeviceEntitlement.sync) ?? false
        next.name = vault?.name ?? systemName
        next.devices = (vault?.peers ?? []).reversed().compactMap { peer in
            guard let record = vault?.record(of: peer.id) else { return nil }
            let seen = listed?[peer.id]
            return LinkedDevice(id: peer.id, name: record.shownName, platform: record.platform,
                                status: !peer.confirmed ? .waiting : listed != nil && seen == nil ? .away : .paired,
                                pairedAt: peer.pairedAt, lastSeen: seen?.lastSeen)
        }
        next.unpaired = (listed ?? [:]).values.filter { vault?.peer($0.id) == nil }.sorted { ($1.lastSeen ?? .distantPast) < ($0.lastSeen ?? .distantPast) }
        if vault?.sync?.enabled != true { next.sync = .off } else if next.sync == .off { next.sync = .working }
        // It stands until the clock is right, whatever the service answers to other things.
        if next.problem == nil || next.problem == .clockBehind { next.problem = isClockBehind ? .clockBehind : nil }
        if next != state {
            next.revision += 1
            state = next
            observers.forEach { $0(next) }
        }
        reconsiderConnection()
    }

    private func showTransfers(_ outbox: DeviceOutbox) {
        // Reading a device's name checks the signature on its record: once for all texts to it.
        var names: [DeviceID: String] = [:]
        let transfers = outbox.entries.filter { $0.kind == .text }.reversed().map { entry in
            let name = names[entry.recipient] ?? shownName(of: entry.recipient)
            names[entry.recipient] = name
            return transfer(entry, to: name)
        }
        isClockBehind = outbox.isClockBehind(now: now())
        publish { $0.transfers = transfers }
    }

    private func shownName(of device: DeviceID) -> String { vault?.record(of: device)?.shownName ?? "" }

    private func transfer(_ entry: DeviceOutbox.Entry, to name: String) -> DeviceTransfer {
        let state: DeviceTransfer.State
        switch entry.state {
        case .waiting, .sent:
            state = now() > entry.expiresAt ? .expired : entry.state == .waiting ? .waiting : .sent
        case .accepted: state = .delivered
        case .rejected(.tooLarge): state = .tooLong
        case .rejected(.blocked): state = .blocked
        case .rejected(.unsupported): state = .unsupported
        case .rejected(.uncertain): state = .uncertain
        case .rejected: state = .refused
        case .failed(let failure): state = .failed(failure)
        }
        return DeviceTransfer(id: DeviceBase64.encode(entry.id), device: entry.recipient, deviceName: name, createdAt: entry.createdAt, state: state)
    }

    /// Notes what went wrong outside a pairing or a sync, for the devices screen.
    func note(_ error: Error) {
        switch error {
        case let error as DeviceCloudError:
            if error == .signedOut { entitlements = nil }
            if error == .notRegistered || error == .deviceBound || error == .signedOut { isRegistered = false }
            // Without keys there is nothing to be told about: they were deleted while this ran.
            publish { $0.problem = error == .signedOut || vault == nil ? nil : .service(error) }
        case DeviceStorageError.newer: publish { $0.problem = .newerData }
        case is CancellationError: break
        default: publish { $0.problem = .storage }
        }
    }

    // MARK: Stored state

    /// Runs one step with what is stored, alone among all processes that share it. A step cannot
    /// wait for anything, neither the service nor the app nor the user: iOS ends a process that
    /// it suspends with the lock in its hands, and `backgroundTime` puts that off for a while only.
    private func alone<T: Sendable>(_ step: @escaping @Sendable (isolated DeviceLink) throws -> T) async throws -> T {
        let storage = storage
        return try await backgroundTime.run("Devices") {
            let lock = try await storage.lock()
            defer { lock.release() }
            return try await step(self)
        }
    }

    /// Runs one change to what is stored. The vault given is as it is now; the change keeps its
    /// own with `keep`.
    @discardableResult
    func locked<T: Sendable>(_ change: @escaping @Sendable (isolated DeviceLink, DeviceVault) throws -> T) async throws -> T {
        try await alone { link in
            guard let stored = try link.storage.vault() else {
                link.vault = nil
                throw DeviceCloudError.notRegistered
            }
            link.vault = stored
            return try change(link, stored)
        }
    }

    /// The same, for a change to nothing but the vault. Returns what is stored then.
    @discardableResult
    private func changeVault(_ change: @escaping @Sendable (inout DeviceVault) -> Void) async throws -> DeviceVault {
        try await locked { link, stored in
            var next = stored
            change(&next)
            try link.keep(next)
            return next
        }
    }

    func keep(_ next: DeviceVault) throws {
        guard next != vault else { return }
        try storage.save(next)
        vault = next
    }

    /// The stored keys, made now if this is not a device yet.
    @discardableResult
    func ownVault() async throws -> DeviceVault {
        try await alone { link in
            if let stored = try link.storage.vault() {
                link.vault = stored
                return stored
            }
            link.isRegistered = false
            let made = DeviceVault(identity: DeviceIdentity(), host: link.storage.host, name: link.systemName)
            try link.storage.begin(made)
            link.vault = made
            return made
        }
    }

    func ownRecord(_ vault: DeviceVault) throws -> DeviceRecord {
        try DeviceRecord(identity: vault.identity(), platform: platform, name: vault.name, sequence: vault.sequence)
    }

    /// Forgets keys, trusted devices, sync key and what is under way. The next use makes a new device.
    private func forget() async throws {
        try await alone { link in
            try link.storage.erase()
            link.vault = nil
            link.isRegistered = false
            link.listed = nil
            link.usedHosts = []
            link.usedGuests = []
        }
        endPairing(.idle)
        isClockBehind = false
        publish { $0.transfers = []; $0.problem = nil }
    }

    // MARK: Life

    /// Reads what is stored and, while there is something to wait for (a paired device, an open
    /// pairing, settings sync), keeps a connection to the service. For an app that keeps running.
    public func start() async {
        isRunning = true
        isReplaced = false
        await look()
    }

    /// Closes the connection, for an app that goes to the background.
    public func stop() {
        isRunning = false
        alarm?.task.cancel()
        alarm = nil
        reconsiderConnection()
    }

    /// Reads what is stored, without asking the service anything.
    public func look() async {
        entitlements = await cloud.entitlements()
        do {
            // Now, and not with the first message: whatever was written before a record of seen
            // messages was started anew has to be refused.
            if try storage.needsRepair(now: clock) { try await alone { try $0.storage.repair(now: $0.clock) } }
            vault = try storage.vault()
            if vault != nil {
                var outbox = try storage.outbox()
                outbox.prune(now: now())
                showTransfers(outbox)
            }
            publish { $0.isLoaded = true; if $0.problem == .storage || $0.problem == .newerData { $0.problem = nil } }
        } catch {
            publish { $0.isLoaded = true }
            note(error)
        }
    }

    /// One round: takes in what waits, sends what is left to send, syncs. For a keyboard, or an
    /// app that was just opened. Does nothing for a device that was never used for this.
    public func refresh() async {
        isReplaced = false
        await round()
    }

    private func round() async {
        await look()
        guard entitlements != nil, vault != nil else { return }
        await fetch()
        await flush()
        await syncNow()
    }

    /// The user signed in, or the account changed at the service.
    public func accountChanged() async {
        isRegistered = false
        listed = nil
        await refresh()
    }

    /// The user signed out, or deleted the account: this stops being one of its devices. Call it
    /// for the user's own choice only. A sign-in the service has ended keeps everything, and
    /// signing in to the same account again goes on from there.
    public func signedOut() async {
        entitlements = nil
        do {
            try await forget()
        } catch {
            note(error)
        }
        publish()
    }

    private var isPairing: Bool {
        switch state.pairing {
        case .showing, .asking, .confirming, .waiting: return true
        case .idle, .paired, .failed: return false
        }
    }

    /// Opens or closes the connection to match what there is to wait for.
    private func reconsiderConnection() {
        let isWanted = isRunning && !isReplaced && entitlements != nil && (isPairing || !usedHosts.isEmpty || !(vault?.peers.isEmpty ?? true) || vault?.sync?.enabled == true)
        if isWanted, connection == nil {
            connection = Task { [weak self] in await self?.listen() }
        } else if !isWanted, let running = connection {
            running.cancel()
            connection = nil
        }
    }

    private func listen() async {
        var failures = 0
        while !Task.isCancelled {
            let start = ContinuousClock.now
            do {
                try await register()
                for try await event in try await cloud.events() {
                    // Closed here while it was busy with the last event. If it hears now that it was
                    // replaced, that is by the connection this device itself has opened since.
                    guard !Task.isCancelled else { break }
                    switch event {
                    case .ready:
                        isFreshStart = true
                        await loadDevices()
                        await fetch()
                        await flush()
                        await syncNow()
                    case .relay: await fetch()
                    case .storage: await syncNow()
                    case .devices:
                        await loadDevices()
                        if state.sync == .waitingForKey { await syncNow() }
                    case .replaced:
                        isReplaced = true
                        wake(in: 2 * minute)
                    }
                }
            } catch {
                if !Task.isCancelled { note(error) }
                // The keys, or the sign-in, are gone: whatever brings them back starts this again.
                if entitlements == nil { break }
            }
            if isReplaced { break }
            // One that held for a while starts over. One that is cut at once slows down.
            failures = start.duration(to: .now) > .seconds(60) ? 1 : failures + 1
            let wait = min(60, pace / 2 * pow(2, Double(min(failures, 10) - 1)))
            try? await Task.sleep(nanoseconds: UInt64(wait * .random(in: 0.75...1.25) * 1_000_000_000))
            // A connection that cannot be held is made up for by asking.
            if !Task.isCancelled, failures > 1 {
                await fetch()
                await flush()
            }
        }
        if !Task.isCancelled { connection = nil }
    }

    /// Looks again by itself after this long, for as long as the app runs. There is one such look
    /// at a time, the soonest.
    private func wake(in seconds: TimeInterval) {
        guard isRunning else { return }
        let at = ContinuousClock.now.advanced(by: .seconds(seconds))
        if let alarm, alarm.at <= at { return }
        alarm?.task.cancel()
        alarm = (at, Task { [weak self] in
            try? await Task.sleep(until: at, clock: .continuous)
            guard !Task.isCancelled else { return }
            await self?.wakeUp()
        })
    }

    private func wakeUp() async {
        alarm = nil
        await round()
        if isReplaced { wake(in: 2 * minute) }
    }

    /// Tries once more in about a minute what failed while the connection stands: no event of the
    /// service would prompt it.
    func retryLater(after error: Error) {
        switch error {
        case DeviceCloudError.offline, DeviceCloudError.busy, DeviceCloudError.notRegistered, DeviceStorageError.unavailable:
            wake(in: minute * .random(in: 0.75...1.25))
        default: break
        }
    }

    // MARK: This device at the service

    /// How far the service's number for this device's record may be ahead of the one here. More
    /// is not a count that was lost, and to follow it would use up all numbers there are.
    private static let maximumLead: UInt64 = 1_000_000

    /// Makes sure the service knows which device this sign-in runs on. Whoever asks while that is
    /// under way waits for it: two at once would refuse each other's record.
    @discardableResult
    func register() async throws -> DeviceVault {
        if let registering { return try await registering.value }
        let task = Task { try await registerNow() }
        registering = task
        defer { registering = nil }
        return try await task.value
    }

    private func registerNow() async throws -> DeviceVault {
        guard let granted = await cloud.entitlements() else { throw DeviceCloudError.signedOut }
        entitlements = granted
        var own = try await ownVault()
        if isRegistered { return own }
        let list = try await cloud.devices()
        if list.account != own.account {
            // Keys and trust belong to one account.
            if own.account != nil {
                try await forget()
                try await ownVault()
            }
            own = try await changeVault { $0.account = list.account }
        }
        let name = own.chosenName ?? systemName
        if let current = list.devices.first(where: \.isCurrent).flatMap({ try? DeviceRecord(signed: $0.record) }) {
            guard current.id == (try own.identity().id) else { throw DeviceCloudError.deviceBound }
            if current.sequence == own.sequence, current.name == name, own.name == name {
                isRegistered = true
                take(list)
                return own
            }
        }
        try await announce(name)
        isRegistered = true
        take(list)
        guard let vault else { throw DeviceStorageError.unavailable }
        return vault
    }

    private func announce(_ name: String) async throws {
        for _ in 0..<4 {
            let own = try await changeVault { $0.sequence += 1; $0.name = name }
            do {
                return try await cloud.register(record: ownRecord(own).signed)
            } catch DeviceCloudError.staleRecord(let sequence) where sequence <= own.sequence + Self.maximumLead {
                try await changeVault { $0.sequence = max($0.sequence, sequence) }
            } catch DeviceCloudError.deviceRemoved {
                // Another device of the account removed this one, which is for good. It starts
                // anew, with nobody it trusts and nobody who trusts it.
                let account = own.account
                try await forget()
                try await ownVault()
                try await changeVault { $0.account = account }
            }
        }
        throw DeviceCloudError.busy
    }

    /// Reads the service's list. It says who is signed in and what they call themselves. It
    /// never makes a device trusted.
    private func take(_ list: CloudDeviceList) {
        guard let own = vault, let me = try? own.identity().id else { return }
        var seen: [DeviceID: LinkedDevice] = [:]
        for device in list.devices {
            guard let record = try? DeviceRecord(signed: device.record), record.id != me else { continue }
            seen[record.id] = LinkedDevice(id: record.id, name: record.shownName, platform: record.platform, status: .unpaired, lastSeen: device.lastSeen)
        }
        listed = seen
    }

    /// Asks the service for the account's devices, and makes this one of them.
    public func loadDevices() async {
        do {
            try await register()
            let list = try await cloud.devices()
            take(list)
            let renewed = list.devices.compactMap { try? DeviceRecord(signed: $0.record) }
            try await changeVault { vault in renewed.forEach { vault.renew($0) } }
            publish { if $0.problem != .clock { $0.problem = nil } }
        } catch {
            note(error)
        }
    }

    /// Changes the name other devices see. An empty one goes back to the system's.
    public func rename(_ name: String) async {
        do {
            try await register()
            let chosen = DeviceRecord.displayName(name, fallback: "")
            try await changeVault { $0.chosenName = chosen.isEmpty ? nil : chosen }
            try await announce(chosen.isEmpty ? systemName : chosen)
            publish { $0.problem = nil }
        } catch {
            note(error)
        }
    }

    // MARK: Removing

    /// How long a device that has taken on to replace the sync key has for it, before the others do.
    static let replacementTime: TimeInterval = 86_400

    /// Stops trusting a device, for good. That holds here at once; telling the service and the
    /// other devices, and replacing the sync key, is made up for later when it fails now.
    public func remove(_ device: DeviceID) async {
        do {
            let isWaiting = try await locked { link, stored in
                guard device != (try stored.identity().id) else { return false }
                // It has not answered yet, so nobody else has heard of it, nor does the user mean for good.
                if stored.peer(device)?.confirmed == false { return true }
                var next = stored
                try link.drop(device, replacingKeyFrom: link.now(), in: &next)
                if !next.removalsToReport.contains(device) { next.removalsToReport.append(device) }
                next.announce(removalOf: device, rotates: next.sync?.isReplacingKey ?? false)
                try link.keep(next)
                return false
            }
            if isWaiting {
                await withdraw(device)
            } else {
                listed?[device] = nil
                publish()
            }
        } catch {
            note(error)
        }
        await flush()
        await syncNow()
    }

    /// What removing means on this device, whoever asked for it. `date`: from when on the sync
    /// key is replaced here, or nil if that device cannot know it.
    func drop(_ device: DeviceID, replacingKeyFrom date: Date?, in vault: inout DeviceVault) throws {
        vault.remove(device, replacingKeyFrom: date)
        try dropMail(for: device)
    }

    /// Takes over from another device that one was removed, and passes it on to the others. They
    /// may not know the one this comes from.
    func learn(_ device: DeviceID, from source: DeviceID, rotates: Bool, replacingKeyFrom date: Date?, in vault: inout DeviceVault) throws {
        try drop(device, replacingKeyFrom: date, in: &vault)
        vault.announce(removalOf: device, rotates: rotates || vault.sync?.isReplacingKey ?? false, except: source)
    }

    private func dropMail(for device: DeviceID) throws {
        var outbox = try storage.outbox()
        outbox.removeAll(for: device)
        try storage.save(outbox)
        showTransfers(outbox)
    }

    // MARK: Pairing

    /// How long the user is asked about a phone. Less than the phone waits for an answer.
    private static let askingMinutes = 4.0

    /// On the computer: makes a code and shows it for five minutes.
    public func showCode() async {
        await closePairing()
        do {
            let own = try await register()
            guard entitlements?.contains(DeviceEntitlement.relay) == true else { throw DeviceCloudError.membership }
            let next = PairingHost(identity: try own.identity(), record: try ownRecord(own))
            host = next
            publish { $0.pairing = .showing(code: next.code.text, until: now().addingTimeInterval(PairingCode.lifetime)); $0.problem = nil }
            watchPairing()
        } catch {
            failPairing(error)
        }
    }

    /// On the computer: the user confirms that the phone asking is their own.
    public func allowPairing() async {
        guard var asked = host, case .asking(let name, _) = state.pairing else { return }
        do {
            let (device, answer) = try asked.allow(now: now())
            // Trusted first, told second: an answer to a phone this device does not know would mislead it.
            host = nil
            askedAt = nil
            try await locked { link, stored in
                var next = stored
                try next.add(device, confirmed: false, now: link.now())
                try link.keep(next)
            }
            host = asked
            pairingDevice = device.id
            publish { $0.pairing = .confirming(name: name) }
            // Should this fail, the phone asks again and gets the same answer.
            try? await deliver(answer, to: device.id)
            // It may have signed in only after the list was read.
            await loadDevices()
        } catch {
            failPairing(error)
        }
    }

    public func declinePairing() async { await refuse(.idle) }

    private func refuse(_ result: DevicePairingState) async {
        guard var asked = host, case .asking = state.pairing else { return }
        let refusal = try? asked.decline(now: now())
        host = asked
        endPairing(result)
        if let refusal { try? await deliver(refusal.answer, to: refusal.device) }
    }

    /// On the phone: takes what the camera read, asks the computer, and waits for the answer.
    public func scan(_ text: String) async {
        endPairing(.idle)
        do {
            // Read first: a picture of something else must not make this a device.
            let code = try PairingCode(scanned: text)
            // Its keys are not wanted here any more, and asking would not change that.
            guard try storage.vault()?.removed.contains(code.computer) != true else { return endPairing(.failed(.computerRemovedBefore)) }
            let own = try await register()
            let next = try PairingGuest(scanned: text, identity: own.identity(), record: ownRecord(own), now: now())
            guest = next
            publish { $0.pairing = .waiting; $0.problem = nil }
            try await deliver(next.request, to: next.code.computer)
            watchPairing()
        } catch {
            failPairing(error)
        }
    }

    /// Closes the pairing screen. One that is under way is given up, and a phone that is asking
    /// is told no; a finished one stands.
    public func closePairing() async {
        if case .asking = state.pairing { await refuse(.idle) } else { endPairing(.idle) }
    }

    private func endPairing(_ result: DevicePairingState) {
        if let host, !host.isOpen {
            usedHosts.append(host)
            dropUsedCodesLater()
        }
        host = nil
        guest = nil
        askedAt = nil
        pairingDevice = nil
        pairingWatch?.cancel()
        pairingWatch = nil
        publish { $0.pairing = result }
    }

    /// Codes that have done their work are watched until their time is up.
    private func dropUsedCodesLater() {
        Task { [weak self] in
            try? await Task.sleep(nanoseconds: UInt64((PairingCode.lifetime + 1) * 1_000_000_000))
            await self?.dropUsedCodes()
        }
    }

    private func dropUsedCodes() {
        usedHosts.removeAll { $0.isExpired() }
        usedGuests.removeAll { $0.isExpired() }
        reconsiderConnection()
    }

    private func failPairing(_ error: Error) {
        let failure: DevicePairingFailure
        switch error {
        case DeviceProtocolError.expired: failure = .expired
        case DeviceProtocolError.unsupportedVersion: failure = .needsUpdate
        case is DeviceProtocolError: failure = .notACode
        case DeviceCloudError.unknownRecipient: failure = .otherAccount
        case let error as DeviceCloudError: failure = .service(error)
        case is CancellationError: failure = .expired
        default: failure = .storage
        }
        endPairing(.failed(failure))
    }

    private static func failure(_ reason: PairingMessage.Reason) -> DevicePairingFailure {
        switch reason {
        case .declined: return .declined
        case .clocksDiffer: return .clocksDiffer
        case .removed: return .removedBefore
        case .codeSeen: return .codeSeenElsewhere
        }
    }

    /// Pairing messages are their own number: the same bytes are the same message. Each side
    /// keeps the code's time by itself. The service is not told when the message is over: by a
    /// clock that is days behind it would be before it is sent, and nobody would hear that it is
    /// the clock.
    private func deliver(_ message: Data, to device: DeviceID) async throws {
        let cloud = cloud
        // In a task of its own, for the reason `flush` gives.
        try await Task { try await cloud.send(message, id: Data(SHA256.hash(data: message).prefix(16)), to: device, expiresAt: nil) }.value
    }

    /// Asks for what waits while a pairing is open, whether or not the connection works, and
    /// ends it when its time is up.
    private func watchPairing() {
        pairingWatch?.cancel()
        let pause = UInt64(pace * 1_000_000_000)
        pairingWatch = Task { [weak self] in
            var round = 1
            while !Task.isCancelled {
                try? await Task.sleep(nanoseconds: pause)
                guard !Task.isCancelled, await self?.watchPairingOnce(round) == true else { return }
                round += 1
            }
        }
    }

    private func watchPairingOnce(_ round: Int) async -> Bool {
        let isOver = host?.isExpired() == true || guest?.isExpired() == true
        if case .asking = state.pairing, isOver || askedAt.map({ $0.duration(to: .now) >= .seconds(minute * Self.askingMinutes) }) == true {
            // Nobody is there to say yes or no. The phone must not go on waiting for it.
            await refuse(.failed(.expired))
            return false
        }
        if isOver {
            if case .confirming = state.pairing { endPairing(.idle) } else { endPairing(.failed(.expired)) }
            return false
        }
        guard isPairing else { return false }
        if let guest, round.isMultiple(of: 8) { try? await deliver(guest.request, to: guest.code.computer) }
        // Only when none is under way: a slow one would be asked for again and again, and never end.
        if !isFetching { await fetch() }
        return isPairing
    }

    private func receivePairing(_ data: Data) async {
        usedHosts.removeAll { $0.isExpired() }
        usedGuests.removeAll { $0.isExpired() }
        let removed = Set(vault?.removed ?? [])
        for index in usedHosts.indices {
            switch try? usedHosts[index].receive(data, stored: { vault?.record(of: $0) }, removed: removed, now: now()) {
            case .conflict(let allowed, let refusals): return await codeWasSeen(allowed, refusals)
            case .answer(let answer, let device, _): return (try? await deliver(answer, to: device)) ?? ()
            case .ask, .ignored, nil: continue
            }
        }
        if var current = host {
            let event = try? current.receive(data, stored: { vault?.record(of: $0) }, removed: removed, now: now())
            host = current
            switch event {
            case .ask(let name, let platform):
                askedAt = .now
                publish { $0.pairing = .asking(name: name, platform: platform) }
            case .answer(let answer, let device, let refused):
                try? await deliver(answer, to: device)
                if let refused { endPairing(.failed(Self.failure(refused))) }
            case .conflict(let allowed, let refusals):
                await codeWasSeen(allowed, refusals)
            case .ignored, nil:
                break
            }
            return
        }
        if let current = guest {
            switch current.receive(data, stored: { vault?.record(of: $0) }) {
            case .accepted(let computer): return await accept(computer, as: current)
            case .declined(.removed): return await leave()
            case .declined(let reason): return endPairing(.failed(Self.failure(reason)))
            case .ignored: break
            }
        }
        for used in usedGuests {
            // It had said yes, and takes it back.
            guard case .declined(let reason) = used.receive(data, stored: { vault?.record(of: $0) }) else { continue }
            usedGuests.removeAll { $0.code == used.code }
            await takeBack(used.code.computer)
            if !isPairing { publish { $0.pairing = .failed(Self.failure(reason)) } }
            return await syncNow()
        }
    }

    /// Two devices came with one code, so one of them is not the user's. Whatever was allowed is
    /// undone, not removed: the one that was allowed may well be the user's own.
    private func codeWasSeen(_ allowed: DeviceID?, _ refusals: [PairingHost.Answered]) async {
        endPairing(.failed(.codeSeenElsewhere))
        if let allowed { await takeBack(allowed) }
        for refusal in refusals { try? await deliver(refusal.answer, to: refusal.device) }
        if allowed != nil { await syncNow() }
    }

    /// The user has thought better of a phone that has not answered yet.
    private func withdraw(_ device: DeviceID) async {
        await takeBack(device)
        var refusal: Data?
        if host?.allowed == device {
            refusal = try? host?.decline(now: now()).answer
            endPairing(.idle)
        } else if let index = usedHosts.firstIndex(where: { $0.allowed == device && !$0.isExpired() }) {
            refusal = try? usedHosts[index].decline(now: now()).answer
        }
        // It listens for as long as the code is good. Later there is nothing it would believe.
        if let refusal { try? await deliver(refusal, to: device) }
    }

    /// Undoes a pairing as if it had never been. The device may be paired again, no other device
    /// hears of it, and in the account it stays.
    private func takeBack(_ device: DeviceID) async {
        do {
            try await locked { link, stored in
                var next = stored
                next.revoke(device, now: link.now())
                try link.dropMail(for: device)
                try link.keep(next)
            }
            publish()
        } catch {
            note(error)
        }
    }

    private func accept(_ computer: DeviceRecord, as guest: PairingGuest) async {
        do {
            try await locked { link, stored in
                var next = stored
                try next.add(computer, confirmed: true, now: link.now())
                try link.keep(next)
            }
            endPairing(.paired(name: computer.shownName))
            usedGuests.append(guest.accepted())
            dropUsedCodesLater()
            // Says hello, which is what the computer waits for.
            await flush()
        } catch {
            failPairing(error)
        }
    }

    /// The computer says this phone was removed before. Its keys are of no use any more, and the
    /// service ties a sign-in to its keys. So the sign-in goes with them.
    private func leave() async {
        await cloud.signOut()
        entitlements = nil
        do {
            try await forget()
            endPairing(.failed(.removedBefore))
        } catch {
            failPairing(error)
        }
    }

    // MARK: Sending

    /// Seals a text for a paired device and sends it, now or as soon as the service can be
    /// reached. Only call this for something the user chose to send.
    @discardableResult
    public func send(_ text: String, title: String = "", to device: DeviceID) async throws -> DeviceTransfer {
        guard text.contains(where: { !$0.isWhitespace }) else { throw DeviceSendError.empty }
        guard text.count <= Self.maximumCharacters, text.utf8.count <= DeviceMessage.maximumTextBytes else { throw DeviceSendError.tooLong }
        entitlements = await cloud.entitlements()
        guard let entitlements else { throw DeviceSendError.signedOut }
        guard entitlements.contains(DeviceEntitlement.relay) else { throw DeviceSendError.membership }
        let id: Data
        do {
            id = try await locked { link, stored in
                guard let peer = stored.peer(device) else { throw DeviceSendError.notPaired }
                guard peer.confirmed else { throw DeviceSendError.notConfirmed }
                let message = DeviceMessage.text(title: title.prefix(utf8Bytes: DeviceMessage.maximumTitleBytes), text: text)
                guard let id = try link.queue(message, as: .text, to: device, vault: stored) else { throw DeviceSendError.notPaired }
                return id
            }
        } catch let error as DeviceSendError {
            throw error
        } catch DeviceCloudError.notRegistered {
            throw DeviceSendError.notPaired
        } catch {
            throw DeviceSendError.storage
        }
        await flush()
        guard let entry = (try? storage.outbox())?.entries.first(where: { $0.id == id }) else { throw DeviceSendError.storage }
        return transfer(entry, to: shownName(of: device))
    }

    /// Seals a message for a trusted device and puts it into the outbox. Returns its number, or
    /// nil when there is no such device or the same answer waits there already. Call it while locked.
    @discardableResult
    func queue(_ message: DeviceMessage, as kind: DeviceOutbox.Kind, to device: DeviceID, vault: DeviceVault) throws -> Data? {
        guard let recipient = vault.record(of: device) else { return nil }
        var outbox = try storage.outbox()
        outbox.prune(now: now())
        switch kind {
        case .answer: if outbox.contains(kind, for: device) { return nil }
        // Only the latest is of any use.
        case .key: outbox.removeAll(for: device, .key)
        case .text, .removal, .hello, .keyRequest: break
        }
        let sealed = try DeviceEnvelope.seal(message, from: vault.identity(), to: recipient, now: now())
        outbox.add(sealed, as: kind, now: now())
        try storage.save(outbox)
        showTransfers(outbox)
        return sealed.id
    }

    /// The outbox, with everything in it that has to be said until it is answered, and nothing
    /// of that kind that has been answered. What that is stands in the vault: an envelope expires,
    /// and the outbox may be gone. Call it while locked.
    private func stockedOutbox(_ stored: DeviceVault) throws -> DeviceOutbox {
        let before = try storage.outbox(), identity = try stored.identity(), peers = stored.peers.filter(\.confirmed)
        var outbox = before
        outbox.prune(now: now())
        var standing: [(kind: DeviceOutbox.Kind, recipient: DeviceID)] = stored.notices.filter { notice in peers.contains { $0.id == notice.recipient } }
            .map { (.removal($0.removed, rotates: $0.rotates), $0.recipient) }
        standing += peers.filter(\.needsHello).map { (.hello, $0.id) }
        if let key = stored.sync?.wanted { standing += peers.map { (.keyRequest(key), $0.id) } }
        outbox.keep(standing: standing)
        for (kind, recipient) in standing where !outbox.contains(kind, for: recipient) {
            guard let message = kind.message, let record = stored.record(of: recipient) else { continue }
            outbox.add(try DeviceEnvelope.seal(message, from: identity, to: record, now: now()), as: kind, now: now())
        }
        if outbox != before { try storage.save(outbox) }
        showTransfers(outbox)
        return outbox
    }

    /// Sends what is left to send, and tells the service about removed devices.
    ///
    /// Like `fetch` and `syncNow`, it runs in a task of its own, to its end. What asks for it may
    /// be over sooner: a page that closes, or the watch over a pairing, which the very answer it
    /// fetched puts to an end. Requests that are cancelled fail without a word, and the other
    /// device would wait for something that was never sent.
    ///
    /// Whoever asks while it runs waits for it, so that a text just written down has been tried
    /// once this returns.
    func flush() async {
        if let flushing {
            flushAgain = true
            return await flushing.value
        }
        let task = Task { await flushAll() }
        flushing = task
        await task.value
    }

    private func flushAll() async {
        // In one step with the end of the loop: what is asked for after it starts anew.
        defer { flushing = nil }
        repeat {
            flushAgain = false
            let isFresh = isFreshStart
            isFreshStart = false
            do {
                guard vault != nil else { return }
                func due() async throws -> [DeviceOutbox.Entry] {
                    try await locked { link, stored in
                        try link.stockedOutbox(stored).due(at: link.now(), minute: link.minute, isFreshStart: isFresh)
                    }
                }
                var isMember = true
                if try await !due().isEmpty || !(vault?.removalsToReport.isEmpty ?? true) {
                    try await register()
                    try await reportRemovals()
                    isMember = entitlements?.contains(DeviceEntitlement.relay) == true
                    // Without a membership only a text the user has just sent is tried, to say so.
                    // The rest waits. Asked for again, because registering may have made this a new device.
                    for entry in try await due() where isMember || entry.isNewText {
                        do { try await offer(entry) } catch DeviceCloudError.membership { isMember = false }
                    }
                }
                try planNextRound(isMember: isMember)
            } catch {
                if isFresh { isFreshStart = true }
                note(error)
                retryLater(after: error)
                return
            }
        } while flushAgain
    }

    /// Looks again when something has waited long enough for its answer, or for another device to
    /// replace the sync key.
    private func planNextRound(isMember: Bool) throws {
        var times: [Date] = []
        if isMember, let next = try storage.outbox().nextDue(after: now(), minute: minute) { times.append(next) }
        if let sync = vault?.sync, sync.enabled { times += sync.exposed.values.filter { $0 > now() } }
        // No event tells of a clock that was put right.
        if isClockBehind { times.append(now().addingTimeInterval(minute * 10)) }
        if let next = times.min() { wake(in: max(minute, next.timeIntervalSince(now()))) }
    }

    private func reportRemovals() async throws {
        for device in vault?.removalsToReport ?? [] {
            try await cloud.remove(device)
            try await changeVault { $0.removalsToReport.removeAll { $0 == device } }
        }
    }

    /// Offers one envelope to the service. What stands in the way of all of them is thrown; what
    /// is wrong with this one must not hold back those behind it.
    private func offer(_ entry: DeviceOutbox.Entry) async throws {
        guard let bytes = entry.envelope else { return }
        var failure: DeviceTransferFailure?, wasTaken = false
        do {
            try await cloud.send(bytes, id: entry.id, to: entry.recipient, expiresAt: entry.expiresAt)
            wasTaken = true
        } catch DeviceCloudError.unknownRecipient {
            failure = .recipientAway
        } catch DeviceCloudError.recipientFull {
            failure = .recipientFull
        } catch DeviceCloudError.tooLarge {
            failure = .tooLarge
        } catch DeviceCloudError.membership where entry.isNewText {
            failure = .membership
        } catch DeviceCloudError.expired {
            // It will be as late the next time. When it is about to be over by this clock too,
            // nothing is wrong with the clock.
            if entry.expiresAt.timeIntervalSince(now()) > TimeInterval(DeviceEnvelope.clockTolerance) { failure = .clockBehind }
        } catch let error as DeviceCloudError {
            guard case .other = error else { throw error }
            note(error)
        }
        try await locked { [failure, wasTaken] link, _ in
            var outbox = try link.storage.outbox()
            outbox.tried(entry.id, wasTaken: wasTaken, failure, now: link.now())
            try link.storage.save(outbox)
            link.showTransfers(outbox)
        }
    }

    // MARK: Receiving

    /// Takes in what waits at the service.
    func fetch() async {
        guard !isFetching else {
            fetchAgain = true
            return
        }
        isFetching = true
        await Task {
            // Receipts, and answers to other devices.
            if await fetchAll() { await flush() }
        }.value
    }

    /// False when the service could not be asked.
    private func fetchAll() async -> Bool {
        // In one step with the end of the loop, and before anything is sent: an event that comes
        // while a receipt is on its way must not be taken for one that is being looked after.
        defer { isFetching = false }
        repeat {
            fetchAgain = false
            do {
                guard vault != nil else { return false }
                try await register()
                var page = try await cloud.inbox(after: nil), left: Set<String> = [], isTimeWrong = false
                while let last = page.items.last?.receipt {
                    var done: [String] = []
                    for item in page.items {
                        switch try await take(item.bytes) {
                        case .done: done.append(item.receipt)
                        case .later: left.insert(item.receipt)
                        case .wrongTime:
                            left.insert(item.receipt)
                            isTimeWrong = true
                        }
                    }
                    if !done.isEmpty { try await cloud.acknowledge(done) }
                    // What has to stay for now must not hide the pairing or the receipt behind it.
                    // Where it was left is not remembered: the next round meets it again.
                    guard page.more else { break }
                    page = try await cloud.inbox(after: last)
                    if page.items.contains(where: { left.contains($0.receipt) }) { break }
                }
                publish { [isTimeWrong] state in
                    switch state.problem {
                    // The service answers again. A keyboard asks for nothing else that would say so.
                    case nil, .service, .clock, .clockBehind: state.problem = isTimeWrong ? .clock : nil
                    case .storage, .newerData: break
                    }
                }
                // No event tells of a clock that was put right.
                if isTimeWrong { wake(in: minute * 10) }
            } catch {
                note(error)
                retryLater(after: error)
                return false
            }
        } while fetchAgain
        return true
    }

    private enum Taken {
        /// There is nothing more to do with it.
        case done
        /// The app has no room for it.
        case later
        /// By this device's clock it has expired, or is not written yet. The service hands out
        /// nothing that has expired, so it is a clock that is wrong, and the message is good.
        case wrongTime
    }

    private enum Reading: Sendable {
        case wrongTime
        case done(wantsSync: Bool)
        /// A new text. Nothing about it is written down before the app has it.
        case text(ReceivedDeviceText, AuthenticDeviceEnvelope)
        /// A request for this computer's clipboard. It is answered once the lock is given back.
        case clipboard(ClipboardAsk)
        /// The answer to a request another process of this app waits on. It is left for that one.
        case later
    }

    /// Deals with one item. Only what is done with is acknowledged; the service keeps the rest.
    private func take(_ bytes: Data) async throws -> Taken {
        if PairingMessage.matches(bytes) {
            await receivePairing(bytes)
            return .done
        }
        switch try await locked({ link, stored in try link.read(bytes, stored) }) {
        case .wrongTime:
            return .wrongTime
        case .done(let wantsSync):
            if wantsSync { await syncNow() }
        case .later:
            return .later
        case .clipboard(let ask):
            await answerClipboard(ask)
        case .text(let text, let envelope):
            let receipt: DeviceReceipt
            // Not while locked: how long the app takes for this is not known here.
            switch text.text.count > Self.maximumCharacters ? .tooLarge : await inbox?.receive(text) ?? .later {
            case .accepted: receipt = .accepted
            case .tooLarge: receipt = .rejected(.tooLarge)
            case .blocked: receipt = .rejected(.blocked)
            case .later: return .later
            }
            try await locked { link, stored in
                var log = try link.storage.replayLog(now: link.clock)
                // The keyboard may have had it at the same moment. The app sorts out the two by the number.
                guard log.entries[envelope.id] == nil else { return }
                try link.queue(.receipt(message: envelope.id, receipt), as: .answer(envelope.id), to: envelope.sender.id, vault: stored)
                log.record(id: envelope.id, expiry: envelope.expiry, receipt: receipt, answered: true, now: link.clock)
                try link.storage.save(log)
            }
        }
        return .done
    }

    /// Reads one envelope and does what it says, except that a new text goes to the app first.
    /// Everything but a text does the same when it is done twice, so an envelope that comes again
    /// is read again, unless it was answered a short while ago. Call it while locked.
    private func read(_ bytes: Data, _ stored: DeviceVault) throws -> Reading {
        let identity = try stored.identity(), envelope: AuthenticDeviceEnvelope
        do {
            envelope = try DeviceEnvelope.authenticate(bytes, recipient: identity.id, sender: { stored.record(of: $0) }, now: now())
        } catch DeviceProtocolError.expired, DeviceProtocolError.fromFuture {
            return .wrongTime
        } catch is DeviceProtocolError {
            return .done(wantsSync: false)
        }

        // From here on the sender is known.
        let sender = envelope.sender.id, id = envelope.id
        var log = try storage.replayLog(now: clock)
        guard !log.isAnswered(id, now: clock) else { return .done(wantsSync: false) }
        let known = log.entries[id], isNew = known == nil && !log.hasDropped(expiry: envelope.expiry)

        var next = stored, receipt: DeviceReceipt?, isReceipt = false, isAnswered = false, wantsSync = false, ask: ClipboardAsk?
        // What may have been here before says nothing about the other device now.
        if isNew { next.hear(from: sender) }
        do {
            let content = try envelope.decrypted(as: identity)
            isReceipt = DeviceMessage.isReceipt(content)
            switch try DeviceMessage(decoding: content) {
            case .text(let title, let text):
                if let known {
                    receipt = known.receipt
                } else if !isNew || !log.covers(envelope.createdAt) {
                    receipt = .rejected(.uncertain)
                } else {
                    try keep(next)
                    finishPairing(with: sender)
                    return .text(ReceivedDeviceText(id: DeviceBase64.encode(id), text: text, title: title, device: sender, deviceName: envelope.sender.shownName,
                                                    platform: envelope.sender.platform, sentAt: Date(timeIntervalSince1970: TimeInterval(envelope.createdAt))), envelope)
                }
            case .receipt(let message, let about):
                // An older computer says so in a receipt for the request.
                switch try clipboardOwner(of: message, from: sender) {
                case .here: settleClipboard(message, with: about)
                case .elsewhere: return .later
                case .nobody: break
                }
                var outbox = try storage.outbox()
                if case .removal(let device, _)? = outbox.receive(about, for: message, from: sender) { next.settle(noticeOf: device, to: sender) }
                try storage.save(outbox)
                showTransfers(outbox)
            case .hello:
                // The phone says it again and again until it hears something. It does not answer hello itself.
                if platform.isComputer {
                    try queue(.hello, as: .answer(id), to: sender, vault: next)
                    isAnswered = true
                }
            case .deviceRemoved(let device, let rotates):
                // Known already, or pointless, it is answered all the same: the sender goes on until it is.
                receipt = .accepted
                if device != identity.id, device != sender, !next.removed.contains(device) {
                    try learn(device, from: sender, rotates: rotates, replacingKeyFrom: rotates ? now() + Self.replacementTime : now(), in: &next)
                    wantsSync = !rotates
                }
            case .syncKeyRequest(let keyID):
                isAnswered = try answerKeyRequest(keyID, id, from: sender, vault: next)
            case .syncKey(let grant):
                wantsSync = try take(grant, from: sender, me: identity.id, vault: &next)
            case .clipboardRequest(let limit):
                // Always answered, and only what is new beyond doubt and was made just now with texts:
                // nobody is waiting for the answer to an old one.
                var refusal: DeviceClipboardRefusal?
                if !platform.isComputer || clipboard == nil || envelope.sender.platform.isComputer {
                    refusal = .notPaired
                } else if !isNew || !log.covers(envelope.createdAt) || clock > envelope.createdAt + DeviceClipboard.freshSeconds {
                    refusal = .stale
                }
                ask = ClipboardAsk(id: id, sender: envelope.sender, limit: limit, refusal: refusal)
                isAnswered = true
            case .clipboardResponse(let request, let answer):
                // Only the computer that was asked can answer, and only while somebody waits. Whatever
                // else comes is dropped: nothing of it is shown or kept.
                switch try clipboardOwner(of: request, from: sender) {
                case .here: settleClipboard(request, with: answer)
                case .elsewhere: return .later
                case .nobody: break
                }
            }
        } catch DeviceProtocolError.unsupportedVersion {
            if log.refuses(sender, now: clock) { receipt = .rejected(.unsupported) }
        } catch DeviceProtocolError.unsupportedContent {
            receipt = .rejected(.unsupported)
        } catch DeviceProtocolError.badContent {
            // A receipt is never answered, whether it can be read or not.
            if !isReceipt { receipt = .rejected(.invalid) }
        } catch is DeviceProtocolError {
            // Signed by a trusted device, and still not readable. There is nothing to say to that.
        }
        try keep(next)
        if let receipt { try queue(.receipt(message: id, receipt), as: .answer(id), to: sender, vault: next) }
        log.record(id: id, expiry: envelope.expiry, receipt: receipt ?? known?.receipt, answered: receipt != nil || isAnswered, now: clock)
        try storage.save(log)
        finishPairing(with: sender)
        publish()
        if let ask { return .clipboard(ask) }
        return .done(wantsSync: wantsSync)
    }

    /// The phone has answered: the pairing on the screen is done.
    private func finishPairing(with device: DeviceID) {
        if device == pairingDevice, vault?.peer(device)?.confirmed == true, case .confirming(let name) = state.pairing { endPairing(.paired(name: name)) }
    }

    /// There is room for received texts again.
    public func inboxHasRoom() async { await fetch() }
}
