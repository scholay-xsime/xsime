import CryptoKit
import Foundation

// Device keys and records: docs/protocols/identity.md.

/// Why a device message, code or synced object was refused. The names are the ones the
/// protocol documents and test vectors use. They carry no content, keys or identifiers.
public enum DeviceProtocolError: String, Error, Equatable, Sendable {
    case malformed
    case unsupportedVersion = "unsupported_version"
    case badSignature = "bad_signature"
    case badKey = "bad_key"
    case badContent = "bad_content"
    case undecryptable
    // Envelopes
    case notForMe = "not_for_me"
    case unknownSender = "unknown_sender"
    case fromFuture = "from_future"
    case expired
    case replayed
    case unsupportedContent = "unsupported_content"
    // Pairing
    case wrongSession = "wrong_session"
    case wrongDevice = "wrong_device"
    case badMAC = "bad_mac"
    case badRecord = "bad_record"
    // Settings sync
    case unknownKey = "unknown_key"
    case rolledBack = "rolled_back"
    case inconsistent
}

/// Builds the fixed layouts of the device protocols: big-endian integers, and strings with a
/// two-byte length.
struct ByteWriter {
    private(set) var data: Data

    init(_ start: Data = Data()) { data = start }

    mutating func raw(_ bytes: Data) { data.append(bytes) }

    mutating func integer<T: FixedWidthInteger & UnsignedInteger>(_ value: T) {
        withUnsafeBytes(of: value.bigEndian) { data.append(contentsOf: $0) }
    }

    mutating func string(_ text: String) throws {
        let bytes = Data(text.utf8)
        guard let count = UInt16(exactly: bytes.count) else { throw DeviceProtocolError.malformed }
        integer(count)
        data.append(bytes)
    }

    /// Adds zeros up to a multiple of `block`.
    mutating func fill(to block: Int) { data.append(Data(count: (block - data.count % block) % block)) }
}

/// Reads the same layouts strictly: a short read, invalid UTF-8 or a byte left over is an error.
struct ByteReader {
    private let bytes: [UInt8]
    private var offset = 0

    init(_ data: Data) { bytes = [UInt8](data) }

    var remaining: Int { bytes.count - offset }

    mutating func raw(_ count: Int) throws -> Data {
        guard count >= 0, count <= remaining else { throw DeviceProtocolError.malformed }
        defer { offset += count }
        return Data(bytes[offset..<(offset + count)])
    }

    mutating func integer<T: FixedWidthInteger & UnsignedInteger>(_ type: T.Type) throws -> T {
        try raw(MemoryLayout<T>.size).reduce(T.zero) { ($0 << 8) | T($1) }
    }

    mutating func string() throws -> String {
        try Self.text(raw(Int(integer(UInt16.self))))
    }

    func finish() throws {
        guard remaining == 0 else { throw DeviceProtocolError.malformed }
    }

    /// What is left has to be the zeros `ByteWriter.fill` adds: no more of them than needed.
    func finish(filledTo block: Int) throws {
        guard remaining < block, bytes[offset...].allSatisfy({ $0 == 0 }) else { throw DeviceProtocolError.malformed }
    }

    /// Decoding repairs invalid UTF-8, so anything that does not come back as the same bytes was invalid.
    static func text(_ data: Data) throws -> String {
        let text = String(decoding: data, as: UTF8.self)
        guard Data(text.utf8) == data else { throw DeviceProtocolError.malformed }
        return text
    }
}

/// Base64url without padding, in exactly one spelling per value.
enum DeviceBase64 {
    static func encode(_ data: Data) -> String {
        data.base64EncodedString().replacingOccurrences(of: "+", with: "-")
            .replacingOccurrences(of: "/", with: "_").replacingOccurrences(of: "=", with: "")
    }

    static func decode(_ text: String) -> Data? {
        let allowed = text.utf8.allSatisfy { byte in
            switch byte {
            case UInt8(ascii: "A")...UInt8(ascii: "Z"), UInt8(ascii: "a")...UInt8(ascii: "z"),
                 UInt8(ascii: "0")...UInt8(ascii: "9"), UInt8(ascii: "-"), UInt8(ascii: "_"): return true
            default: return false
            }
        }
        guard allowed else { return nil }
        var standard = text.replacingOccurrences(of: "-", with: "+").replacingOccurrences(of: "_", with: "/")
        standard += String(repeating: "=", count: (4 - standard.utf8.count % 4) % 4)
        // Unused trailing bits must be zero: only the spelling this encoder writes is accepted.
        guard let data = Data(base64Encoded: standard), encode(data) == text else { return nil }
        return data
    }
}

