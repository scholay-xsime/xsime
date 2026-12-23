import CryptoKit
import Foundation

// The one-time check that makes two devices trust each other: docs/protocols/pairing.md.

/// The one-time code a computer shows and a phone scans.
struct PairingCode: Equatable, Sendable {
    static let prefix = "XSIME-PAIR:"
    static let secretLength = 32
    static let lifetime: TimeInterval = 300

    let secret: Data
    let computer: DeviceID

    init(computer: DeviceID, secret: Data = DeviceRandom.bytes(PairingCode.secretLength)) {
        self.computer = computer
        self.secret = secret
    }

    init(scanned text: String) throws {
        guard text.hasPrefix(Self.prefix), let raw = DeviceBase64.decode(String(text.dropFirst(Self.prefix.count))),
              raw.count == 1 + Self.secretLength + DeviceID.length
        else { throw DeviceProtocolError.malformed }
        var reader = ByteReader(raw)
        guard try reader.integer(UInt8.self) == 1 else { throw DeviceProtocolError.unsupportedVersion }
        secret = try reader.raw(Self.secretLength)
        guard let computer = DeviceID(bytes: try reader.raw(DeviceID.length)) else { throw DeviceProtocolError.malformed }
        self.computer = computer
    }

    var text: String { Self.prefix + DeviceBase64.encode(Data([1]) + secret + computer.bytes) }

    var session: Data { derive("xsime-pair-session-v1\0", 16).withUnsafeBytes { Data($0) } }
    var macKey: SymmetricKey { derive("xsime-pair-mac-v1\0", 32) }

    private func derive(_ info: String, _ count: Int) -> SymmetricKey {
        HKDF<SHA256>.deriveKey(inputKeyMaterial: SymmetricKey(data: secret), salt: Data(), info: Data(info.utf8), outputByteCount: count)
    }
}

/// One pairing message, in the single layout all three kinds share.
struct PairingMessage: Sendable {
    enum Kind: UInt8, Sendable { case request = 1, accept, decline }
    enum Reason: UInt8, Sendable {
        case declined = 1, clocksDiffer, removed
        /// Two devices came with one code. Also said to one that had been allowed.
        case codeSeen
    }

    static let marker = Data("XSP".utf8)
    static let maximumLength = 1_024
    private static let signaturePrefix = Data("xsime-pair-sig-v1\0".utf8)

    let kind: Kind
    let reason: Reason?
    let session: Data
    let from: DeviceID
    let to: DeviceID
    let sentAt: UInt64
    let previous: Data
    private let record: Data
    private let signed: Data
    private let signature: Data
    private let mac: Data
    let bytes: Data

    static func matches(_ data: Data) -> Bool { data.prefix(3) == marker }

    /// Reads the layout only. Nothing in it may be believed before `verified`.
    init(_ received: Data) throws {
        bytes = Data(received)
        guard bytes.count <= Self.maximumLength else { throw DeviceProtocolError.malformed }
        var reader = ByteReader(bytes)
        guard try reader.raw(3) == Self.marker else { throw DeviceProtocolError.malformed }
        guard try reader.integer(UInt8.self) == 1 else { throw DeviceProtocolError.unsupportedVersion }
        let kind = Kind(rawValue: try reader.integer(UInt8.self)), rawReason = try reader.integer(UInt8.self)
        session = try reader.raw(16)
        let from = DeviceID(bytes: try reader.raw(DeviceID.length)), to = DeviceID(bytes: try reader.raw(DeviceID.length))
        sentAt = try reader.integer(UInt64.self)
        previous = try reader.raw(32)
        record = try reader.raw(Int(reader.integer(UInt16.self)))
        signed = Data(bytes.prefix(bytes.count - reader.remaining))
        signature = try reader.raw(64)
        mac = try reader.raw(32)
        try reader.finish()
        guard let kind, let from, let to else { throw DeviceProtocolError.malformed }
        self.kind = kind
        self.from = from
        self.to = to
        // A reason from a newer version is still a no. To wait for another answer would be in vain.
        reason = kind == .decline ? Reason(rawValue: rawReason) ?? .declined : nil
        guard (kind == .decline) == (rawReason != 0),
              kind != .request || previous == Data(count: 32)
        else { throw DeviceProtocolError.malformed }
    }

    /// Signs and authenticates a message.
    init(_ kind: Kind, reason: Reason? = nil, code: PairingCode, from identity: DeviceIdentity, record: DeviceRecord, to recipient: DeviceID,
         answering previous: Data? = nil, now: Date) throws {
        var writer = ByteWriter(Self.marker)
        writer.integer(UInt8(1))
        writer.integer(kind.rawValue)
        writer.integer(reason?.rawValue ?? 0)
        writer.raw(code.session)
        writer.raw(identity.id.bytes)
        writer.raw(recipient.bytes)
        writer.integer(UInt64(max(0, now.timeIntervalSince1970)))
        writer.raw(previous.map { Data(SHA256.hash(data: $0)) } ?? Data(count: 32))
        guard let count = UInt16(exactly: record.signed.count) else { throw DeviceProtocolError.malformed }
        writer.integer(count)
        writer.raw(record.signed)
        let signature = try identity.signing.signature(for: Self.signaturePrefix + writer.data)
        writer.raw(signature)
        writer.raw(Data(HMAC<SHA256>.authenticationCode(for: writer.data, using: code.macKey)))
        try self.init(writer.data)
    }

