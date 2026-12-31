import Foundation

// What the devices of an account need from its service, kept apart from how it is reached.
// Nothing the service says decides whom a device trusts.

/// What went wrong at the account's service, in the terms the devices act on.
public enum DeviceCloudError: Error, Equatable, Sendable {
    /// Nobody is signed in, or the service has ended the sign-in.
    case signedOut
    /// The service cannot be reached right now.
    case offline
    /// Too many requests, or the service is full: try again in a while.
    case busy
    /// This site does not offer the service.
    case unavailable
    /// For members only.
    case membership
    /// The service does not know which device this sign-in runs on.
    case notRegistered
    /// The account removed this device. It can only come back as a new one.
    case deviceRemoved
    /// This sign-in belongs to another device: the user has to sign in again.
    case deviceBound
    /// The service holds a record of this device with this number, and wants a higher one.
    case staleRecord(UInt64)
    case unknownRecipient
    case recipientFull
    case tooLarge
    /// By the service's clock, what was to be sent had expired already.
    case expired
    /// The account's storage was emptied since it was read.
    case epochChanged
    /// Something this version does not know, by the service's own code.
    case other(String)
}

/// The names of the memberships' entitlements that matter here.
enum DeviceEntitlement {
    static let relay = "relay"
    static let sync = "sync"
}

struct CloudDeviceList: Equatable, Sendable {
    struct Device: Equatable, Sendable {
        /// The signed record as the device registered it. To be checked like any other.
        var record: Data
        var lastSeen: Date?
        var isCurrent: Bool
    }

    /// The service's own name for the account, the same on all its devices.
    var account: String
    var devices: [Device]
}

struct CloudInbox: Equatable, Sendable {
    struct Item: Equatable, Sendable {
        /// What acknowledges the item. Means nothing else.
        var receipt: String
        var bytes: Data
    }

    var items: [Item]
    var more: Bool
}

/// The current state of one object in storage. `bytes` is nil when there is none.
struct CloudObject: Equatable, Sendable {
    var epoch: Int
    var version: UInt64
    var bytes: Data?
}

enum CloudWrite: Equatable, Sendable {
    case written(version: UInt64)
    /// Somebody else wrote first: this is what is there now.
    case conflict(CloudObject)
}

enum DeviceCloudEvent: Equatable, Sendable {
    /// The connection stands: from here on nothing is missed.
    case ready
    case relay
    case storage
    case devices
    /// The last one: the same sign-in has another connection now.
    case replaced
}

protocol DeviceCloud: Sendable {
    /// The entitlements of the signed-in account, or nil while nobody is signed in. Sends nothing.
    func entitlements() async -> Set<String>?
    /// Gives up this device's sign-in, here and at the service.
    func signOut() async
    func register(record: Data) async throws
    func devices() async throws -> CloudDeviceList
    func remove(_ device: DeviceID) async throws
    /// The same id for the same recipient stores nothing twice. Without a time the service keeps
    /// it for as long as it keeps anything, by its own clock.
    func send(_ bytes: Data, id: Data, to device: DeviceID, expiresAt: Date?) async throws
    /// Oldest first, at most a page of them. Items stay until they are acknowledged. `receipt`,
    /// that of an item seen before, asks for what lies behind it.
    func inbox(after receipt: String?) async throws -> CloudInbox
    func acknowledge(_ receipts: [String]) async throws
    func object(className: String, object: String) async throws -> CloudObject
    /// Writes over `current`, if that is still what is there. The new version is one higher.
    func write(_ bytes: Data, className: String, object: String, over current: CloudObject) async throws -> CloudWrite
    /// Deletes every object the account has stored, if nobody did since `epoch`.
    func clear(epoch: Int) async throws
    /// Says that something waits, never what. Ends when the connection does. There is one per
    /// sign-in: a second one ends the first.
    func events() async throws -> AsyncThrowingStream<DeviceCloudEvent, Error>
}

