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
        /// Whether anything valid has arrived from it since. A computer sends nothing before.
        var confirmed: Bool
    }

    struct Sync: Equatable, Sendable, Codable {
        /// Off keeps the key: whoever turns sync on again must not need another device for it.
        var enabled: Bool
        var key: SettingsSyncKey?
        /// A key made here that no object is known to use yet.
        var pending: SettingsSyncKey?
        /// Keys other devices sent, until the object at the service names one of them.
        var offered: [SettingsSyncKey] = []
        var mark: SettingsSyncMark?
        /// A device that knows the key was removed. Nothing is written until the key is replaced.
        var needsNewKey = false
    }

    static let version = 1
    static let maximumPeers = 50
    static let maximumRemoved = 200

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

    mutating func add(_ record: DeviceRecord, confirmed: Bool, now: Date) throws {
        peers.removeAll { $0.id == record.id }
        guard peers.count < Self.maximumPeers else { throw DeviceCloudError.other("too_many_devices") }
        peers.append(Peer(id: record.id, record: record.signed, pairedAt: now, confirmed: confirmed))
    }

    mutating func confirm(_ device: DeviceID) {
        guard let index = peers.firstIndex(where: { $0.id == device }) else { return }
        peers[index].confirmed = true
    }

    /// Takes a newer record of a trusted device, if it is one.
    mutating func renew(_ record: DeviceRecord) {
        guard let index = peers.firstIndex(where: { $0.id == record.id }), let stored = self.record(of: record.id),
              record.canReplace(stored), record.sequence > stored.sequence
        else { return }
        peers[index].record = record.signed
    }

    /// Stops trusting a device, for good. Returns whether it was trusted.
    @discardableResult
    mutating func remove(_ device: DeviceID) -> Bool {
        let before = peers.count
        peers.removeAll { $0.id == device }
        removed.removeAll { $0 == device }
        removed.append(device)
        removed.removeFirst(max(0, removed.count - Self.maximumRemoved))
        return peers.count < before
    }
}

/// The envelopes this device has already dealt with, shared by its processes and kept across
/// restarts. An envelope it cannot judge counts as seen.
struct DeviceReplayLog: Equatable, Sendable {
    static let maximumEntries = 20_000
    /// How long an entry outlives its envelope.
    static let margin: UInt64 = 86_400
    private static let marker = Data("XSR".utf8)

    /// When the log was started anew because the one before was gone: what is not newer may have
    /// been seen. 0 for the log made together with the keys, before which nothing can have been.
    let created: UInt64
    /// The latest expiry of any entry that was cleared away.
    private(set) var floor: UInt64 = 0
    private(set) var entries: [Data: UInt64] = [:]

    init(created: UInt64) { self.created = created }

    init(decoding data: Data) throws {
        var reader = ByteReader(data)
        guard try reader.raw(3) == Self.marker, try reader.integer(UInt8.self) == 1 else { throw DeviceProtocolError.malformed }
        created = try reader.integer(UInt64.self)
        floor = try reader.integer(UInt64.self)
        for _ in 0..<(try reader.integer(UInt32.self)) {
            entries[try reader.raw(DeviceEnvelope.idLength)] = try reader.integer(UInt64.self)
        }
        try reader.finish()
    }

    func encoded() -> Data {
        var writer = ByteWriter(Self.marker)
        writer.integer(UInt8(1))
        writer.integer(created)
        writer.integer(floor)
        writer.integer(UInt32(entries.count))
        for (id, expiry) in entries {
            writer.raw(id)
            writer.integer(expiry)
        }
        return writer.data
    }

    func check(_ envelope: AuthenticDeviceEnvelope) throws { try check(id: envelope.id, createdAt: envelope.createdAt, expiry: envelope.expiry) }

    func check(id: Data, createdAt: UInt64, expiry: UInt64) throws {
        guard entries[id] == nil, expiry > floor, created == 0 || createdAt > created + DeviceEnvelope.clockTolerance else { throw DeviceProtocolError.replayed }
    }

    mutating func record(id: Data, expiry: UInt64, now: UInt64) {
        entries[id] = expiry
        var gone = entries.filter { $0.value + Self.margin < now }.map(\.key)
        if entries.count - gone.count > Self.maximumEntries {
            gone = entries.sorted { $0.value < $1.value }.prefix(entries.count - Self.maximumEntries).map(\.key)
        }
        for id in gone { floor = max(floor, entries.removeValue(forKey: id) ?? 0) }
    }
}

/// What this device has sent or still has to send. Only sealed bytes are kept, never a text.
struct DeviceOutbox: Equatable, Sendable, Codable {
    enum State: Equatable, Sendable, Codable {
        case waiting
        /// The service has it.
        case sent
        case accepted
        case rejected(DeviceReceipt.Reason)
        case failed(DeviceTransferFailure)
    }