    /// The checks both sides make after the addresses: the code was seen by the sender, the
    /// record is the sender's own, and the sender holds the record's signing key.
    func verified(with key: PairingCode) throws -> DeviceRecord {
        guard HMAC<SHA256>.isValidAuthenticationCode(mac, authenticating: signed + signature, using: key.macKey) else { throw DeviceProtocolError.badMAC }
        guard let record = try? DeviceRecord(signed: record), record.id == from else { throw DeviceProtocolError.badRecord }
        guard let signingKey = try? Curve25519.Signing.PublicKey(rawRepresentation: record.signingKey),
              signingKey.isValidSignature(signature, for: Self.signaturePrefix + signed)
        else { throw DeviceProtocolError.badSignature }
        try DeviceAgreement.check(record.agreementKey)
        return record
    }
}

/// The computer's side of one pairing: from showing a code until that code's five minutes are over.
/// Pure state; sending, storing and asking the user are the caller's.
struct PairingHost: Sendable {
    /// What one request was answered with. The same request gets the same answer.
    struct Answered: Equatable, Sendable {
        let device: DeviceID
        let request: Data
        let answer: Data
    }

    enum Event: Equatable, Sendable {
        /// Not for this pairing or not valid. The code stays usable.
        case ignored(DeviceProtocolError)
        /// The first valid request. The code is used up; ask the user.
        case ask(name: String, platform: DevicePlatform)
        /// Send this answer without asking the user: the same one as before, or a refusal for
        /// the reason given.
        case answer(Data, to: DeviceID, refused: PairingMessage.Reason? = nil)
        /// A second device used the same code. Nobody can tell which one is the user's, so
        /// neither is trusted: take back what was allowed, then tell both.
        case conflict(allowed: DeviceID?, refusals: [Answered])
    }

    private enum State: Sendable {
        case open
        case asked(DeviceRecord, request: Data)
        case answered(Answered, isAllowed: Bool)
        case seen([Answered])
    }

    let code: PairingCode
    private let identity: DeviceIdentity
    private let record: DeviceRecord
    private let deadline: ContinuousClock.Instant
    private var state = State.open

    init(identity: DeviceIdentity, record: DeviceRecord, code: PairingCode? = nil, started: ContinuousClock.Instant = .now) {
        self.identity = identity
        self.record = record
        self.code = code ?? PairingCode(computer: identity.id)
        deadline = started.advanced(by: .seconds(PairingCode.lifetime))
    }

    func isExpired(at instant: ContinuousClock.Instant = .now) -> Bool { instant >= deadline }
    /// Whether the code may still be on screen.
    var isOpen: Bool { if case .open = state { return true } else { return false } }

    /// Takes one message from the relay. `stored` is this device's record of an already paired
    /// device, and `removed` the devices that may not come back.
    mutating func receive(_ data: Data, stored: (DeviceID) -> DeviceRecord?, removed: Set<DeviceID>, now: Date,
                          at instant: ContinuousClock.Instant = .now) throws -> Event {
        guard !isExpired(at: instant) else { return .ignored(.expired) }
        let sender: DeviceRecord, message: PairingMessage
        do {
            message = try PairingMessage(data)
            guard message.kind == .request else { throw DeviceProtocolError.malformed }
            guard message.session == code.session else { throw DeviceProtocolError.wrongSession }
            guard message.to == identity.id, message.from != identity.id else { throw DeviceProtocolError.wrongDevice }
            sender = try message.verified(with: code)
            if let known = stored(sender.id), !sender.canReplace(known) { throw DeviceProtocolError.badRecord }
        } catch let error as DeviceProtocolError {
            return .ignored(error)
        }

        switch state {
        case .open:
            break
        case .asked(let first, let request):
            if request == message.bytes || first.id == sender.id { return .ignored(.replayed) }
            return try refuse([(first.id, request), (sender.id, message.bytes)], allowed: nil, now: now)
        case .answered(let first, let isAllowed):
            if first.request == message.bytes { return .answer(first.answer, to: first.device) }
            if first.device == sender.id { return .ignored(.replayed) }
            return try refuse([(first.device, first.request), (sender.id, message.bytes)], allowed: isAllowed ? first.device : nil, now: now)
        case .seen(let all):
            guard let one = all.first(where: { $0.request == message.bytes }) else { return .ignored(.replayed) }
            return .answer(one.answer, to: one.device)
        }

        state = .asked(sender, request: message.bytes)
        let clock = UInt64(max(0, now.timeIntervalSince1970))
        let difference = message.sentAt > clock ? message.sentAt - clock : clock - message.sentAt
        for (applies, reason) in [(difference > DeviceEnvelope.clockTolerance, PairingMessage.Reason.clocksDiffer), (removed.contains(sender.id), .removed)] where applies {
            return .answer(try decline(reason, now: now).answer, to: sender.id, refused: reason)
        }
        return .ask(name: sender.shownName, platform: sender.platform)
    }

