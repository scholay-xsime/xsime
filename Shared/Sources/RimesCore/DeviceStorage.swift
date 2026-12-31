import CryptoKit
import Foundation

// What a device keeps: its keys and whom it trusts in the keychain, the rest in files.

public enum DeviceStorageError: Error, Equatable, Sendable {
    /// The keychain or a file cannot be used now: before the first unlock, say, or in a
    /// keyboard without Full Access.
    case unavailable
    /// Written by a newer version of the app.
    case newer
}

/// One secret item: the device's keys, the devices it trusts and the sync key.
public protocol DeviceSecretStore: Sendable {
    func read() throws -> Data?
    func write(_ data: Data) throws
    func delete() throws
}

/// For tests, previews and the stand-in. Nothing is stored.
public final class MemoryDeviceSecretStore: DeviceSecretStore, @unchecked Sendable {
    private let lock = NSLock()
    private var data: Data?

    public init() {}
    public func read() throws -> Data? { lock.lock(); defer { lock.unlock() }; return data }
    public func write(_ data: Data) throws { lock.lock(); defer { lock.unlock() }; self.data = data }
    public func delete() throws { lock.lock(); defer { lock.unlock() }; data = nil }
}

/// Prints as its type only, so that keys, codes and content cannot reach a log or a crash
/// message by way of a string.
protocol Unprintable: CustomStringConvertible, CustomDebugStringConvertible, CustomReflectable {}

extension Unprintable {
    public var description: String { String(describing: type(of: self)) }
    public var debugDescription: String { description }
    public var customMirror: Mirror { Mirror(self, children: [:]) }
}

extension DeviceIdentity: Unprintable {}
extension DeviceRecord: Unprintable {}
extension DeviceMessage: Unprintable {}
extension DeviceSyncKeyGrant: Unprintable {}
extension SealedDeviceEnvelope: Unprintable {}
extension PairingCode: Unprintable {}
extension PairingMessage: Unprintable {}
extension PairingHost: Unprintable {}
extension PairingGuest: Unprintable {}
extension SettingsSyncKey: Unprintable {}
extension SettingsSyncItem: Unprintable {}
extension SettingsSyncDocument: Unprintable {}
extension DeviceVault: Unprintable {}

/// The keychain item. Who is trusted is kept here and not in a file, because it decides who
/// can read what this device sends.
struct DeviceVault: Equatable, Sendable, Codable {
    struct Peer: Equatable, Sendable, Codable {
        let id: DeviceID
        /// The peer's signed record, as checked when it was paired or last renewed.
        var record: Data
        var pairedAt: Date
        /// Whether anything new and valid has arrived from it since. A computer sends nothing before.
        var confirmed: Bool
        /// On a phone: the computer has not been heard of since it was told hello, so it is told again.
        var needsHello: Bool
    }

    /// Somebody who still has to hear that a device was removed. Kept until the answer to that
    /// is here, however long the other one is away.
    struct Notice: Equatable, Sendable, Codable {
        let removed: DeviceID
        let recipient: DeviceID
        /// Whether a device has taken on to replace the sync key.
        let rotates: Bool
    }

    struct Sync: Equatable, Sendable, Codable {
        /// Off keeps the key: whoever turns sync on again must not need another device for it.
        var enabled: Bool
        var key: SettingsSyncKey?
        /// A key made here that no object is known to use yet.
        var pending: SettingsSyncKey?
        /// Other keys the object may turn out to use: those other devices sent, and those made
        /// here before `pending`.
        var offered: [SettingsSyncKey] = []
        /// The name of the key the object uses, while this device does not have it.
        var wanted: Data?
        var mark: SettingsSyncMark?
        /// Devices that were removed and may know the key, and from when on this device replaces
        /// it. Until then the one who removed them may do that. The key is handed to nobody
        /// while there are any.
        var exposed: [DeviceID: Date] = [:]
        /// The highest turn of the key from before the service was emptied on the user's word.
        var past: UInt32 = 0

