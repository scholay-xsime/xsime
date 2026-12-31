import CryptoKit
import Foundation

// End-to-end encrypted, signed messages between paired devices: docs/protocols/envelope.md.

/// What a receipt says about a text, or about the news that a device was removed.
enum DeviceReceipt: Equatable, Sendable {
    enum Reason: UInt8, Sendable, Codable {
        case tooLarge = 1, blocked, unsupported, invalid
        /// The recipient lost its record of what it has had, and cannot tell whether this was in it.
        case uncertain
        /// A reason a newer version gives.
        case other = 255
    }

    case accepted
    case rejected(Reason)
    /// A status for later versions. Not acted on.
    case ignored

    init(status: UInt8, reason: UInt8) throws {
        switch (status, reason) {
        case (1, 0): self = .accepted
        case (2, 1...): self = .rejected(.init(rawValue: reason) ?? .other)
        case (1, _), (2, _): throw DeviceProtocolError.badContent
        default: self = .ignored
        }
    }

    var status: UInt8 {
        switch self {
        case .accepted: return 1
        case .rejected: return 2
        case .ignored: return 0
        }
    }

    var reason: UInt8 { if case .rejected(let reason) = self { return reason.rawValue } else { return 0 } }
}

/// The key of the account's synced settings, as one device hands it to another.
struct DeviceSyncKeyGrant: Equatable, Sendable {
    struct Version: Equatable, Sendable {
        var className: String
        var object: String
        var version: UInt64
    }

    var key: SettingsSyncKey
    /// The highest version of each object the sender has seen.
    var versions: [Version]
    /// Devices the sender no longer trusts.
    var removed: [DeviceID]
}

/// The content of an envelope.
enum DeviceMessage: Equatable, Sendable {
    static let maximumTitleBytes = 512
    static let maximumTextBytes = 65_536
    static let maximumGrantVersions = 32
    static let maximumRemovedDevices = 200
    /// Every content is filled up with zeros to a multiple of this, so that its length does not
    /// say what it is or, within one block, how long a text is.
    static let block = 256
    private static let receiptKind: UInt8 = 2

    case text(title: String, text: String)
    case receipt(message: Data, DeviceReceipt)
    case hello
    case deviceRemoved(DeviceID, rotates: Bool)
    case syncKeyRequest(keyID: Data)
    case syncKey(DeviceSyncKeyGrant)
    /// A phone asks a computer for the text on its clipboard: docs/architecture/clipboard-fetch.md.
    /// The request's number is that of its envelope.
    case clipboardRequest(limit: Int)
    case clipboardResponse(request: Data, DeviceClipboardAnswer)

    /// Whether this is the content of a receipt, well formed or not. A receipt is never answered:
    /// two versions that do not understand each other would go on for ever.
    static func isReceipt(_ content: Data) -> Bool { content.first == receiptKind }

