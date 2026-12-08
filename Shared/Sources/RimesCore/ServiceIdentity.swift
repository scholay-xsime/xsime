import CryptoKit
import Foundation

/// Device identity and device record, as specified in docs/protocols/identity.md.
/// The encoding must stay byte-identical to the Go reference in server/internal/identity;
/// docs/protocols/vectors/identity-v1.json pins it.
public enum DeviceIdentityError: Error, Equatable {
    case malformed
    case badSignature
}

public struct DeviceRecord: Equatable {
    public static let version: UInt8 = 1
    public static let platforms: Set<String> = ["macos", "ios", "android", "windows", "linux"]
    static let maxNameBytes = 128
    static let maxRelayBytes = 512
    static let maxSeq = UInt64(Int64.max)
    static let signaturePrefix = Data("xsime-device-record-v1".utf8) + [0]
    static let fixedLength = 1 + 32 + 32 + 8
    static let signatureLength = 64

    public var signingPublicKey: Data
    public var agreementPublicKey: Data
    public var seq: UInt64
    public var platform: String
    public var name: String
    public var inboxRelay: String

    public init(signingPublicKey: Data, agreementPublicKey: Data, seq: UInt64, platform: String,
                name: String, inboxRelay: String = "") {
        self.signingPublicKey = signingPublicKey
        self.agreementPublicKey = agreementPublicKey
        self.seq = seq
        self.platform = platform
        self.name = name
        self.inboxRelay = inboxRelay
    }

    public var deviceID: String { DeviceIdentity.deviceID(signingPublicKey: signingPublicKey) }

    func validate() throws {
        guard signingPublicKey.count == 32, agreementPublicKey.count == 32, seq <= Self.maxSeq,
              Self.platforms.contains(platform),
              !name.isEmpty, name.utf8.count <= Self.maxNameBytes,
              !name.unicodeScalars.contains(where: { $0.properties.generalCategory == .control })
        else { throw DeviceIdentityError.malformed }
        if !inboxRelay.isEmpty {
            guard inboxRelay.utf8.count <= Self.maxRelayBytes,
                  let parts = URLComponents(string: inboxRelay),
                  parts.scheme == "https" || parts.scheme == "wss",
                  let host = parts.host, !host.isEmpty, parts.user == nil, parts.password == nil
            else { throw DeviceIdentityError.malformed }
        }
    }

    /// The canonical encoding, without the signature.
    public func encoded() throws -> Data {
        try validate()
        var out = Data([Self.version])
        out.append(signingPublicKey)
        out.append(agreementPublicKey)
        out.append(contentsOf: withUnsafeBytes(of: seq.bigEndian, Array.init))
        for field in [platform, name, inboxRelay] { out.appendLengthPrefixed(field) }
        return out
    }

    /// Decodes a signed record and verifies its self-signature. Rejects unknown versions,
    /// trailing bytes and invalid fields.
    public static func parseSigned(_ data: Data) throws -> DeviceRecord {
        let bytes = [UInt8](data)
        guard bytes.count >= fixedLength + 6 + signatureLength, bytes[0] == version else {
            throw DeviceIdentityError.malformed
        }
        let body = bytes[..<(bytes.count - signatureLength)]
        let signature = Data(bytes[(bytes.count - signatureLength)...])
        var cursor = fixedLength
        func string() throws -> String {
            guard cursor + 2 <= body.count else { throw DeviceIdentityError.malformed }
            let length = Int(body[cursor]) << 8 | Int(body[cursor + 1])
            cursor += 2
            guard cursor + length <= body.count,
                  let value = String(bytes: body[cursor..<(cursor + length)], encoding: .utf8)
            else { throw DeviceIdentityError.malformed }
            cursor += length
            return value
        }
        let seq = body[65..<73].reduce(UInt64(0)) { $0 << 8 | UInt64($1) }
        let platform = try string(), name = try string(), relay = try string()
        guard cursor == body.count else { throw DeviceIdentityError.malformed }
        let record = DeviceRecord(signingPublicKey: Data(body[1..<33]), agreementPublicKey: Data(body[33..<65]),
                                  seq: seq, platform: platform, name: name, inboxRelay: relay)
        try record.validate()
        guard let key = try? Curve25519.Signing.PublicKey(rawRepresentation: record.signingPublicKey),
              key.isValidSignature(signature, for: signaturePrefix + Data(body))
        else { throw DeviceIdentityError.badSignature }
        return record
    }
}