        /// The highest turn of the key this device knows of. One made here for a fresh start comes after it.
        var generation: UInt32 {
            ([past, key?.generation ?? 0, pending?.generation ?? 0, mark?.generation ?? 0] + offered.map(\.generation)).max() ?? 0
        }

        /// Whether a turn of the key that nobody has vouched for can be right. The number goes up
        /// by one at a time. Without a bound a single wrong one would use up all there are.
        func canFollow(_ generation: UInt32) -> Bool { generation <= max(self.generation, 1_000_000) + 1_000 }

        func needsNewKey(at now: Date) -> Bool { exposed.values.contains { $0 <= now } }
        /// Whether this device sees to it that the key is replaced, now or later.
        var isReplacingKey: Bool { enabled && !exposed.isEmpty }
    }

    static let version = 1
    static let maximumPeers = 50
    static let maximumRemoved = 200
    static let maximumNotices = 200

    var version = DeviceVault.version
    /// Which machine the keys were made on, where the keychain does not see to that itself.
    var host: Data?
    /// The service's name for the account the devices belong to.
    var account: String?
    let signingSeed: Data
    let agreementSeed: Data
    var sequence: UInt64
    /// The name in the latest record.
    var name: String
    /// The name the user chose, if any.
    var chosenName: String?
    private(set) var peers: [Peer] = []
    /// Devices that may not come back, the latest last.
    private(set) var removed: [DeviceID] = []
    private(set) var notices: [Notice] = []
    /// Removed here, and the service has not been told yet.
    var removalsToReport: [DeviceID] = []
    var sync: Sync?

    init(identity: DeviceIdentity, host: Data?, name: String) {
        signingSeed = identity.signing.rawRepresentation
        agreementSeed = identity.agreement.rawRepresentation
        self.host = host
        self.name = name
        sequence = 1
    }

    func identity() throws -> DeviceIdentity { try DeviceIdentity(signingSeed: signingSeed, agreementSeed: agreementSeed) }

    func peer(_ device: DeviceID) -> Peer? { peers.first { $0.id == device } }
    /// The checked record of a device this one trusts.
    func record(of device: DeviceID) -> DeviceRecord? {
        guard let record = peer(device).flatMap({ try? DeviceRecord(signed: $0.record) }), record.id == device else { return nil }
        return record
    }

    /// Trusts a device from now on. A phone knows that the computer trusts it, and says hello; a
    /// computer waits for that.
    mutating func add(_ record: DeviceRecord, confirmed: Bool, now: Date) throws {
        peers.removeAll { $0.id == record.id }
        guard peers.count < Self.maximumPeers else { throw DeviceCloudError.other("too_many_devices") }
        peers.append(Peer(id: record.id, record: record.signed, pairedAt: now, confirmed: confirmed, needsHello: confirmed))
    }

    /// Something new and valid has arrived from a device.
    mutating func hear(from device: DeviceID) {
        guard let index = peers.firstIndex(where: { $0.id == device }) else { return }
        peers[index].confirmed = true
        peers[index].needsHello = false
    }

    /// Takes a newer record of a trusted device, if it is one.
    mutating func renew(_ record: DeviceRecord) {
        guard let index = peers.firstIndex(where: { $0.id == record.id }), let stored = self.record(of: record.id),
              record.canReplace(stored), record.sequence > stored.sequence
        else { return }
        peers[index].record = record.signed
    }

    /// Stops trusting a device, for good. `date`: from when on this device replaces the sync key,
    /// or nil if that device cannot know the one in use.
    mutating func remove(_ device: DeviceID, replacingKeyFrom date: Date?) {
        forget(device)
        removed.removeAll { $0 == device }
        removed.append(device)
        removed.removeFirst(max(0, removed.count - Self.maximumRemoved))
        if let date { expose(device, from: date) }
    }