/// Which device: the first 16 bytes of SHA-256 over its signing key. Printing one shows only
/// its first characters, so a whole identifier does not end up in a log by accident.
public struct DeviceID: Hashable, Sendable, Codable, CustomStringConvertible, CustomDebugStringConvertible, CustomReflectable {
    static let length = 16
    private static let alphabet = Array("abcdefghijklmnopqrstuvwxyz234567".utf8)

    let bytes: Data

    init?(bytes: Data) {
        guard bytes.count == Self.length else { return nil }
        self.bytes = Data(bytes)
    }

    init(signingKey: Data) {
        bytes = Data(SHA256.hash(data: signingKey).prefix(Self.length))
    }

    /// The 26-character form used outside binary messages: lowercase base32 without padding.
    public init?(text: String) {
        guard text.utf8.count == 26 else { return nil }
        var out = Data(), buffer: UInt32 = 0, bits = 0
        for character in text.utf8 {
            guard let value = Self.alphabet.firstIndex(of: character) else { return nil }
            buffer = (buffer << 5) | UInt32(value)
            bits += 5
            if bits >= 8 {
                bits -= 8
                out.append(UInt8((buffer >> UInt32(bits)) & 0xFF))
            }
        }
        // 26 characters hold two bits more than the 16 bytes; they must be zero.
        guard buffer & ((1 << UInt32(bits)) - 1) == 0 else { return nil }
        self.init(bytes: out)
    }

    public var text: String {
        var out: [UInt8] = [], buffer: UInt32 = 0, bits = 0
        for byte in bytes {
            buffer = (buffer << 8) | UInt32(byte)
            bits += 8
            while bits >= 5 {
                bits -= 5
                out.append(Self.alphabet[Int((buffer >> UInt32(bits)) & 31)])
            }
        }
        if bits > 0 { out.append(Self.alphabet[Int((buffer << UInt32(5 - bits)) & 31)]) }
        return String(decoding: out, as: UTF8.self)
    }

    public var description: String { text.prefix(4) + "…" }
    public var debugDescription: String { description }
    public var customMirror: Mirror { Mirror(self, children: [:]) }

    public init(from decoder: Decoder) throws {
        let container = try decoder.singleValueContainer()
        guard let id = DeviceID(text: try container.decode(String.self)) else {
            throw DecodingError.dataCorruptedError(in: container, debugDescription: "not a device ID")
        }
        self = id
    }

    public func encode(to encoder: Encoder) throws {
        var container = encoder.singleValueContainer()
        try container.encode(text)
    }
}

public enum DevicePlatform: String, Codable, CaseIterable, Sendable {
    case macos, ios, android, windows, linux

    public var isComputer: Bool { self == .macos || self == .windows || self == .linux }
}

/// A device's signed description of itself. One exists only after its signature was checked,
/// or because this device signed it.
struct DeviceRecord: Equatable, Sendable {
    static let maximumLength = 900
    private static let signaturePrefix = Data("xsime-device-record-v1\0".utf8)

    let signingKey: Data
    let agreementKey: Data
    let sequence: UInt64
    let platform: DevicePlatform
    let name: String
    let inboxRelay: String
    /// The record as signed: what is stored and sent.
    let signed: Data

    var id: DeviceID { DeviceID(signingKey: signingKey) }

    /// Reads a signed record. Unknown versions, trailing bytes and fields outside the
    /// document's limits are refused, then the signature is checked over the bytes as received.
    init(signed: Data) throws {
        let signed = Data(signed)
        guard signed.count <= Self.maximumLength, signed.count > 64 else { throw DeviceProtocolError.malformed }
        let body = Data(signed.prefix(signed.count - 64))
        var reader = ByteReader(body)
        guard try reader.integer(UInt8.self) == 1 else { throw DeviceProtocolError.unsupportedVersion }
        signingKey = try reader.raw(32)
        agreementKey = try reader.raw(32)
        sequence = try reader.integer(UInt64.self)
        guard let platform = DevicePlatform(rawValue: try reader.string()) else { throw DeviceProtocolError.malformed }
        self.platform = platform
        name = try reader.string()
        inboxRelay = try reader.string()
        try reader.finish()
        self.signed = signed
        guard sequence <= UInt64(Int64.max), Self.isValid(name: name), Self.isValid(relay: inboxRelay) else { throw DeviceProtocolError.malformed }
        guard let key = try? Curve25519.Signing.PublicKey(rawRepresentation: signingKey),
              key.isValidSignature(signed.suffix(64), for: Self.signaturePrefix + body)
        else { throw DeviceProtocolError.badSignature }
    }

