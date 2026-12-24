import CryptoKit
import Foundation

// Encrypted settings shared by an account's paired devices: docs/protocols/settings-sync.md.

/// A setting's value, in the terms both platforms share.
public enum SyncedSettingValue: Equatable, Sendable {
    /// Nothing chosen: the scheme's or the app's own default applies.
    case standard
    case flag(Bool)
    case text(String)
}

/// The settings that sync, by the names both platforms use for them.
public enum SyncedSettings {
    /// One line of the list a person sees before turning sync on.
    public struct Group: Identifiable, Equatable, Sendable {
        public let id: String
        public let names: [String]
        let zh: String, en: String
        let zhDetail: String, enDetail: String

        public func title(chinese: Bool) -> String { chinese ? zh : en }
        public func detail(chinese: Bool) -> String { chinese ? zhDetail : enDetail }
    }

    /// Scheme names here belong to no platform: macOS calls the first one `wubi86`, iOS `rimes_wubi`.
    public static let wubiSchemes = ["wubi86", "lingxi_wubi"]
    public static let wubiOptions = ["rimes_wubi_manual_commit", "rimes_wubi_fifth_code", "full_shape", "extended_charset", "ascii_punct"]
    /// The two languages of live translation as one value, `source>target`, so that two
    /// devices changing one each can never add up to the same language twice.
    public static let translationLanguages = "translation/languages"
    public static let speakTranslation = "translation/speak"

    public static func habit(scheme: String, option: String) -> String { "habit/\(scheme)/\(option)" }

    public static let groups: [Group] = [
        Group(id: "habits", names: wubiSchemes.flatMap { scheme in wubiOptions.map { habit(scheme: scheme, option: $0) } },
              zh: "五笔输入习惯", en: "Wubi preferences",
              zhDetail: "五笔 86 和犀术五笔各 5 项：四码唯一上屏、第五码顶字、全角或半角、常用或增广字集、中英标点",
              enDetail: "Five for Wubi 86 and five for XSIME Wubi: commit at four codes, commit on the fifth, character width, character set, punctuation"),
        Group(id: "translation", names: [translationLanguages], zh: "实时翻译的语言", en: "Live translation languages",
              zhDetail: "源语言和目标语言", enDetail: "Source and target language"),
        Group(id: "speech", names: [speakTranslation], zh: "朗读译文", en: "Read translations aloud",
              zhDetail: "发送译文时是否朗读", enDetail: "Whether a translation is read aloud when it is sent"),
    ]

    public static let names = Set(groups.flatMap(\.names))

    /// What the app's own settings are when nobody has chosen anything. The same on all
    /// platforms. Input preferences have none: there `.standard` leaves it to the scheme.
    static let defaults: [String: SyncedSettingValue] = [translationLanguages: languages(source: "zh-Hans", target: "en"), speakTranslation: .flag(false)]

    /// A device that never chose anything must not look like one that chose the default.
    static func withoutDefaults(_ values: [String: SyncedSettingValue]) -> [String: SyncedSettingValue] {
        var result = values.filter { names.contains($0.key) }
        for (name, value) in result where defaults[name] == value { result[name] = .standard }
        return result
    }

    static func withDefaults(_ values: [String: SyncedSettingValue]) -> [String: SyncedSettingValue] {
        var result = values
        for (name, value) in result where value == .standard { result[name] = defaults[name] ?? .standard }
        return result
    }

    public static func languages(source: String, target: String) -> SyncedSettingValue { .text(source + ">" + target) }

    /// Reads a language pair. Anything that is not two different, plain language codes is refused.
    public static func languages(_ value: SyncedSettingValue) -> (source: String, target: String)? {
        guard case .text(let text) = value else { return nil }
        let parts = text.split(separator: ">", omittingEmptySubsequences: false).map(String.init)
        guard parts.count == 2, parts[0] != parts[1], parts.allSatisfy(isLanguageCode) else { return nil }
        return (parts[0], parts[1])
    }

    private static func isLanguageCode(_ code: String) -> Bool {
        (2...35).contains(code.utf8.count) && code.utf8.allSatisfy { byte in
            switch byte {
            case UInt8(ascii: "a")...UInt8(ascii: "z"), UInt8(ascii: "A")...UInt8(ascii: "Z"),
                 UInt8(ascii: "0")...UInt8(ascii: "9"), UInt8(ascii: "-"): return true
            default: return false
            }
        }
    }