/// An account's service in memory: for tests, previews and working on the screens without a
/// server. It keeps the rules of the real one that the devices rely on.
public actor MemoryDeviceCloud {
    struct Session {
        var device: DeviceID?
        var ended = false
        var listeners: [UUID: AsyncThrowingStream<DeviceCloudEvent, Error>.Continuation] = [:]
    }

    struct Stored {
        var record: DeviceRecord
        var session: UUID
        var lastSeen: Date
    }

    struct Waiting {
        var receipt: Int
        var id: Data
        var from: DeviceID
        var bytes: Data
        var expiresAt: Date
    }

    var account = "memory-account"
    var isMember: Bool
    var isOffline = false
    var isUnavailable = false
    var inboxLimit = 200
    var inboxPage = 50
    /// Loses the answer of the next write after storing it.
    var losesNextWriteAnswer = false
    private(set) var devices: [DeviceID: Stored] = [:]
    private(set) var removed: Set<DeviceID> = []
    private(set) var waiting: [DeviceID: [Waiting]] = [:]
    private(set) var objects: [String: (version: UInt64, bytes: Data)] = [:]
    private(set) var epoch = 1
    /// Everything that was ever sent, for tests that look at what the service sees or play it back.
    private(set) var sent: [Data] = []
    private(set) var written: [Data] = []
    private var sessions: [UUID: Session] = [:]
    private var receipts = 0
    private var ahead: TimeInterval = 0
    private func now() -> Date { Date().addingTimeInterval(ahead) }

    public init(isMember: Bool = true) { self.isMember = isMember }

    /// How far the service's clock is ahead of the real time. For a device it is as if its own
    /// were that far behind.
    public func setClock(ahead seconds: TimeInterval) { ahead = seconds }
    public func setMember(_ member: Bool) { isMember = member }
    public func setOffline(_ offline: Bool) {
        isOffline = offline
        if offline { sessions.keys.forEach { close($0, error: .offline) } }
    }
    /// A service that does not have these routes yet.
    public func setUnavailable(_ unavailable: Bool) { isUnavailable = unavailable }
    /// Ends every sign-in, as when the user signs out everywhere.
    public func endSignIns() { for id in Array(sessions.keys) { endSession(id) } }
    func set(account: String) { self.account = account }
    func set(inboxLimit: Int) { self.inboxLimit = inboxLimit }
    func set(inboxPage: Int) { self.inboxPage = inboxPage }
    func loseNextWriteAnswer() { losesNextWriteAnswer = true }
    /// What a service that turns against its users could do.
    func replaceObject(_ name: String, version: UInt64, bytes: Data) { objects[name] = (version, bytes); notify(.storage) }
    func emptyStorage() { objects = [:]; epoch += 1; notify(.storage) }
    /// What the Center does when its database comes back from a crash: nothing that waited is there any more.
    func loseWaiting() { waiting = [:] }
    func inject(_ bytes: Data, to device: DeviceID, from: DeviceID) {
        receipts += 1
        waiting[device, default: []].append(.init(receipt: receipts, id: DeviceRandom.bytes(16), from: from, bytes: bytes, expiresAt: now() + 86_400))
        notify(.relay, device: device)
    }

    /// Starts a sign-in, as one device's connection.
    nonisolated func signIn() -> MemoryDeviceConnection { MemoryDeviceConnection(cloud: self, session: UUID()) }

    func endSession(_ id: UUID) {
        guard var session = sessions[id] else { return }
        if let device = session.device, devices[device]?.session == id {
            devices[device] = nil
            waiting[device] = nil
        }
        session.ended = true
        session.device = nil
        sessions[id] = session
        close(id, error: .signedOut)
        notify(.devices)
    }

    private func close(_ id: UUID, error: DeviceCloudError?) {
        sessions[id]?.listeners.values.forEach { $0.finish(throwing: error) }
        sessions[id]?.listeners = [:]
    }

    private func notify(_ event: DeviceCloudEvent, device: DeviceID? = nil) {
        for session in sessions.values where device == nil || session.device == device {
            session.listeners.values.forEach { $0.yield(event) }
        }
    }

    fileprivate func isEnded(_ id: UUID) -> Bool { sessions[id]?.ended ?? false }

    private func enter(_ id: UUID) throws {
        // As a request over the network does.
        try Task.checkCancellation()
        guard !isOffline else { throw DeviceCloudError.offline }
        guard !isEnded(id) else { throw DeviceCloudError.signedOut }
        guard !isUnavailable else { throw DeviceCloudError.unavailable }
        if sessions[id] == nil { sessions[id] = Session() }
        if let device = sessions[id]?.device { devices[device]?.lastSeen = now() }
    }

    private func device(of id: UUID) throws -> DeviceID {
        guard let device = sessions[id]?.device else { throw DeviceCloudError.notRegistered }
        return device
    }

    fileprivate func register(_ id: UUID, record data: Data) throws {
        try enter(id)
        guard let record = try? DeviceRecord(signed: data) else { throw DeviceCloudError.other("account_device_invalid") }
        guard !removed.contains(record.id) else { throw DeviceCloudError.deviceRemoved }
        if let bound = sessions[id]?.device, bound != record.id { throw DeviceCloudError.deviceBound }
        if let stored = devices[record.id] {
            let same = stored.session == id && stored.record.signed.dropLast(64) == record.signed.dropLast(64)
            if same { return }
            guard record.sequence > stored.record.sequence else { throw DeviceCloudError.staleRecord(stored.record.sequence) }
            if stored.session != id {
                sessions[stored.session]?.ended = true
                sessions[stored.session]?.device = nil
                close(stored.session, error: .signedOut)
            }
        }
        devices[record.id] = Stored(record: record, session: id, lastSeen: now())
        sessions[id]?.device = record.id
        notify(.devices)
    }

    fileprivate func list(_ id: UUID) throws -> CloudDeviceList {
        try enter(id)
        let sorted = devices.values.sorted { ($0.session == id ? 0 : 1, $1.lastSeen) < ($1.session == id ? 0 : 1, $0.lastSeen) }
        return CloudDeviceList(account: account, devices: sorted.map { .init(record: $0.record.signed, lastSeen: $0.lastSeen, isCurrent: $0.session == id) })
    }

    fileprivate func remove(_ id: UUID, device: DeviceID) throws {
        try enter(id)
        guard let stored = devices[device] else { return }
        removed.insert(device)
        endSession(stored.session)
    }

    fileprivate func send(_ session: UUID, bytes: Data, id: Data, to: DeviceID, expiresAt: Date?) throws {
        try enter(session)
        let from = try device(of: session)
        guard isMember else { throw DeviceCloudError.membership }
        let longest = now() + 7 * 86_400, expiresAt = min(expiresAt ?? longest, longest)
        guard expiresAt > now() else { throw DeviceCloudError.expired }
        guard bytes.count <= 98_304 else { throw DeviceCloudError.tooLarge }
        guard devices[to] != nil else { throw DeviceCloudError.unknownRecipient }
        if waiting[to]?.contains(where: { $0.id == id && $0.from == from }) == true { return }
        guard waiting[to, default: []].count < inboxLimit else { throw DeviceCloudError.recipientFull }
        receipts += 1
        waiting[to, default: []].append(Waiting(receipt: receipts, id: id, from: from, bytes: bytes, expiresAt: expiresAt))
        sent.append(bytes)
        notify(.relay, device: to)
    }

    fileprivate func inbox(_ id: UUID, after receipt: String?) throws -> CloudInbox {
        try enter(id)
        let last = receipt.flatMap(Int.init) ?? 0
        let all = waiting[try device(of: id), default: []].filter { $0.expiresAt > now() && $0.receipt > last }
        return CloudInbox(items: all.prefix(inboxPage).map { .init(receipt: String($0.receipt), bytes: $0.bytes) }, more: all.count > inboxPage)
    }

    fileprivate func acknowledge(_ id: UUID, receipts: [String]) throws {
        try enter(id)
        let device = try device(of: id), gone = Set(receipts.compactMap(Int.init))
        waiting[device]?.removeAll { gone.contains($0.receipt) }
    }

    fileprivate func object(_ id: UUID, name: String) throws -> CloudObject {
        try enter(id)
        return CloudObject(epoch: epoch, version: objects[name]?.version ?? 0, bytes: objects[name]?.bytes)
    }

    fileprivate func write(_ id: UUID, bytes: Data, name: String, over current: CloudObject) throws -> CloudWrite {
        try enter(id)
        guard isMember else { throw DeviceCloudError.membership }
        guard current.epoch == epoch else { throw DeviceCloudError.epochChanged }
        let version = objects[name]?.version ?? 0
        guard version == current.version else { return .conflict(CloudObject(epoch: epoch, version: version, bytes: objects[name]?.bytes)) }
        objects[name] = (version + 1, bytes)
        written.append(bytes)
        notify(.storage)
        if losesNextWriteAnswer {
            losesNextWriteAnswer = false
            throw DeviceCloudError.offline
        }
        return .written(version: version + 1)
    }

    fileprivate func clear(_ id: UUID, epoch known: Int) throws {
        try enter(id)
        guard known == epoch else { throw DeviceCloudError.epochChanged }
        emptyStorage()
    }

    fileprivate func events(_ id: UUID) throws -> AsyncThrowingStream<DeviceCloudEvent, Error> {
        try enter(id)
        sessions[id]?.listeners.values.forEach { $0.yield(.replaced) }
        close(id, error: nil)
        let key = UUID()
        return AsyncThrowingStream { continuation in
            continuation.onTermination = { [weak self] _ in Task { await self?.forget(id, key) } }
            sessions[id]?.listeners[key] = continuation
            continuation.yield(.ready)
        }
    }

    private func forget(_ id: UUID, _ key: UUID) { sessions[id]?.listeners[key] = nil }
    var listenerCount: Int { sessions.values.reduce(0) { $0 + $1.listeners.count } }
}