    /// Takes back that a device is trusted, as if it had never been: it may be paired again.
    mutating func revoke(_ device: DeviceID, now: Date) {
        // Nothing is sent to one that is not confirmed, no key either.
        let mayKnowKey = peer(device)?.confirmed == true
        forget(device)
        if mayKnowKey { expose(device, from: now) }
    }

    private mutating func forget(_ device: DeviceID) {
        peers.removeAll { $0.id == device }
        notices.removeAll { $0.recipient == device }
    }

    private mutating func expose(_ device: DeviceID, from date: Date) {
        guard let sync, sync.key != nil || !sync.offered.isEmpty else { return }
        self.sync?.exposed[device] = min(date, sync.exposed[device] ?? date)
        // One is enough to have the key replaced.
        if let exposed = self.sync?.exposed, exposed.count > Self.maximumRemoved, let latest = exposed.max(by: { $0.value < $1.value }) {
            self.sync?.exposed[latest.key] = nil
        }
    }

    /// Everybody this device trusts, except the one it has it from, is to hear of a removal.
    mutating func announce(removalOf device: DeviceID, rotates: Bool, except source: DeviceID? = nil) {
        notices.removeAll { $0.removed == device }
        notices += peers.filter { $0.id != source }.map { Notice(removed: device, recipient: $0.id, rotates: rotates) }
        notices.removeFirst(max(0, notices.count - Self.maximumNotices))
    }

    /// The recipient has answered.
    mutating func settle(noticeOf device: DeviceID, to recipient: DeviceID) {
        notices.removeAll { $0.removed == device && $0.recipient == recipient }
    }
}

/// The envelopes this device has already dealt with, shared by its processes and kept across
/// restarts, each with what was answered: a sender that missed the answer sends the same bytes
/// again, and must get the same answer without the user getting the text twice.
struct DeviceReplayLog: Equatable, Sendable {
    struct Entry: Equatable, Sendable {
        var expiry: UInt64
        /// What the sender was told, if it was told how it went.
        var receipt: DeviceReceipt?
        /// When this device last answered. 0 if it has not.
        var answeredAt: UInt64 = 0
    }

    static let maximumEntries = 20_000
    /// How long an entry outlives its envelope.
    static let margin: UInt64 = 86_400
    /// How long one answer has to do.
    static let answerInterval: UInt64 = 3_600
    private static let marker = Data("XSR".utf8)

    /// When the log was started anew because the one before was gone. A text that is not newer
    /// may have been here. 0 for the log made together with the keys, before which nothing can have been.
    private(set) var created: UInt64
    /// The latest expiry of any entry that was cleared away.
    private(set) var floor: UInt64 = 0
    private(set) var entries: [Data: Entry] = [:]
    /// When each device was last told that this one is too old for its messages.
    private(set) var refusals: [DeviceID: UInt64] = [:]

    init(created: UInt64) { self.created = created }

    init(decoding data: Data) throws {
        var reader = ByteReader(data)
        guard try reader.raw(3) == Self.marker else { throw DeviceProtocolError.malformed }
        guard try reader.integer(UInt8.self) == 1 else { throw DeviceProtocolError.unsupportedVersion }
        created = try reader.integer(UInt64.self)
        floor = try reader.integer(UInt64.self)
        for _ in 0..<(try reader.integer(UInt32.self)) {
            let id = try reader.raw(DeviceEnvelope.idLength), expiry = try reader.integer(UInt64.self)
            let status = try reader.integer(UInt8.self), reason = try reader.integer(UInt8.self)
            entries[id] = Entry(expiry: expiry, receipt: status == 0 ? nil : try DeviceReceipt(status: status, reason: reason), answeredAt: try reader.integer(UInt64.self))
        }
        for _ in 0..<(try reader.integer(UInt16.self)) {
            guard let device = DeviceID(bytes: try reader.raw(DeviceID.length)) else { throw DeviceProtocolError.malformed }
            refusals[device] = try reader.integer(UInt64.self)
        }
        try reader.finish()
    }