public enum DeviceIdentity {
    static let loginPrefix = Data("xsime-login-v1".utf8) + [0]

    /// First 16 bytes of SHA-256(signing public key), lowercase unpadded base32.
    public static func deviceID(signingPublicKey: Data) -> String {
        base32(Data(SHA256.hash(data: signingPublicKey).prefix(16)))
    }

    /// What a device signs to bind itself to an account on one server.
    public static func loginMessage(origin: String, email: String, challenge: Data) -> Data {
        var out = loginPrefix
        out.appendLengthPrefixed(origin)
        out.appendLengthPrefixed(email)
        out.append(challenge)
        return out
    }

    static func base32(_ data: Data) -> String {
        let alphabet = Array("abcdefghijklmnopqrstuvwxyz234567")
        var out = "", buffer = 0, bits = 0
        for byte in data {
            buffer = buffer << 8 | Int(byte)
            bits += 8
            while bits >= 5 {
                bits -= 5
                out.append(alphabet[(buffer >> bits) & 31])
            }
        }
        if bits > 0 { out.append(alphabet[(buffer << (5 - bits)) & 31]) }
        return out
    }
}

/// A device's two long-term private keys. They never leave the device.
public struct DeviceKeys {
    public let signing: Curve25519.Signing.PrivateKey
    public let agreement: Curve25519.KeyAgreement.PrivateKey

    public init() {
        signing = Curve25519.Signing.PrivateKey()
        agreement = Curve25519.KeyAgreement.PrivateKey()
    }

    /// Restores keys from `serialized` (signing seed followed by agreement key, 64 bytes).
    public init(serialized: Data) throws {
        guard serialized.count == 64 else { throw DeviceIdentityError.malformed }
        let bytes = [UInt8](serialized)
        signing = try Curve25519.Signing.PrivateKey(rawRepresentation: Data(bytes[..<32]))
        agreement = try Curve25519.KeyAgreement.PrivateKey(rawRepresentation: Data(bytes[32...]))
    }

    public var serialized: Data { signing.rawRepresentation + agreement.rawRepresentation }
    public var deviceID: String { DeviceIdentity.deviceID(signingPublicKey: signing.publicKey.rawRepresentation) }

    public func record(seq: UInt64, platform: String, name: String, inboxRelay: String = "") -> DeviceRecord {
        DeviceRecord(signingPublicKey: signing.publicKey.rawRepresentation,
                     agreementPublicKey: agreement.publicKey.rawRepresentation,
                     seq: seq, platform: platform, name: name, inboxRelay: inboxRelay)
    }

    /// Canonical encoding followed by the signature.
    public func sign(_ record: DeviceRecord) throws -> Data {
        guard record.signingPublicKey == signing.publicKey.rawRepresentation else { throw DeviceIdentityError.malformed }
        let body = try record.encoded()
        return body + (try signing.signature(for: DeviceRecord.signaturePrefix + body))
    }

    public func loginSignature(origin: String, email: String, challenge: Data) throws -> Data {
        try signing.signature(for: DeviceIdentity.loginMessage(origin: origin, email: email, challenge: challenge))
    }
}

extension Data {
    fileprivate mutating func appendLengthPrefixed(_ string: String) {
        let utf8 = Array(string.utf8)
        append(UInt8(utf8.count >> 8))
        append(UInt8(utf8.count & 0xff))
        append(contentsOf: utf8)
    }

    /// Unpadded base64url, the encoding the service API uses for binary fields.
    public var base64URL: String {
        base64EncodedString().replacingOccurrences(of: "+", with: "-")
            .replacingOccurrences(of: "/", with: "_").replacingOccurrences(of: "=", with: "")
    }

    public init?(base64URL string: String) {
        var s = string.replacingOccurrences(of: "-", with: "+").replacingOccurrences(of: "_", with: "/")
        while s.count % 4 != 0 { s.append("=") }
        self.init(base64Encoded: s)
    }
}