    struct Entry: Equatable, Sendable, Codable {
        let id: Data
        let recipient: DeviceID
        /// Only texts are shown to the user and answered with a receipt.
        let isText: Bool
        let createdAt: Date
        let expiresAt: Date
        /// The sealed bytes, until the service has them. Sending again sends these.
        var envelope: Data?
        var state: State
    }

    static let maximumTexts = 100
    static let maximumEntries = 1_000
    private(set) var entries: [Entry] = []

    var waiting: [Entry] { entries.filter { $0.state == .waiting && $0.envelope != nil } }

    mutating func add(_ envelope: SealedDeviceEnvelope, isText: Bool, now: Date) {
        entries.append(Entry(id: envelope.id, recipient: envelope.recipient, isText: isText, createdAt: now, expiresAt: envelope.expiresAt,
                             envelope: envelope.bytes, state: .waiting))
    }

    mutating func markSent(_ id: Data) {
        guard let index = entries.firstIndex(where: { $0.id == id }) else { return }
        if entries[index].isText {
            entries[index].envelope = nil
            // A receipt may have been quicker than the answer to our own request.
            if entries[index].state == .waiting { entries[index].state = .sent }
        } else {
            entries.remove(at: index)
        }
    }

    mutating func fail(_ id: Data, _ failure: DeviceTransferFailure) {
        guard let index = entries.firstIndex(where: { $0.id == id }) else { return }
        if entries[index].isText {
            entries[index].envelope = nil
            entries[index].state = .failed(failure)
        } else {
            entries.remove(at: index)
        }
    }

    /// Takes a receipt only for a text sent to the very device it comes from.
    mutating func receive(_ receipt: DeviceReceipt, for message: Data, from device: DeviceID) {
        guard let index = entries.firstIndex(where: { $0.id == message && $0.isText && $0.recipient == device }) else { return }
        switch entries[index].state {
        case .waiting, .sent: break
        case .accepted, .rejected, .failed: return
        }
        switch receipt {
        case .accepted: entries[index].state = .accepted
        case .rejected(let reason): entries[index].state = .rejected(reason)
        case .ignored: return
        }
        entries[index].envelope = nil
    }

    mutating func removeAll(for device: DeviceID) { entries.removeAll { $0.recipient == device } }

    /// Drops what has run out. Finished texts stay for a day so the user can see how they went.
    mutating func prune(now: Date) {
        entries.removeAll { entry in
            switch entry.state {
            case .waiting: return entry.isText ? now > entry.expiresAt + 86_400 : now > entry.expiresAt
            case .sent: return now > entry.expiresAt + 86_400
            case .accepted, .rejected, .failed: return now > entry.createdAt + 86_400
            }
        }
        let texts = entries.filter(\.isText)
        if texts.count > Self.maximumTexts {
            let gone = Set(texts.filter { $0.state != .waiting }.prefix(texts.count - Self.maximumTexts).map(\.id))
            entries.removeAll { gone.contains($0.id) }
        }
        entries.removeFirst(max(0, entries.count - Self.maximumEntries))
    }
}

/// A lock on a file, which holds between processes and between tasks of one process. It is
/// only ever held for work on this device, never while waiting for the network.
final class DeviceFileLock: @unchecked Sendable {
    private var descriptor: Int32

    private init(_ descriptor: Int32) { self.descriptor = descriptor }
    deinit { release() }

    static func acquire(_ url: URL) async throws -> DeviceFileLock {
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
    /// machine are deleted: two machines must never be the same device.
    func vault() throws -> DeviceVault? {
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
        if let made = vault.host, let host, made != host {
            try erase()
            return nil
        }
        return vault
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
        [Self.seenFile, Self.outboxFile, Self.baseFile].forEach(remove)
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

    /// A log that cannot be read stops everything that depends on it. It never counts as empty.
    func replayLog(now: UInt64) throws -> DeviceReplayLog {
        guard let data = try read(Self.seenFile) else { return DeviceReplayLog(created: now) }
        guard let log = try? DeviceReplayLog(decoding: data) else { throw DeviceStorageError.unavailable }
        return log
    }

    func save(_ log: DeviceReplayLog) throws { try write(log.encoded(), Self.seenFile) }

    /// An outbox that cannot be read is started anew: it holds nothing that is not lost by then.
    func outbox() throws -> DeviceOutbox {
        guard let data = try read(Self.outboxFile) else { return DeviceOutbox() }
        return (try? JSONDecoder().decode(DeviceOutbox.self, from: data)) ?? DeviceOutbox()
    }

    func save(_ outbox: DeviceOutbox) throws { try write(try JSONEncoder().encode(outbox), Self.outboxFile) }

    /// What this device had at its last sync, or nil when it has not joined yet.
    func syncBase() throws -> SettingsSyncBase? { try read(Self.baseFile).flatMap { try? SettingsSyncBase(decoding: $0) } }

    func save(base: SettingsSyncBase?, device: DeviceID) throws {
        guard let base else { return remove(Self.baseFile) }
        try write(try base.encoded(device: device), Self.baseFile)
    }
}