    func encoded() -> Data {
        var writer = ByteWriter(Self.marker)
        writer.integer(UInt8(1))
        writer.integer(created)
        writer.integer(floor)
        writer.integer(UInt32(entries.count))
        for (id, entry) in entries {
            writer.raw(id)
            writer.integer(entry.expiry)
            writer.integer(entry.receipt?.status ?? 0)
            writer.integer(entry.receipt?.reason ?? 0)
            writer.integer(entry.answeredAt)
        }
        writer.integer(UInt16(refusals.count))
        for (device, time) in refusals {
            writer.raw(device.bytes)
            writer.integer(time)
        }
        return writer.data
    }

    /// Whether an envelope that has no entry may have had one.
    func hasDropped(expiry: UInt64) -> Bool { expiry <= floor }

    /// Whether a text made at this time would be in the log if it had been here before.
    func covers(_ createdAt: UInt64) -> Bool { created == 0 || createdAt > created + DeviceEnvelope.clockTolerance }

    /// Whether the answer to an envelope is still good. A time still to come is from a clock that has been put right since.
    func isAnswered(_ id: Data, now: UInt64) -> Bool { entries[id].map { Self.isRecent($0.answeredAt, now) } ?? false }

    private static func isRecent(_ time: UInt64, _ now: UInt64) -> Bool { time <= now && now - time < answerInterval }

    mutating func record(id: Data, expiry: UInt64, receipt: DeviceReceipt? = nil, answered: Bool = false, now: UInt64) {
        entries[id] = Entry(expiry: expiry, receipt: receipt, answeredAt: answered ? now : entries[id]?.answeredAt ?? 0)
        var gone = entries.filter { $0.value.expiry + Self.margin < now }.map(\.key)
        if entries.count - gone.count > Self.maximumEntries {
            gone = entries.sorted { $0.value.expiry < $1.value.expiry }.prefix(entries.count - Self.maximumEntries).map(\.key)
        }
        for id in gone { floor = max(floor, entries.removeValue(forKey: id)?.expiry ?? 0) }
    }

    /// Whether to tell a device that this one is too old for its message, and notes that it is
    /// told. Nobody can say here what the message was. If it was the same from the other side,
    /// two versions would go on refusing each other for ever.
    mutating func refuses(_ device: DeviceID, now: UInt64) -> Bool {
        refusals = refusals.filter { Self.isRecent($0.value, now) }
        guard refusals[device] == nil else { return false }
        refusals[device] = now
        return true
    }

    /// A log started while the clock ran ahead would call every text older than itself. Returns whether it was one.
    mutating func followClock(_ now: UInt64) -> Bool {
        guard created > now + DeviceEnvelope.clockTolerance else { return false }
        created = now
        return true
    }
}

/// What this device has sent or still has to send. Only sealed bytes are kept, never a text.
///
/// That the service took an envelope does not mean that it arrives: what waits there can be lost.
/// So whatever has an answer is kept until that is here, and the same bytes are sent again.
struct DeviceOutbox: Equatable, Sendable, Codable {
    enum Kind: Equatable, Sendable, Codable {
        /// Shown to the user. Answered with a receipt.
        case text
        /// That a device was removed. Answered with a receipt.
        case removal(DeviceID, rotates: Bool)
        /// Answered with hello, or anything else from the computer.
        case hello
        /// The wish for the key with this name. Answered with the key.
        case keyRequest(Data)
        /// The answer to the message with this number. Should it get lost, the message comes again.
        case answer(Data)
        /// A new sync key for a device that has not asked. Should it get lost, the device will ask.
        case key

        var message: DeviceMessage? {
            switch self {
            case .removal(let device, let rotates): return .deviceRemoved(device, rotates: rotates)
            case .hello: return .hello
            case .keyRequest(let key): return .syncKeyRequest(keyID: key)
            case .text, .answer, .key: return nil
            }
        }
    }