    func encoded() throws -> Data {
        var writer = ByteWriter()
        switch self {
        case .text(let title, let text):
            let bytes = Data(text.utf8)
            guard title.utf8.count <= Self.maximumTitleBytes, (1...Self.maximumTextBytes).contains(bytes.count) else { throw DeviceProtocolError.badContent }
            writer.integer(UInt8(1))
            writer.integer(UInt8(0))
            try writer.string(title)
            writer.integer(UInt32(bytes.count))
            writer.raw(bytes)
        case .receipt(let message, let receipt):
            guard message.count == DeviceEnvelope.idLength, receipt != .ignored else { throw DeviceProtocolError.badContent }
            writer.integer(Self.receiptKind)
            writer.raw(message)
            writer.integer(receipt.status)
            writer.integer(receipt.reason)
        case .hello:
            writer.integer(UInt8(3))
        case .deviceRemoved(let device, let rotates):
            writer.integer(UInt8(4))
            writer.raw(device.bytes)
            writer.integer(UInt8(rotates ? 1 : 0))
        case .syncKeyRequest(let keyID):
            guard keyID.count == SettingsSyncKey.idLength else { throw DeviceProtocolError.badContent }
            writer.integer(UInt8(5))
            writer.raw(keyID)
        case .syncKey(let grant):
            guard grant.versions.count <= Self.maximumGrantVersions, grant.removed.count <= Self.maximumRemovedDevices else { throw DeviceProtocolError.badContent }
            writer.integer(UInt8(6))
            writer.integer(grant.key.generation)
            writer.raw(grant.key.secret)
            writer.integer(UInt8(grant.versions.count))
            for version in grant.versions {
                guard SettingsSyncObject.isValid(className: version.className), SettingsSyncObject.isValid(object: version.object) else { throw DeviceProtocolError.badContent }
                try writer.string(version.className)
                try writer.string(version.object)
                writer.integer(version.version)
            }
            writer.integer(UInt8(grant.removed.count))
            grant.removed.forEach { writer.raw($0.bytes) }
        case .clipboardRequest(let limit):
            guard (1...DeviceClipboard.maximumItems).contains(limit) else { throw DeviceProtocolError.badContent }
            writer.integer(UInt8(7))
            writer.integer(UInt8(limit))
        case .clipboardResponse(let request, let answer):
            guard request.count == DeviceEnvelope.idLength else { throw DeviceProtocolError.badContent }
            writer.integer(UInt8(8))
            writer.raw(request)
            try answer.write(to: &writer)
        }
        writer.fill(to: Self.block)
        return writer.data
    }

    /// Reads the content of an authenticated envelope. Every field is checked, and nothing may
    /// follow but the zeros that fill the last block.
    init(decoding data: Data) throws {
        do {
            guard data.count.isMultiple(of: Self.block) else { throw DeviceProtocolError.badContent }
            var reader = ByteReader(data)
            switch try reader.integer(UInt8.self) {
            case 1:
                guard try reader.integer(UInt8.self) == 0 else { throw DeviceProtocolError.unsupportedContent }
                let title = try reader.string()
                let count = try reader.integer(UInt32.self)
                guard title.utf8.count <= Self.maximumTitleBytes, count >= 1, count <= UInt32(Self.maximumTextBytes) else { throw DeviceProtocolError.badContent }
                self = .text(title: title, text: try ByteReader.text(reader.raw(Int(count))))
            case Self.receiptKind:
                let message = try reader.raw(DeviceEnvelope.idLength)
                self = .receipt(message: message, try DeviceReceipt(status: reader.integer(UInt8.self), reason: reader.integer(UInt8.self)))
            case 3:
                self = .hello
            case 4:
                let device = DeviceID(bytes: try reader.raw(DeviceID.length))
                let flag = try reader.integer(UInt8.self)
                guard let device, flag <= 1 else { throw DeviceProtocolError.badContent }
                self = .deviceRemoved(device, rotates: flag == 1)
            case 5:
                self = .syncKeyRequest(keyID: try reader.raw(SettingsSyncKey.idLength))
            case 6:
                let generation = try reader.integer(UInt32.self)
                let key = try SettingsSyncKey(generation: generation, secret: reader.raw(SettingsSyncKey.length))
                var versions: [DeviceSyncKeyGrant.Version] = [], removed: [DeviceID] = []
                let versionCount = try reader.integer(UInt8.self)
                guard versionCount <= Self.maximumGrantVersions else { throw DeviceProtocolError.badContent }
                for _ in 0..<versionCount {
                    let version = DeviceSyncKeyGrant.Version(className: try reader.string(), object: try reader.string(), version: try reader.integer(UInt64.self))
                    guard SettingsSyncObject.isValid(className: version.className), SettingsSyncObject.isValid(object: version.object),
                          version.version <= SettingsSyncObject.maximumVersion
                    else { throw DeviceProtocolError.badContent }
                    versions.append(version)
                }
                let removedCount = try reader.integer(UInt8.self)
                guard removedCount <= Self.maximumRemovedDevices else { throw DeviceProtocolError.badContent }
                for _ in 0..<removedCount {
                    guard let device = DeviceID(bytes: try reader.raw(DeviceID.length)) else { throw DeviceProtocolError.badContent }
                    removed.append(device)
                }
                self = .syncKey(.init(key: key, versions: versions, removed: removed))
            case 7:
                let limit = Int(try reader.integer(UInt8.self))
                guard (1...DeviceClipboard.maximumItems).contains(limit) else { throw DeviceProtocolError.badContent }
                self = .clipboardRequest(limit: limit)
            case 8:
                let request = try reader.raw(DeviceEnvelope.idLength)
                self = .clipboardResponse(request: request, try DeviceClipboardAnswer(reading: &reader))
            default:
                throw DeviceProtocolError.unsupportedContent
            }
            try reader.finish(filledTo: Self.block)
        } catch DeviceProtocolError.malformed {
            throw DeviceProtocolError.badContent
        }
    }
}

