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
    /// This phone had been removed. It has new keys now: scan once more.
    case removedBefore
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
    /// A message was dropped because the clocks of the two devices are too far apart.
    case clock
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

    /// The devices a text can be sent to now.
    public var recipients: [LinkedDevice] { devices.filter { $0.status == .paired || $0.status == .away } }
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
    let now: @Sendable () -> Date
    private let platform: DevicePlatform
    private let systemName: String
    /// Seconds between two looks at the inbox while a pairing is open, and before the first
    /// new attempt after a connection broke.
    private let pace: TimeInterval

    private(set) var state = DeviceLinkState()
    private var observers: [@Sendable (DeviceLinkState) -> Void] = []

    /// What was last read or written. Another process may have changed the stored one since.
    var vault: DeviceVault?
    private var entitlements: Set<String>?
    /// Whether the service knows which device this sign-in runs on, as far as this process has seen.
    private var isRegistered = false
    private var listed: [DeviceID: LinkedDevice]?

    private var isRunning = false
    private var connection: Task<Void, Never>?
    private var isFetching = false, fetchAgain = false
    private var flushing: Task<Void, Never>?, flushAgain = false
    var isSyncing = false, syncAgain = false, wantsReset = false
    var syncDelay: Task<Void, Never>?
    private var retry: Task<Void, Never>?
    /// When each device was last asked for a key, by the key's name.
    var askedForKey: [DeviceID: (key: Data, at: Date)] = [:]

    private var host: PairingHost?
    /// Codes that have done their work. They are watched until their time is up, in case a
    /// second device turns up with one.
    private var usedHosts: [PairingHost] = []
    private var guest: PairingGuest?
    private var pairingDevice: DeviceID?
    private var pairingWatch: Task<Void, Never>?

    init(cloud: DeviceCloud, storage: DeviceLinkStorage, platform: DevicePlatform, name: String, inbox: DeviceTextInbox?,
         settings: SyncedSettingsSource?, pace: TimeInterval = 2, now: @escaping @Sendable () -> Date = { Date() }) {
        self.cloud = cloud
        self.storage = storage
        self.platform = platform
        systemName = DeviceRecord.displayName(name, fallback: platform.rawValue)
        self.inbox = inbox
        self.settings = settings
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
        if next != state {
            next.revision += 1
            state = next
            observers.forEach { $0(next) }
        }
        reconsiderConnection()
    }

    private func showTransfers(_ outbox: DeviceOutbox) {
        let transfers = outbox.entries.filter(\.isText).reversed().map { transfer($0) }
        publish { $0.transfers = transfers }
    }

    private func transfer(_ entry: DeviceOutbox.Entry) -> DeviceTransfer {
        let state: DeviceTransfer.State
        switch entry.state {
        case .waiting, .sent:
            state = now() > entry.expiresAt ? .expired : entry.state == .waiting ? .waiting : .sent
        case .accepted: state = .delivered
        case .rejected(.tooLarge): state = .tooLong
        case .rejected(.blocked): state = .blocked
        case .rejected(.unsupported): state = .unsupported
        case .rejected: state = .refused
        case .failed(let failure): state = .failed(failure)
        }
        return DeviceTransfer(id: DeviceBase64.encode(entry.id), device: entry.recipient, deviceName: vault?.record(of: entry.recipient)?.shownName ?? "",
                              createdAt: entry.createdAt, state: state)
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

    /// Runs one change to what is stored, alone among all processes that share it. The vault
    /// given is as it is now; the change keeps its own with `keep`. Never waits for the network.
    func locked<T: Sendable>(_ change: (DeviceVault) async throws -> T) async throws -> T {
        let lock = try await storage.lock()
        defer { lock.release() }
        guard let stored = try storage.vault() else {
            vault = nil
            throw DeviceCloudError.notRegistered
        }
        vault = stored
        return try await change(stored)
    }

    func keep(_ next: DeviceVault) throws {
        guard next != vault else { return }
        try storage.save(next)
        vault = next
    }

    /// The stored keys, made now if this is not a device yet.
    func ownVault() async throws -> DeviceVault {
        let lock = try await storage.lock()
        defer { lock.release() }
        if let stored = try storage.vault() {
            vault = stored
        } else {
            isRegistered = false
            let made = DeviceVault(identity: DeviceIdentity(), host: storage.host, name: systemName)
            try storage.begin(made)
            vault = made
        }
        guard let vault else { throw DeviceStorageError.unavailable }
        return vault
    }

    func ownRecord(_ vault: DeviceVault) throws -> DeviceRecord {
        try DeviceRecord(identity: vault.identity(), platform: platform, name: vault.name, sequence: vault.sequence)
    }

    /// Forgets keys, trusted devices, sync key and what is under way. The next use makes a new device.
    private func forget() async throws {
        let lock = try await storage.lock()
        defer { lock.release() }
        try storage.erase()
        vault = nil
        isRegistered = false
        listed = nil
        askedForKey = [:]
        usedHosts = []
        endPairing(.idle)
        publish { $0.transfers = []; $0.problem = nil }
    }

    // MARK: Life

    /// Reads what is stored and, while there is something to wait for (a paired device, an open
    /// pairing, settings sync), keeps a connection to the service. For an app that keeps running.
    public func start() async {
        isRunning = true
        await look()
    }

    /// Closes the connection, for an app that goes to the background.
    public func stop() {
        isRunning = false
        retry?.cancel()
        retry = nil
        reconsiderConnection()
    }

    /// Reads what is stored, without asking the service anything.
    public func look() async {
        entitlements = await cloud.entitlements()
        do {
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
        let isWanted = isRunning && entitlements != nil && (isPairing || !usedHosts.isEmpty || !(vault?.peers.isEmpty ?? true) || vault?.sync?.enabled == true)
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
                    switch event {
                    case .ready:
                        await loadDevices()
                        await fetch()
                        await flush()
                        await syncNow()
                    case .relay: await fetch()
                    case .storage: await syncNow()
                    case .devices:
                        await loadDevices()
                        if state.sync == .waitingForKey { await syncNow() }
                    }
                }
            } catch {
                if !Task.isCancelled { note(error) }
                // The keys, or the sign-in, are gone: whatever brings them back starts this again.
                if entitlements == nil { break }
            }
            // One that held for a while starts over. One that is cut at once, as when two
            // processes take it from each other, slows down.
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

    /// Tries once more in about a minute what failed while the connection stands: no event of the
    /// service would prompt it.
    func retryLater(after error: Error) {
        switch error {
        case DeviceCloudError.offline, DeviceCloudError.busy, DeviceCloudError.notRegistered, DeviceStorageError.unavailable: break
        default: return
        }
        guard isRunning, retry == nil else { return }
        let wait = UInt64(pace * 30 * .random(in: 0.75...1.25) * 1_000_000_000)
        retry = Task { [weak self] in
            try? await Task.sleep(nanoseconds: wait)
            guard !Task.isCancelled else { return }
            await self?.retryNow()
        }
    }

    private func retryNow() async {
        retry = nil
        await refresh()
    }

    // MARK: This device at the service

    /// Makes sure the service knows which device this sign-in runs on.
    @discardableResult
    func register() async throws -> DeviceVault {
        guard let granted = await cloud.entitlements() else { throw DeviceCloudError.signedOut }
        entitlements = granted
        var own = try await ownVault()
        if isRegistered { return own }
        let list = try await cloud.devices()
        if let account = list.account, account != own.account {
            // Keys and trust belong to one account.
            if own.account != nil {
                try await forget()
                own = try await ownVault()
            }
            own.account = account
            try await locked { stored in
                var next = stored
                next.account = account
                try keep(next)
            }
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
            let record = try await locked { stored in
                var next = stored
                next.sequence += 1
                next.name = name
                try keep(next)
                return try ownRecord(next).signed
            }
            do {
                return try await cloud.register(record: record)
            } catch DeviceCloudError.staleRecord(let sequence) where sequence < UInt64(Int64.max) {
                try await locked { stored in
                    var next = stored
                    next.sequence = max(stored.sequence, sequence)
                    try keep(next)
                }
            } catch DeviceCloudError.deviceRemoved {
                // Another device of the account removed this one, which is for good. It starts
                // anew, with nobody it trusts and nobody who trusts it.
                let account = vault?.account
                try await forget()
                _ = try await ownVault()
                try await locked { stored in
                    var next = stored
                    next.account = account
                    try keep(next)
                }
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
            try await locked { stored in
                var next = stored
                renewed.forEach { next.renew($0) }
                try keep(next)
            }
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
            try await locked { stored in
                var next = stored
                next.chosenName = chosen.isEmpty ? nil : chosen
                try keep(next)
            }
            try await announce(chosen.isEmpty ? systemName : chosen)
            publish { $0.problem = nil }
        } catch {
            note(error)
        }
    }

    // MARK: Removing

    /// Stops trusting a device, for good. That holds here at once; telling the service and the
    /// other devices, and replacing the sync key, is made up for later when it fails now.
    public func remove(_ device: DeviceID) async {
        do {
            try await locked { stored in
                guard device != (try stored.identity().id) else { return }
                var next = stored
                try drop(device, from: &next)
                next.removalsToReport.append(device)
                try keep(next)
                // Whoever has the key and may use it replaces it. If that is not this device, the others do.
                let rotates = next.sync.map { $0.enabled && $0.needsNewKey } ?? false
                try queue(.deviceRemoved(device, rotates: rotates), to: next.peers.map(\.id), vault: next)
            }
            listed?[device] = nil
            publish()
        } catch {
            note(error)
        }
        await flush()
        await syncNow()
    }

    /// What removing means on this device, whoever asked for it.
    func drop(_ device: DeviceID, from vault: inout DeviceVault) throws {
        vault.remove(device)
        if vault.sync?.key != nil || vault.sync?.pending != nil { vault.sync?.needsNewKey = true }
        var outbox = try storage.outbox()
        outbox.removeAll(for: device)
        try storage.save(outbox)
    }

    // MARK: Pairing

    /// On the computer: makes a code and shows it for five minutes.
    public func showCode() async {
        endPairing(.idle)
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
            try await locked { stored in
                var next = stored
                try next.add(device, confirmed: false, now: now())
                try keep(next)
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

    public func declinePairing() async {
        guard var asked = host, case .asking = state.pairing else { return }
        let refusal = try? asked.decline(now: now())
        host = asked
        endPairing(.idle)
        if let refusal { try? await deliver(refusal.answer, to: refusal.device) }
    }

    /// On the phone: takes what the camera read, asks the computer, and waits for the answer.
    public func scan(_ text: String) async {
        endPairing(.idle)
        do {
            // Read first: a picture of something else must not make this a device.
            _ = try PairingCode(scanned: text)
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

    /// Closes the pairing screen. One that is under way is given up; a finished one stands.
    public func closePairing() { endPairing(.idle) }

    private func endPairing(_ result: DevicePairingState) {
        if let host, !host.isOpen { watchUsed(host) }
        host = nil
        guest = nil
        pairingDevice = nil
        pairingWatch?.cancel()
        pairingWatch = nil
        publish { $0.pairing = result }
    }

    /// A code that has done its work is watched until its time is up.
    private func watchUsed(_ host: PairingHost) {
        usedHosts.append(host)
        Task { [weak self] in
            try? await Task.sleep(nanoseconds: UInt64(PairingCode.lifetime * 1_000_000_000))
            await self?.dropExpiredHosts()
        }
    }

    private func dropExpiredHosts() {
        usedHosts.removeAll { $0.isExpired() }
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

    /// Pairing messages are their own number: the same bytes are the same message. Each side
    /// keeps the code's time by itself. The service keeps the message for a day, so that a clock
    /// that is hours behind still gets it there, and the user hears that it is the clock.
    private func deliver(_ message: Data, to device: DeviceID) async throws {
        let expiresAt = now().addingTimeInterval(86_400), cloud = cloud
        // In a task of its own, for the reason `flush` gives.
        try await Task { try await cloud.send(message, id: Data(SHA256.hash(data: message).prefix(16)), to: device, expiresAt: expiresAt) }.value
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
        if host?.isExpired() == true || guest?.isExpired() == true {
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
        let removed = Set(vault?.removed ?? [])
        for index in usedHosts.indices {
            switch try? usedHosts[index].receive(data, stored: { vault?.record(of: $0) }, removed: removed, now: now()) {
            case .conflict(let allowed): return await codeWasSeen(allowed: allowed)
            case .answer(let answer, let device, _): return (try? await deliver(answer, to: device)) ?? ()
            case .ask, .ignored, nil: continue
            }
        }
        if var current = host {
            let event = try? current.receive(data, stored: { vault?.record(of: $0) }, removed: removed, now: now())
            host = current
            switch event {
            case .ask(let name, let platform):
                publish { $0.pairing = .asking(name: name, platform: platform) }
            case .answer(let answer, let device, let refused):
                try? await deliver(answer, to: device)
                if let refused { endPairing(.failed(refused == .clocksDiffer ? .clocksDiffer : .removedBefore)) }
            case .conflict(let allowed):
                await codeWasSeen(allowed: allowed)
            case .ignored, nil:
                break
            }
        } else if let current = guest {
            switch current.receive(data, stored: { vault?.record(of: $0) }) {
            case .accepted(let computer): await accept(computer)
            case .declined(.declined): endPairing(.failed(.declined))
            case .declined(.clocksDiffer): endPairing(.failed(.clocksDiffer))
            case .declined(.removed): await startAnew()
            case .ignored: break
            }
        }
    }

    /// Two devices came with one code, so one of them is not the user's. Whatever was allowed is undone.
    private func codeWasSeen(allowed: DeviceID?) async {
        endPairing(.failed(.codeSeenElsewhere))
        if let allowed { await remove(allowed) }
    }

    private func accept(_ computer: DeviceRecord) async {
        do {
            try await locked { stored in
                var next = stored
                try next.add(computer, confirmed: true, now: now())
                try keep(next)
                // This is what the computer waits for.
                try queue(.hello, to: [computer.id], vault: next)
            }
            endPairing(.paired(name: computer.shownName))
            await flush()
        } catch {
            failPairing(error)
        }
    }

    /// The computer says this phone was removed before. Its keys are of no use any more.
    private func startAnew() async {
        do {
            try await forget()
            try await register()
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
            id = try await locked { stored in
                guard let peer = stored.peer(device) else { throw DeviceSendError.notPaired }
                guard peer.confirmed else { throw DeviceSendError.notConfirmed }
                return try queue(.text(title: title.prefix(utf8Bytes: DeviceMessage.maximumTitleBytes), text: text), to: [device], vault: stored)[0]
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
        return transfer(entry)
    }

    /// Seals a message once for each recipient and puts it into the outbox. Call it while locked.
    @discardableResult
    func queue(_ message: DeviceMessage, to devices: [DeviceID], vault: DeviceVault) throws -> [Data] {
        guard !devices.isEmpty else { return [] }
        let identity = try vault.identity()
        var outbox = try storage.outbox(), ids: [Data] = []
        outbox.prune(now: now())
        for device in devices {
            guard let recipient = vault.record(of: device) else { continue }
            let sealed = try DeviceEnvelope.seal(message, from: identity, to: recipient, now: now())
            var isText = false
            if case .text = message { isText = true }
            outbox.add(sealed, isText: isText, now: now())
            ids.append(sealed.id)
        }
        try storage.save(outbox)
        showTransfers(outbox)
        return ids
    }

    private func changeOutbox(_ change: (inout DeviceOutbox) -> Void) async throws {
        try await locked { _ in
            var outbox = try storage.outbox()
            change(&outbox)
            try storage.save(outbox)
            showTransfers(outbox)
        }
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
            do {
                guard vault != nil else { return }
                let waiting = try storage.outbox().waiting.filter { $0.expiresAt > now() }
                guard !waiting.isEmpty || !(vault?.removalsToReport.isEmpty ?? true) else { return }
                try await register()
                try await reportRemovals()
                let mayNotSend = entitlements?.contains(DeviceEntitlement.relay) != true
                // Without a membership only a text is tried, to tell the user. The rest waits.
                for entry in waiting where entry.isText || !mayNotSend { try await flush(entry) }
            } catch {
                note(error)
                retryLater(after: error)
                return
            }
        } while flushAgain
    }

    private func reportRemovals() async throws {
        for device in vault?.removalsToReport ?? [] {
            try await cloud.remove(device)
            try await locked { stored in
                var next = stored
                next.removalsToReport.removeAll { $0 == device }
                try keep(next)
            }
        }
    }

    private func flush(_ entry: DeviceOutbox.Entry) async throws {
        guard let bytes = entry.envelope else { return }
        do {
            try await cloud.send(bytes, id: entry.id, to: entry.recipient, expiresAt: entry.expiresAt)
            try await changeOutbox { $0.markSent(entry.id) }
        } catch let error as DeviceCloudError {
            let failure: DeviceTransferFailure
            switch error {
            case .unknownRecipient: failure = .recipientAway
            case .recipientFull: failure = .recipientFull
            case .tooLarge: failure = .tooLarge
            case .membership: failure = .membership
            default: throw error
            }
            // The user is told how a text went. The rest is kept: a device can come back, and a membership too.
            if entry.isText { try await changeOutbox { $0.fail(entry.id, failure) } } else if error == .membership { throw error }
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
                var page = try await cloud.inbox(after: nil), left: Set<String> = []
                while let last = page.items.last?.receipt {
                    var done: [String] = []
                    for item in page.items {
                        if try await take(item.bytes) { done.append(item.receipt) } else { left.insert(item.receipt) }
                    }
                    if !done.isEmpty { try await cloud.acknowledge(done) }
                    // Texts that have to stay for now must not hide the pairing or the receipt behind them.
                    guard page.more else { break }
                    page = try await cloud.inbox(after: last)
                    if page.items.contains(where: { left.contains($0.receipt) }) { break }
                }
                // The service answers again. A keyboard asks for nothing else that would say so.
                publish { if case .service = $0.problem { $0.problem = nil } }
            } catch {
                note(error)
                retryLater(after: error)
                return false
            }
        } while fetchAgain
        return true
    }

    /// Deals with one item. False when it has to stay at the service for now.
    private func take(_ bytes: Data) async throws -> Bool {
        if PairingMessage.matches(bytes) {
            await receivePairing(bytes)
            return true
        }
        var wantsSync = false, confirmed: DeviceID?
        let isDone = try await locked { stored -> Bool in
            let identity = try stored.identity()
            var log = try storage.replayLog(now: clock)
            let envelope: AuthenticDeviceEnvelope
            do {
                envelope = try DeviceEnvelope.authenticate(bytes, recipient: identity.id, sender: { stored.record(of: $0) }, now: now())
                try log.check(envelope)
            } catch let error as DeviceProtocolError {
                if error == .expired || error == .fromFuture { publish { $0.problem = .clock } }
                return true
            }

            // From here on the sender is known, and whatever happens the number is written down.
            if state.problem == .clock { publish { $0.problem = nil } }
            var next = stored, answer: DeviceReceipt?
            let sender = envelope.sender.id
            if stored.peer(sender)?.confirmed == false {
                next.confirm(sender)
                confirmed = sender
            }
            do {
                switch try envelope.open(as: identity) {
                case .text(let title, let text):
                    switch await handOver(text, title: title, envelope) {
                    case .accepted: answer = .accepted
                    case .tooLarge: answer = .rejected(.tooLarge)
                    case .blocked: answer = .rejected(.blocked)
                    case .later: return false
                    }
                case .receipt(let message, let receipt):
                    var outbox = try storage.outbox()
                    outbox.receive(receipt, for: message, from: sender)
                    try storage.save(outbox)
                    showTransfers(outbox)
                case .hello:
                    break
                case .deviceRemoved(let device, let rotates):
                    guard device != identity.id, device != sender, !next.removed.contains(device) else { break }
                    let neededNewKey = next.sync?.needsNewKey ?? false
                    try drop(device, from: &next)
                    // The one who removed it replaces the key, if that one has sync on.
                    if rotates { next.sync?.needsNewKey = neededNewKey }
                    wantsSync = !rotates
                case .syncKeyRequest(let keyID):
                    try answerKeyRequest(keyID, from: sender, vault: next)
                case .syncKey(let grant):
                    wantsSync = try take(grant, from: sender, me: identity.id, vault: &next)
                }
            } catch DeviceProtocolError.unsupportedVersion, DeviceProtocolError.unsupportedContent {
                answer = .rejected(.unsupported)
            } catch DeviceProtocolError.badContent {
                answer = .rejected(.invalid)
            } catch is DeviceProtocolError {
                // Signed by a trusted device, and still not readable. There is nothing to say to that.
            }
            try keep(next)
            log.record(id: envelope.id, expiry: envelope.expiry, now: clock)
            try storage.save(log)
            if let answer { try queue(.receipt(message: envelope.id, answer), to: [sender], vault: next) }
            return true
        }
        if let confirmed, confirmed == pairingDevice, case .confirming(let name) = state.pairing { endPairing(.paired(name: name)) }
        publish()
        if wantsSync { await syncNow() }
        return isDone
    }

    private func handOver(_ text: String, title: String, _ envelope: AuthenticDeviceEnvelope) async -> DeviceInboxAnswer {
        guard text.count <= Self.maximumCharacters else { return .tooLarge }
        guard let inbox else { return .later }
        return await inbox.receive(ReceivedDeviceText(id: DeviceBase64.encode(envelope.id), text: text, title: title, device: envelope.sender.id,
                                                      deviceName: envelope.sender.shownName, platform: envelope.sender.platform,
                                                      sentAt: Date(timeIntervalSince1970: TimeInterval(envelope.createdAt))))
    }

    /// There is room for received texts again.
    public func inboxHasRoom() async { await fetch() }
}