    enum State: Equatable, Sendable, Codable {
        case waiting
        /// The service has had it.
        case sent
        case accepted
        case rejected(DeviceReceipt.Reason)
        case failed(DeviceTransferFailure)
    }

    struct Entry: Equatable, Sendable, Codable {
        let id: Data
        let recipient: DeviceID
        let kind: Kind
        let createdAt: Date
        let expiresAt: Date
        /// The sealed bytes, for as long as they may have to be sent. Sending again sends these.
        var envelope: Data?
        var state = State.waiting
        /// How often it was offered to the service, and when last.
        var tries = 0
        var triedAt: Date?
        /// By the service's clock it was over already when it was last offered.
        var wasLate: Bool?

        var isOpen: Bool { envelope != nil && (state == .waiting || state == .sent) }
        /// A text the service has not had yet. How that goes is told to the user.
        var isNewText: Bool { kind == .text && state == .waiting }

        /// When to send it next. `minute` is that long, except in tests.
        func due(minute: TimeInterval, isFreshStart: Bool) -> Date {
            guard let triedAt else { return .distantPast }
            let waits: [Double] = [1, 10, 60, 360]
            return triedAt + minute * (isFreshStart ? 1 : tries <= waits.count ? waits[max(tries, 1) - 1] : 720)
        }
    }

    static let maximumTexts = 100
    static let maximumOthers = 900
    /// For all envelopes together. A keyboard has little memory.
    static let maximumBytes = 2_000_000
    private(set) var entries: [Entry] = []

    mutating func add(_ envelope: SealedDeviceEnvelope, as kind: Kind, now: Date) {
        entries.append(Entry(id: envelope.id, recipient: envelope.recipient, kind: kind, createdAt: now, expiresAt: envelope.expiresAt, envelope: envelope.bytes))
    }

    func contains(_ kind: Kind, for device: DeviceID) -> Bool { entries.contains { $0.kind == kind && $0.recipient == device } }

    /// What to offer to the service now. A time still to come is from a clock that has been put
    /// right since. New texts go first: all that is sent again may be more than the service takes
    /// in a minute.
    func due(at now: Date, minute: TimeInterval, isFreshStart: Bool) -> [Entry] {
        let due = entries.filter { $0.isOpen && now <= $0.expiresAt && ($0.due(minute: minute, isFreshStart: isFreshStart) <= now || $0.triedAt.map { $0 > now } == true) }
        return due.filter(\.isNewText) + due.filter { !$0.isNewText }
    }

    /// When there is something to offer again.
    func nextDue(after now: Date, minute: TimeInterval) -> Date? {
        entries.filter { $0.isOpen && now <= $0.expiresAt }.map { $0.due(minute: minute, isFreshStart: false) }.min()
    }

    /// Whether something here cannot be sent because this device's clock is behind. The service's
    /// was past the end of it, and time does not run backwards: as long as this one is not there
    /// yet, it is this one that is wrong.
    func isClockBehind(now: Date) -> Bool {
        entries.contains { $0.isOpen && $0.wasLate == true && $0.expiresAt > now }
    }

    /// Notes that an entry was offered to the service, whether it was taken, and if not, why, as
    /// far as that is something to tell the user.
    mutating func tried(_ id: Data, wasTaken: Bool, _ failure: DeviceTransferFailure? = nil, now: Date) {
        // The answer to it may have been quicker than the service's own.
        guard let index = entries.firstIndex(where: { $0.id == id }), entries[index].isOpen else { return }
        entries[index].tries += 1
        entries[index].triedAt = now
        entries[index].wasLate = failure == .clockBehind
        switch entries[index].kind {
        case .answer, .key:
            if wasTaken { entries.remove(at: index) }
        case .text, .removal, .hello, .keyRequest:
            if wasTaken {
                entries[index].state = .sent
            } else if let failure, entries[index].kind == .text, entries[index].state == .waiting {
                // The user decides. A text the service has had before is offered again all the same.
                entries[index].state = .failed(failure)
                entries[index].envelope = nil
            }
        }
    }