/// A sealed envelope. These bytes are what is stored, sent and, when needed, sent again;
/// there is no way back from here to the text or the key.
struct SealedDeviceEnvelope: Equatable, Sendable {
    var id: Data
    var recipient: DeviceID
    var expiresAt: Date
    var bytes: Data
}

/// An envelope whose sender, recipient and time have been checked. Decryption is only
/// possible from here, so nothing unauthenticated ever reaches it.
struct AuthenticDeviceEnvelope: Sendable {
    let id: Data
    let sender: DeviceRecord
    let createdAt: UInt64
    /// When it really expires: never later than seven days after it was made.
    let expiry: UInt64
    fileprivate let version: UInt8
    fileprivate let header: Data
    fileprivate let ephemeralKey: Data
    fileprivate let ciphertext: Data

    /// Whether this version of the app can read it at all.
    var isReadable: Bool { version == DeviceEnvelope.version }

    /// Decrypts and reads the content. The caller must have checked `id` against the replay log.
    func open(as identity: DeviceIdentity) throws -> DeviceMessage { try DeviceMessage(decoding: decrypted(as: identity)) }

    /// The content as it was sealed, for a caller that has to know what it was meant to be even
    /// where it cannot be read.
    func decrypted(as identity: DeviceIdentity) throws -> Data {
        guard isReadable else { throw DeviceProtocolError.unsupportedVersion }
        let shared = try DeviceAgreement.shared(identity.agreement, with: ephemeralKey)
        let key = DeviceEnvelope.key(shared, header: header, recipientKey: identity.agreement.publicKey.rawRepresentation)
        guard let box = try? ChaChaPoly.SealedBox(nonce: DeviceEnvelope.nonce(), ciphertext: ciphertext.dropLast(16), tag: ciphertext.suffix(16)),
              let plaintext = try? ChaChaPoly.open(box, using: key, authenticating: header)
        else { throw DeviceProtocolError.undecryptable }
        return plaintext
    }
}

enum DeviceEnvelope {
    static let version: UInt8 = 1
    static let idLength = 16
    static let headerLength = 100
    static let minimumLength = headerLength + 1 + 16 + 64
    static let maximumLength = 66_560
    /// How long any message is worth delivering. One length for all of them: with two, a clock that
    /// was wrong for a while could make the shorter ones look like replays.
    static let maximumLifetime: TimeInterval = 7 * 86_400
    static let clockTolerance: UInt64 = 600
    private static let marker = Data("XSE".utf8)
    private static let keyInfo = Data("xsime-envelope-v1\0".utf8)
    private static let signaturePrefix = Data("xsime-envelope-sig-v1\0".utf8)

    /// Seals a message for a paired device with a key used for nothing else. Sending the result
    /// again is fine; sealing the message again makes a different envelope.
    static func seal(_ message: DeviceMessage, from identity: DeviceIdentity, to recipient: DeviceRecord, now: Date) throws -> SealedDeviceEnvelope {
        let created = UInt64(max(0, now.timeIntervalSince1970))
        return try seal(plaintext: message.encoded(), from: identity, to: recipient, id: DeviceRandom.bytes(idLength),
                        createdAt: created, expiresAt: created + UInt64(maximumLifetime), ephemeral: .init())
    }