    /// Whether a value another device wrote may be applied here.
    static func accepts(_ value: SyncedSettingValue, for name: String) -> Bool {
        guard names.contains(name) else { return false }
        switch value {
        case .standard: return true
        case .flag: return name != translationLanguages
        case .text: return name == translationLanguages && languages(value) != nil
        }
    }
}

/// Where a platform keeps the settings that sync. Implemented by each app.
public protocol SyncedSettingsSource: Sendable {
    /// The current value of every setting in `SyncedSettings.names` this device has.
    /// `.standard` is only for input preferences: the scheme decides.
    func values() async throws -> [String: SyncedSettingValue]
    /// Applies values that came from another device. Called only with names from `values()`
    /// and values that passed `SyncedSettings`' own checks. When it throws, it is called once
    /// more with the values from before.
    func apply(_ values: [String: SyncedSettingValue]) async throws
}

/// The account data key: 32 random bytes only the user's own devices hold, and which turn of the key it is.
struct SettingsSyncKey: Equatable, Sendable, Codable {
    static let length = 32
    static let idLength = 16
    /// The turns there are, so that counting on never runs over.
    static let generations: ClosedRange<UInt32> = 1...UInt32(Int32.max)

    let generation: UInt32
    let secret: Data

    init(generation: UInt32, secret: Data = DeviceRandom.bytes(SettingsSyncKey.length)) throws {
        guard Self.generations.contains(generation), secret.count == Self.length else { throw DeviceProtocolError.badContent }
        self.generation = generation
        self.secret = secret
    }

    /// Names the key without giving it away.
    var id: Data { derive("xsime-sync-key-id-v1\0", Self.idLength).withUnsafeBytes { Data($0) } }

    func classKey(_ name: String) -> SymmetricKey { derive("xsime-sync-class-v1\0" + name, 32) }

    private func derive(_ info: String, _ count: Int) -> SymmetricKey {
        HKDF<SHA256>.deriveKey(inputKeyMaterial: SymmetricKey(data: secret), salt: Data(), info: Data(info.utf8), outputByteCount: count)
    }
}

/// The encrypted form of one object at the service.
enum SettingsSyncObject {
    static let settingsClass = "settings"
    static let settingsObject = "shared"
    static let maximumVersion = UInt64(Int64.max)
    static let headLength = 24
    static let maximumLength = headLength + 12 + SettingsSyncDocument.maximumLength + 16
    private static let marker = Data("XSS".utf8)

    /// What an object says about itself before it is decrypted. Not to be believed until then.
    struct Head: Equatable, Sendable {
        var generation: UInt32
        var keyID: Data
    }

    static func isValid(className: String) -> Bool { isValid(className, maximum: 32) }
    static func isValid(object: String) -> Bool { isValid(object, maximum: 64) }

    private static func isValid(_ name: String, maximum: Int) -> Bool {
        (1...maximum).contains(name.utf8.count) && name.utf8.allSatisfy { byte in
            switch byte {
            case UInt8(ascii: "a")...UInt8(ascii: "z"), UInt8(ascii: "0")...UInt8(ascii: "9"), UInt8(ascii: "-"): return true
            default: return false
            }
        }
    }

    static func head(of data: Data) throws -> Head {
        guard (headLength + 12 + 16...maximumLength).contains(data.count), data.prefix(3) == marker else { throw DeviceProtocolError.malformed }
        var reader = ByteReader(data)
        _ = try reader.raw(3)
        guard try reader.integer(UInt8.self) == 1 else { throw DeviceProtocolError.unsupportedVersion }
        let head = Head(generation: try reader.integer(UInt32.self), keyID: try reader.raw(SettingsSyncKey.idLength))
        guard SettingsSyncKey.generations.contains(head.generation) else { throw DeviceProtocolError.malformed }
        return head
    }

    /// Ties the ciphertext to its key, its place and its version number, so the service can
    /// neither move an object nor pass an old one off as new.
    private static func associated(_ head: Data, className: String, object: String, version: UInt64) throws -> Data {
        var writer = ByteWriter(Data("xsime-sync-object-v1\0".utf8))
        writer.raw(head)
        try writer.string(className)
        try writer.string(object)
        writer.integer(version)
        return writer.data
    }

    /// `nonce` is given only by the test vectors; every other object gets a fresh random one.
    static func seal(_ plaintext: Data, key: SettingsSyncKey, className: String = settingsClass, object: String = settingsObject,
                     version: UInt64, nonce: ChaChaPoly.Nonce = .init()) throws -> Data {
        guard isValid(className: className), isValid(object: object), version <= maximumVersion else { throw DeviceProtocolError.malformed }
        var writer = ByteWriter(marker)
        writer.integer(UInt8(1))
        writer.integer(key.generation)
        writer.raw(key.id)
        let head = writer.data
        let box = try ChaChaPoly.seal(plaintext, using: key.classKey(className), nonce: nonce,
                                      authenticating: associated(head, className: className, object: object, version: version))
        return head + Data(nonce) + box.ciphertext + box.tag
    }