    /// Takes a receipt only for something sent to the very device it comes from. The first one
    /// stands. Returns what it was for.
    @discardableResult
    mutating func receive(_ receipt: DeviceReceipt, for message: Data, from device: DeviceID) -> Kind? {
        guard let index = entries.firstIndex(where: { $0.id == message && $0.recipient == device }) else { return nil }
        let entry = entries[index], state: State
        switch receipt {
        case .accepted: state = .accepted
        case .rejected(let reason): state = .rejected(reason)
        case .ignored: return nil
        }
        switch (entry.kind, entry.state) {
        case (.text, .accepted), (.text, .rejected): return nil
        // Also for one that is not sent again, or that the service seemed to refuse: it has arrived.
        case (.text, _):
            entries[index].state = state
            entries[index].envelope = nil
        case (.removal, _): entries.remove(at: index)
        case (.hello, _), (.keyRequest, _), (.answer, _), (.key, _): return nil
        }
        return entry.kind
    }

    /// Drops what no longer has to be said until it is answered.
    mutating func keep(standing: [(kind: Kind, recipient: DeviceID)]) {
        entries.removeAll { entry in
            switch entry.kind {
            case .removal, .hello, .keyRequest: return !standing.contains { $0.kind == entry.kind && $0.recipient == entry.recipient }
            case .text, .answer, .key: return false
            }
        }
    }

    mutating func removeAll(for device: DeviceID, _ kind: Kind? = nil) { entries.removeAll { $0.recipient == device && (kind == nil || $0.kind == kind) } }

    /// Drops what has run out. Finished texts stay for a day so the user can see how they went.
    mutating func prune(now: Date) {
        entries.removeAll { entry in
            guard entry.kind == .text else { return now > entry.expiresAt }
            switch entry.state {
            case .waiting, .sent: return now > entry.expiresAt + 86_400
            case .accepted, .rejected, .failed: return now > entry.createdAt + 86_400
            }
        }
        let texts = entries.filter { $0.kind == .text }, others = entries.filter { $0.kind != .text }
        let gone = Set(texts.filter { $0.state != .waiting }.prefix(max(0, texts.count - Self.maximumTexts)).map(\.id)
            + others.prefix(max(0, others.count - Self.maximumOthers)).map(\.id))
        entries.removeAll { gone.contains($0.id) }
        var bytes = 0
        for index in entries.indices.reversed() {
            bytes += entries[index].envelope?.count ?? 0
            // The service had it: the oldest of these are the ones not sent again.
            if bytes > Self.maximumBytes, entries[index].state == .sent { entries[index].envelope = nil }
        }
    }
}

/// A lock on a file, which holds between processes and between tasks of one process. It is
/// only ever held for a short piece of work on this device, never while waiting for anything.
final class DeviceFileLock: @unchecked Sendable {
    private var descriptor: Int32

    private init(_ descriptor: Int32) { self.descriptor = descriptor }
    deinit { release() }

    static func acquire(_ url: URL) async throws -> DeviceFileLock {
        // Whoever has no time left must not take it.
        try Task.checkCancellation()
        let descriptor = open(url.path, O_CREAT | O_RDWR | O_CLOEXEC, 0o600)
        guard descriptor >= 0 else { throw DeviceStorageError.unavailable }
        for _ in 0..<500 {
            if flock(descriptor, LOCK_EX | LOCK_NB) == 0 { return DeviceFileLock(descriptor) }
            do {
                try await Task.sleep(nanoseconds: 20_000_000)
            } catch {
                close(descriptor)
                throw error
            }
        }
        close(descriptor)
        throw DeviceStorageError.unavailable
    }

    func release() {
        guard descriptor >= 0 else { return }
        flock(descriptor, LOCK_UN)
        close(descriptor)
        descriptor = -1
    }
}