/// One sign-in at the service in memory.
struct MemoryDeviceConnection: DeviceCloud {
    let cloud: MemoryDeviceCloud
    let session: UUID

    func entitlements() async -> Set<String>? {
        if await cloud.isEnded(session) { return nil }
        return await cloud.isMember ? [DeviceEntitlement.relay, DeviceEntitlement.sync] : []
    }
    func signOut() async { await cloud.endSession(session) }
    func register(record: Data) async throws { try await cloud.register(session, record: record) }
    func devices() async throws -> CloudDeviceList { try await cloud.list(session) }
    func remove(_ device: DeviceID) async throws { try await cloud.remove(session, device: device) }
    func send(_ bytes: Data, id: Data, to device: DeviceID, expiresAt: Date?) async throws {
        try await cloud.send(session, bytes: bytes, id: id, to: device, expiresAt: expiresAt)
    }
    func inbox(after receipt: String?) async throws -> CloudInbox { try await cloud.inbox(session, after: receipt) }
    func acknowledge(_ receipts: [String]) async throws { try await cloud.acknowledge(session, receipts: receipts) }
    func object(className: String, object: String) async throws -> CloudObject { try await cloud.object(session, name: className + "/" + object) }
    func write(_ bytes: Data, className: String, object: String, over current: CloudObject) async throws -> CloudWrite {
        try await cloud.write(session, bytes: bytes, name: className + "/" + object, over: current)
    }
    func clear(epoch: Int) async throws { try await cloud.clear(session, epoch: epoch) }
    func events() async throws -> AsyncThrowingStream<DeviceCloudEvent, Error> { try await cloud.events(session) }
}

extension DeviceLink {
    /// A device over a service in memory. Two of them on one `cloud` are two devices of one
    /// account and work with each other for real, down to the encryption. Nothing is kept.
    public static func inMemory(_ cloud: MemoryDeviceCloud, platform: DevicePlatform, name: String,
                                inbox: DeviceTextInbox? = nil, settings: SyncedSettingsSource? = nil,
                                clipboard: DeviceClipboardSource? = nil) -> DeviceLink {
        DeviceLink(cloud: cloud.signIn(), storage: .temporary(), platform: platform, name: name, inbox: inbox, settings: settings, clipboard: clipboard, pace: 0.2)
    }
}