    static func open(_ received: Data, key: SettingsSyncKey, className: String = settingsClass, object: String = settingsObject,
                     version: UInt64) throws -> Data {
        let data = Data(received)
        guard version <= maximumVersion else { throw DeviceProtocolError.malformed }
        guard try head(of: data).keyID == key.id else { throw DeviceProtocolError.unknownKey }
        let head = Data(data.prefix(headLength)), body = Data(data.dropFirst(headLength + 12))
        guard let nonce = try? ChaChaPoly.Nonce(data: data.dropFirst(headLength).prefix(12)),
              let box = try? ChaChaPoly.SealedBox(nonce: nonce, ciphertext: body.dropLast(16), tag: body.suffix(16)),
              let plaintext = try? ChaChaPoly.open(box, using: key.classKey(className),
                                                   authenticating: associated(head, className: className, object: object, version: version))
        else { throw DeviceProtocolError.undecryptable }
        return plaintext
    }
}

/// One setting as it is synced: what it is, and which device chose it when.
struct SettingsSyncItem: Equatable, Sendable {
    static let maximumNameBytes = 200
    static let maximumTextBytes = 4_096
    /// The end of the year 9999, in milliseconds.
    static let maximumTime: UInt64 = 253_402_300_799_999

    let name: String
    let modifiedAt: UInt64
    let device: DeviceID
    let type: UInt8
    let value: Data

    init(name: String, modifiedAt: UInt64, device: DeviceID, type: UInt8, value: Data) throws {
        guard (1...Self.maximumNameBytes).contains(name.utf8.count), modifiedAt <= Self.maximumTime else { throw DeviceProtocolError.badContent }
        switch type {
        case 0: guard value.isEmpty else { throw DeviceProtocolError.badContent }
        case 1: guard value == Data([0]) || value == Data([1]) else { throw DeviceProtocolError.badContent }
        case 2: guard value.count <= Self.maximumTextBytes, (try? ByteReader.text(value)) != nil else { throw DeviceProtocolError.badContent }
        default: break
        }
        self.name = name
        self.modifiedAt = modifiedAt
        self.device = device
        self.type = type
        self.value = value
    }

    init(name: String, value: SyncedSettingValue, modifiedAt: UInt64, device: DeviceID) throws {
        switch value {
        case .standard: try self.init(name: name, modifiedAt: modifiedAt, device: device, type: 0, value: Data())
        case .flag(let flag): try self.init(name: name, modifiedAt: modifiedAt, device: device, type: 1, value: Data([flag ? 1 : 0]))
        case .text(let text): try self.init(name: name, modifiedAt: modifiedAt, device: device, type: 2, value: Data(text.utf8))
        }
    }

    /// Nil for a kind of value this version does not know: it is kept and passed on, not applied.
    var setting: SyncedSettingValue? {
        switch type {
        case 0: return .standard
        case 1: return .flag(value == Data([1]))
        case 2: return .text(String(decoding: value, as: UTF8.self))
        default: return nil
        }
    }

    /// The order that decides between two changes of one setting. It never calls different
    /// items equal, so every device picks the same one.
    func wins(over other: SettingsSyncItem) -> Bool {
        if modifiedAt != other.modifiedAt { return modifiedAt > other.modifiedAt }
        if device != other.device { return other.device.bytes.lexicographicallyPrecedes(device.bytes) }
        if type != other.type { return type > other.type }
        return other.value.lexicographicallyPrecedes(value)
    }
}

/// All synced settings: the content of the one object they share. It has a single encoding.
struct SettingsSyncDocument: Equatable, Sendable {
    static let maximumItems = 1_000
    static let maximumLength = 98_304

    /// By name, in byte order.
    private(set) var items: [SettingsSyncItem]

    init() { items = [] }

    init(_ items: [SettingsSyncItem]) throws {
        self.items = items.sorted { Self.precedes($0.name, $1.name) }
        guard Self.isOrdered(self.items) else { throw DeviceProtocolError.badContent }
    }