/// Where one device keeps all this. The app and its keyboard use the same places.
public struct DeviceLinkStorage: Sendable {
    let secrets: DeviceSecretStore
    let directory: URL
    let host: Data?

    /// `directory` belongs to this alone. `host` names the machine, on a system whose keychain
    /// can be carried to another one.
    public init(secrets: DeviceSecretStore, directory: URL, host: Data? = nil) {
        self.secrets = secrets
        self.directory = directory
        self.host = host
    }

    /// Nothing is kept once the process ends.
    static func temporary() -> DeviceLinkStorage {
        DeviceLinkStorage(secrets: MemoryDeviceSecretStore(),
                          directory: FileManager.default.temporaryDirectory.appendingPathComponent("rimes-devices-" + UUID().uuidString, isDirectory: true))
    }

    private static let seenFile = "seen-v1"
    private static let outboxFile = "outbox-v1.json"
    private static let baseFile = "settings-v1"
    private static let asksFile = "clipboard-asks-v1.json"

    func lock() async throws -> DeviceFileLock {
        do {
            try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true, attributes: [.posixPermissions: 0o700])
        } catch {
            throw DeviceStorageError.unavailable
        }
        return try await DeviceFileLock.acquire(directory.appendingPathComponent("lock"))
    }

    // MARK: Keychain

    /// The stored keys, or nil when this is not a device yet. Keys that were made on another
    /// machine are not this one's: two machines must never be the same device.
    func vault() throws -> DeviceVault? {
        guard let stored = try storedVault(), stored.host == host else { return nil }
        return stored
    }

    private func storedVault() throws -> DeviceVault? {
        // A machine that cannot tell which one it is neither uses what is stored nor deletes it.
        guard host?.isEmpty != true else { throw DeviceStorageError.unavailable }
        let data: Data
        do {
            guard let stored = try secrets.read() else { return nil }
            data = stored
        } catch {
            throw DeviceStorageError.unavailable
        }
        struct Version: Decodable { let version: Int }
        guard let version = try? JSONDecoder().decode(Version.self, from: data).version else { throw DeviceStorageError.unavailable }
        guard version <= DeviceVault.version else { throw DeviceStorageError.newer }
        guard let vault = try? JSONDecoder().decode(DeviceVault.self, from: data) else { throw DeviceStorageError.unavailable }
        return vault
    }

    /// Whether `repair` has something to do.
    func needsRepair(now: UInt64) throws -> Bool {
        guard let stored = try storedVault() else { return false }
        guard stored.host == host, var log = try storedLog() else { return true }
        return log.followClock(now)
    }

    /// Deletes keys that came here from another machine, and makes the record of seen messages
    /// good again. Only while holding the lock: another process may be making new ones.
    func repair(now: UInt64) throws {
        guard let stored = try storedVault() else { return }
        guard stored.host == host else { return try erase() }
        _ = try replayLog(now: now)
    }

    /// Stores the keys of a device made just now. Whatever an earlier one left behind goes first.
    func begin(_ vault: DeviceVault) throws {
        try erase()
        try save(DeviceReplayLog(created: 0))
        try save(vault)
    }

    func save(_ vault: DeviceVault) throws {
        do {
            try secrets.write(try JSONEncoder().encode(vault))
        } catch {
            throw DeviceStorageError.unavailable
        }
    }

    /// Forgets the device: keys, trusted devices, sync key and everything kept with them.
    func erase() throws {
        do {
            try secrets.delete()
        } catch {
            throw DeviceStorageError.unavailable
        }
        [Self.seenFile, Self.outboxFile, Self.baseFile, Self.asksFile].forEach(remove)
    }

    // MARK: Files

    private func read(_ name: String) throws -> Data? {
        let url = directory.appendingPathComponent(name)
        guard FileManager.default.fileExists(atPath: url.path) else { return nil }
        do {
            return try Data(contentsOf: url)
        } catch {
            throw DeviceStorageError.unavailable
        }
    }

    private func write(_ data: Data, _ name: String) throws {
        var url = directory.appendingPathComponent(name)
        do {
            #if os(iOS)
            try data.write(to: url, options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication])
            #else
            try data.write(to: url, options: .atomic)
            #endif
            try FileManager.default.setAttributes([.posixPermissions: 0o600], ofItemAtPath: url.path)
        } catch {
            throw DeviceStorageError.unavailable
        }
        #if canImport(Darwin)
        var values = URLResourceValues()
        values.isExcludedFromBackup = true
        try? url.setResourceValues(values)
        #endif
    }

    private func remove(_ name: String) { try? FileManager.default.removeItem(at: directory.appendingPathComponent(name)) }

    /// Nil when there is none, or none that can be made out. One that cannot be read now stops
    /// everything that depends on it: it does not count as gone.
    private func storedLog() throws -> DeviceReplayLog? {
        guard let data = try read(Self.seenFile) else { return nil }
        do {
            return try DeviceReplayLog(decoding: data)
        } catch DeviceProtocolError.unsupportedVersion {
            throw DeviceStorageError.newer
        } catch {
            return nil
        }
    }

    /// The record of seen messages. One that is gone is started anew and stored at once, before
    /// anything is judged by it: made again for every message, it would be younger than all of
    /// them. Only while holding the lock.
    func replayLog(now: UInt64) throws -> DeviceReplayLog {
        let stored = try storedLog()
        var log = stored ?? DeviceReplayLog(created: now)
        if log.followClock(now) || stored == nil { try save(log) }
        return log
    }

    func save(_ log: DeviceReplayLog) throws { try write(log.encoded(), Self.seenFile) }

    /// An outbox that cannot be read is started anew: it holds nothing that is not lost by then.
    func outbox() throws -> DeviceOutbox {
        guard let data = try read(Self.outboxFile) else { return DeviceOutbox() }
        return (try? JSONDecoder().decode(DeviceOutbox.self, from: data)) ?? DeviceOutbox()
    }

    func save(_ outbox: DeviceOutbox) throws { try write(try JSONEncoder().encode(outbox), Self.outboxFile) }

    // MARK: Clipboard requests under way

    private struct ClipboardAsk: Codable {
        var id: Data
        var at: UInt64
    }

    private func storedAsks(now: UInt64) throws -> [ClipboardAsk] {
        guard let data = try read(Self.asksFile) else { return [] }
        // A time still to come is from a clock that has been put right since.
        return ((try? JSONDecoder().decode([ClipboardAsk].self, from: data)) ?? []).filter { $0.at <= now && now - $0.at <= DeviceClipboard.askLifetime }
    }

    /// The numbers of the requests for a computer's clipboard that some process of this app
    /// waits on. The answer to one is left for the process that asked. Numbers and times only.
    func clipboardAsks(now: UInt64) throws -> [Data] { try storedAsks(now: now).map(\.id) }

    /// Notes that this process asks, or that it is done with it. Only while holding the lock.
    func setClipboardAsk(_ id: Data, isOpen: Bool, now: UInt64) throws {
        var asks = try storedAsks(now: now).filter { $0.id != id }
        if isOpen { asks.append(ClipboardAsk(id: id, at: now)) }
        if asks.isEmpty { remove(Self.asksFile) } else { try write(try JSONEncoder().encode(asks), Self.asksFile) }
    }

    /// What this device had at its last sync, or nil when it has not joined yet.
    func syncBase() throws -> SettingsSyncBase? { try read(Self.baseFile).flatMap { try? SettingsSyncBase(decoding: $0) } }

    func save(base: SettingsSyncBase?, device: DeviceID) throws {
        guard let base else { return remove(Self.baseFile) }
        try write(try base.encoded(device: device), Self.baseFile)
    }
}