    /// The deterministic part, for the test vectors. An ephemeral key must never be used for
    /// two envelopes: the nonce is fixed.
    static func seal(plaintext: Data, from identity: DeviceIdentity, to recipient: DeviceRecord, id: Data, createdAt: UInt64,
                     expiresAt: UInt64, ephemeral: Curve25519.KeyAgreement.PrivateKey) throws -> SealedDeviceEnvelope {
        var writer = ByteWriter(marker)
        writer.integer(version)
        writer.raw(id)
        writer.raw(identity.id.bytes)
        writer.raw(recipient.id.bytes)
        writer.integer(createdAt)
        writer.integer(expiresAt)
        writer.raw(ephemeral.publicKey.rawRepresentation)
        let header = writer.data
        guard header.count == headerLength else { throw DeviceProtocolError.malformed }
        let shared = try DeviceAgreement.shared(ephemeral, with: recipient.agreementKey)
        let box = try ChaChaPoly.seal(plaintext, using: key(shared, header: header, recipientKey: recipient.agreementKey),
                                      nonce: nonce(), authenticating: header)
        let signed = header + box.ciphertext + box.tag
        let bytes = signed + (try identity.signing.signature(for: signaturePrefix + signed))
        guard bytes.count <= maximumLength else { throw DeviceProtocolError.badContent }
        return SealedDeviceEnvelope(id: id, recipient: recipient.id, expiresAt: Date(timeIntervalSince1970: TimeInterval(expiresAt)), bytes: bytes)
    }

    /// The checks that come before the replay log, in the order the document gives. `sender`
    /// looks a device up in this device's own list of paired devices, never in the service's.
    static func authenticate(_ received: Data, recipient: DeviceID, sender: (DeviceID) -> DeviceRecord?, now: Date) throws -> AuthenticDeviceEnvelope {
        let bytes = Data(received)
        guard (minimumLength...maximumLength).contains(bytes.count), bytes.prefix(3) == marker else { throw DeviceProtocolError.malformed }
        let header = Data(bytes.prefix(headerLength))
        var reader = ByteReader(header)
        _ = try reader.raw(3)
        let version = try reader.integer(UInt8.self)
        let id = try reader.raw(idLength)
        let from = DeviceID(bytes: try reader.raw(DeviceID.length)), to = DeviceID(bytes: try reader.raw(DeviceID.length))
        let createdAt = try reader.integer(UInt64.self), expiresAt = try reader.integer(UInt64.self)
        let ephemeralKey = try reader.raw(32)
        guard to == recipient else { throw DeviceProtocolError.notForMe }
        guard let from, let record = sender(from) else { throw DeviceProtocolError.unknownSender }
        let signed = Data(bytes.prefix(bytes.count - 64))
        guard let key = try? Curve25519.Signing.PublicKey(rawRepresentation: record.signingKey),
              key.isValidSignature(bytes.suffix(64), for: signaturePrefix + signed)
        else { throw DeviceProtocolError.badSignature }

        guard expiresAt > createdAt else { throw DeviceProtocolError.malformed }
        let clock = UInt64(max(0, now.timeIntervalSince1970))
        guard createdAt <= clock + clockTolerance else { throw DeviceProtocolError.fromFuture }
        let expiry = min(expiresAt, createdAt + UInt64(maximumLifetime))
        guard clock <= expiry + clockTolerance else { throw DeviceProtocolError.expired }
        return AuthenticDeviceEnvelope(id: id, sender: record, createdAt: createdAt, expiry: expiry, version: version, header: header,
                                       ephemeralKey: ephemeralKey, ciphertext: Data(signed.dropFirst(headerLength)))
    }

    fileprivate static func nonce() throws -> ChaChaPoly.Nonce { try .init(data: Data(count: 12)) }

    /// Binds the version, the ephemeral key, the recipient's key and both device IDs into the key.
    static func key(_ shared: SharedSecret, header: Data, recipientKey: Data) -> SymmetricKey {
        let header = [UInt8](header)
        var info = keyInfo
        info.append(header[3])
        info.append(contentsOf: header[68..<100])
        info.append(recipientKey)
        info.append(contentsOf: header[20..<52])
        return shared.hkdfDerivedSymmetricKey(using: SHA256.self, salt: Data(), sharedInfo: info, outputByteCount: 32)
    }
}