    /// Signs a record for this device.
    init(identity: DeviceIdentity, platform: DevicePlatform, name: String, sequence: UInt64) throws {
        var writer = ByteWriter()
        writer.integer(UInt8(1))
        writer.raw(identity.signing.publicKey.rawRepresentation)
        writer.raw(identity.agreement.publicKey.rawRepresentation)
        writer.integer(sequence)
        try writer.string(platform.rawValue)
        try writer.string(name)
        try writer.string("")
        let signature = try identity.signing.signature(for: Self.signaturePrefix + writer.data)
        try self.init(signed: writer.data + signature)
    }

    static func isValid(name: String) -> Bool {
        (1...128).contains(name.utf8.count) && !name.unicodeScalars.contains { $0.properties.generalCategory == .control }
    }

    private static func isValid(relay: String) -> Bool {
        if relay.isEmpty { return true }
        guard relay.utf8.count <= 512, let parts = URLComponents(string: relay) else { return false }
        return ["https", "wss"].contains(parts.scheme) && parts.host?.isEmpty == false && parts.user == nil && parts.password == nil
    }

    /// Whether this record may replace one stored for the same device: keys never change, and
    /// an older record never comes back.
    func canReplace(_ stored: DeviceRecord) -> Bool {
        signingKey == stored.signingKey && agreementKey == stored.agreementKey && sequence >= stored.sequence
    }

    /// The name as it may be shown. The other device wrote it, so nothing in it may rearrange
    /// the sentence around it.
    var shownName: String { Self.displayName(name, fallback: platform.rawValue) }

    /// Fits a name into a record and a sentence: no control characters, line breaks or marks
    /// that change the direction of text, and at most 128 bytes.
    static func displayName(_ name: String, fallback: String) -> String {
        let clean = String(String.UnicodeScalarView(name.unicodeScalars.filter { scalar in
            switch scalar.value {
            case 0x061C, 0x200E, 0x200F, 0x2028...0x202E, 0x2066...0x2069: return false
            default: return scalar.properties.generalCategory != .control
            }
        })).trimmingCharacters(in: .whitespacesAndNewlines)
        let short = clean.prefix(utf8Bytes: 128)
        return short.isEmpty ? fallback : short
    }
}

extension String {
    /// The longest start of the text that fits in this many UTF-8 bytes, cut between characters.
    func prefix(utf8Bytes limit: Int) -> String {
        guard utf8.count > limit else { return self }
        var used = 0
        return String(prefix { character in
            used += character.utf8.count
            return used <= limit
        })
    }
}

/// This device's two long-term keys. The private halves leave memory only for the keychain.
struct DeviceIdentity: Sendable {
    let signing: Curve25519.Signing.PrivateKey
    let agreement: Curve25519.KeyAgreement.PrivateKey

    /// New keys, which makes this a new device.
    init() {
        signing = .init()
        agreement = .init()
    }

    init(signingSeed: Data, agreementSeed: Data) throws {
        signing = try .init(rawRepresentation: signingSeed)
        agreement = try .init(rawRepresentation: agreementSeed)
    }

    var id: DeviceID { DeviceID(signingKey: signing.publicKey.rawRepresentation) }
}

enum DeviceAgreement {
    /// X25519 with the all-zero result refused. A low-order public key gives that result for
    /// every private key, so a key derived from it would be known to everyone.
    static func shared(_ key: Curve25519.KeyAgreement.PrivateKey, with publicKey: Data) throws -> SharedSecret {
        guard let other = try? Curve25519.KeyAgreement.PublicKey(rawRepresentation: publicKey),
              let secret = try? key.sharedSecretFromKeyAgreement(with: other),
              secret.withUnsafeBytes({ $0.reduce(UInt8(0), |) }) != 0
        else { throw DeviceProtocolError.badKey }
        return secret
    }

    /// Checks a key before it is stored: one low-order test is enough for all later uses.
    static func check(_ publicKey: Data) throws {
        _ = try shared(.init(), with: publicKey)
    }
}

enum DeviceRandom {
    static func bytes(_ count: Int) -> Data {
        var generator = SystemRandomNumberGenerator()
        return Data((0..<count).map { _ in UInt8.random(in: .min ... .max, using: &generator) })
    }
}