    /// The user allowed it: store the record first, then send the answer.
    mutating func allow(now: Date) throws -> (device: DeviceRecord, answer: Data) {
        guard case .asked(let device, let request) = state, !isExpired() else { throw DeviceProtocolError.expired }
        let answer = try PairingMessage(.accept, code: code, from: identity, record: record, to: device.id, answering: request, now: now).bytes
        state = .answered(Answered(device: device.id, request: request, answer: answer), isAllowed: true)
        return (device, answer)
    }

    /// Says no to the device that asked. One that was allowed is told that this is taken back.
    mutating func decline(_ reason: PairingMessage.Reason = .declined, now: Date) throws -> (device: DeviceID, answer: Data) {
        let device: DeviceID, request: Data
        switch state {
        case .asked(let asked, let asking): (device, request) = (asked.id, asking)
        case .answered(let allowed, isAllowed: true): (device, request) = (allowed.device, allowed.request)
        case .open, .answered, .seen: throw DeviceProtocolError.expired
        }
        let refusal = try refusal(reason, to: device, request, now: now)
        state = .answered(refusal, isAllowed: false)
        return (device, refusal.answer)
    }

    /// The device that was allowed with this code, if one was.
    var allowed: DeviceID? { if case .answered(let answered, isAllowed: true) = state { return answered.device } else { return nil } }

    private func refusal(_ reason: PairingMessage.Reason, to device: DeviceID, _ request: Data, now: Date) throws -> Answered {
        Answered(device: device, request: request, answer: try PairingMessage(.decline, reason: reason, code: code, from: identity, record: record,
                                                                              to: device, answering: request, now: now).bytes)
    }

    private mutating func refuse(_ asked: [(DeviceID, Data)], allowed: DeviceID?, now: Date) throws -> Event {
        let refusals = try asked.map { try refusal(.codeSeen, to: $0, $1, now: now) }
        state = .seen(refusals)
        return .conflict(allowed: allowed, refusals: refusals)
    }
}

/// The phone's side: one scan, one request, one answer.
struct PairingGuest: Sendable {
    enum Event: Equatable, Sendable {
        case ignored(DeviceProtocolError)
        case accepted(DeviceRecord)
        case declined(PairingMessage.Reason)
    }

    let code: PairingCode
    /// Send these bytes; when in doubt, send the same bytes again.
    let request: Data
    private let me: DeviceID
    private var deadline: ContinuousClock.Instant

    init(scanned text: String, identity: DeviceIdentity, record: DeviceRecord, now: Date, started: ContinuousClock.Instant = .now) throws {
        code = try PairingCode(scanned: text)
        me = identity.id
        guard code.computer != me else { throw DeviceProtocolError.wrongDevice }
        request = try PairingMessage(.request, code: code, from: identity, record: record, to: code.computer, now: now).bytes
        deadline = started.advanced(by: .seconds(PairingCode.lifetime))
    }

    /// For the test vectors: answers to a request made elsewhere.
    init(code: PairingCode, request: Data, me: DeviceID, started: ContinuousClock.Instant = .now) {
        self.code = code
        self.request = request
        self.me = me
        deadline = started.advanced(by: .seconds(PairingCode.lifetime))
    }

    func isExpired(at instant: ContinuousClock.Instant = .now) -> Bool { instant >= deadline }

    /// The same, once the computer has said yes: for as long again it may take that back.
    func accepted(at instant: ContinuousClock.Instant = .now) -> PairingGuest {
        var next = self
        next.deadline = instant.advanced(by: .seconds(PairingCode.lifetime))
        return next
    }

    func receive(_ data: Data, stored: (DeviceID) -> DeviceRecord?, at instant: ContinuousClock.Instant = .now) -> Event {
        guard !isExpired(at: instant) else { return .ignored(.expired) }
        do {
            let message = try PairingMessage(data)
            guard message.kind != .request else { throw DeviceProtocolError.malformed }
            guard message.session == code.session else { throw DeviceProtocolError.wrongSession }
            guard message.from == code.computer, message.to == me else { throw DeviceProtocolError.wrongDevice }
            guard message.previous == Data(SHA256.hash(data: request)) else { throw DeviceProtocolError.wrongSession }
            let record = try message.verified(with: code)
            if let known = stored(record.id), !record.canReplace(known) { throw DeviceProtocolError.badRecord }
            if let reason = message.reason { return .declined(reason) }
            return .accepted(record)
        } catch let error as DeviceProtocolError {
            return .ignored(error)
        } catch {
            return .ignored(.malformed)
        }
    }
}