    init(decoding data: Data) throws {
        do {
            guard data.count <= Self.maximumLength else { throw DeviceProtocolError.badContent }
            var reader = ByteReader(data)
            guard try reader.integer(UInt8.self) == 1 else { throw DeviceProtocolError.unsupportedVersion }
            let count = Int(try reader.integer(UInt16.self))
            guard count <= Self.maximumItems else { throw DeviceProtocolError.badContent }
            items = try (0..<count).map { _ in
                let name = try reader.string(), modifiedAt = try reader.integer(UInt64.self)
                guard let device = DeviceID(bytes: try reader.raw(DeviceID.length)) else { throw DeviceProtocolError.badContent }
                let type = try reader.integer(UInt8.self)
                return try SettingsSyncItem(name: name, modifiedAt: modifiedAt, device: device, type: type,
                                            value: reader.raw(Int(reader.integer(UInt32.self))))
            }
            try reader.finish()
            guard Self.isOrdered(items) else { throw DeviceProtocolError.badContent }
        } catch DeviceProtocolError.malformed {
            throw DeviceProtocolError.badContent
        }
    }

    func encoded() throws -> Data {
        guard items.count <= Self.maximumItems else { throw DeviceProtocolError.badContent }
        var writer = ByteWriter(Data([1]))
        writer.integer(UInt16(items.count))
        for item in items {
            try writer.string(item.name)
            writer.integer(item.modifiedAt)
            writer.raw(item.device.bytes)
            writer.integer(item.type)
            writer.integer(UInt32(item.value.count))
            writer.raw(item.value)
        }
        guard writer.data.count <= Self.maximumLength else { throw DeviceProtocolError.badContent }
        return writer.data
    }

    subscript(name: String) -> SettingsSyncItem? { items.first { $0.name == name } }

    mutating func set(_ item: SettingsSyncItem) {
        items.removeAll { $0.name == item.name }
        let index = items.firstIndex { Self.precedes(item.name, $0.name) } ?? items.endIndex
        items.insert(item, at: index)
    }

    /// The later change of each setting. The result does not depend on the order or number of merges.
    func merged(with other: SettingsSyncDocument) -> SettingsSyncDocument {
        var result = self
        for item in other.items where result[item.name].map({ item.wins(over: $0) }) ?? true { result.set(item) }
        return result
    }

    /// Notes what the person changed on this device since `self` was written. The new time is
    /// always later than the one it replaces, so a device whose clock runs ahead cannot keep
    /// its choice in place against someone who has seen it.
    func recording(_ values: [String: SyncedSettingValue], device: DeviceID, now: UInt64) throws -> SettingsSyncDocument {
        var result = self
        for (name, value) in values {
            let known = self[name]
            if known?.setting == value || (known == nil && value == .standard) { continue }
            let time = min(max(now, (known?.modifiedAt).map { $0 + 1 } ?? 0), SettingsSyncItem.maximumTime)
            result.set(try .init(name: name, value: value, modifiedAt: time, device: device))
        }
        return result
    }

    /// Joining settings that already exist: what is there stays, and this device only adds
    /// settings nobody has set yet.
    func joined(by values: [String: SyncedSettingValue], device: DeviceID, now: UInt64) throws -> SettingsSyncDocument {
        try recording(values.filter { self[$0.key] == nil }, device: device, now: now)
    }

    private static func precedes(_ a: String, _ b: String) -> Bool { a.utf8.lexicographicallyPrecedes(b.utf8) }

    private static func isOrdered(_ items: [SettingsSyncItem]) -> Bool {
        zip(items, items.dropFirst()).allSatisfy { precedes($0.name, $1.name) }
    }
}

/// The newest state of the object this device has accepted.
struct SettingsSyncMark: Equatable, Sendable, Codable {
    var generation: UInt32
    var version: UInt64
    /// SHA-256 of the object. Absent when another device told us the version and we have not seen it.
    var digest: Data?

    init(generation: UInt32, version: UInt64, digest: Data?) {
        self.generation = generation
        self.version = version
        self.digest = digest
    }

    init(object: Data, generation: UInt32, version: UInt64) {
        self.init(generation: generation, version: version, digest: Data(SHA256.hash(data: object)))
    }

    /// The newer of two. What has been seen counts more than what was told.
    func raised(to next: SettingsSyncMark) -> SettingsSyncMark {
        if (generation, version) == (next.generation, next.version) { return next.digest == nil ? self : next }
        return (generation, version) < (next.generation, next.version) ? next : self
    }

    /// Refuses an object older than this one, or another object with the same number.
    func check(_ next: SettingsSyncMark) throws {
        if (next.generation, next.version) < (generation, version) { throw DeviceProtocolError.rolledBack }
        if next.generation == generation, next.version == version, let digest, digest != next.digest { throw DeviceProtocolError.inconsistent }
    }
}
