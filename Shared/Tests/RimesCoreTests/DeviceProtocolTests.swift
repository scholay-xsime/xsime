import CryptoKit
import XCTest
@testable import RimesCore

/// Checks the device protocols against docs/protocols/vectors, which a separate Python program made.
final class DeviceProtocolTests: XCTestCase {
    typealias JSON = [String: Any]

    static func vectors(_ name: String) throws -> JSON {
        let root = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        let data = try Data(contentsOf: root.appendingPathComponent("docs/protocols/vectors/\(name)-v1.json"))
        return try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? JSON)
    }

    struct Device {
        let identity: DeviceIdentity
        let record: DeviceRecord

        init(_ json: Any?) throws {
            let json = try XCTUnwrap(json as? JSON)
            identity = try DeviceIdentity(signingSeed: hex(json["sign_seed"]), agreementSeed: hex(json["kex_priv"]))
            record = try DeviceRecord(signed: hex(json["signed_record"]))
            XCTAssertEqual(identity.id.text, json["device_id"] as? String)
            XCTAssertEqual(record.id, identity.id)
            XCTAssertEqual(record.name, json["name"] as? String)
            XCTAssertEqual(record.platform.rawValue, json["platform"] as? String)
            XCTAssertEqual(record.agreementKey, try hex(json["kex_pub"]))
            XCTAssertEqual(identity.agreement.publicKey.rawRepresentation, record.agreementKey)
        }
    }

    private func error(_ body: () throws -> Void, file: StaticString = #filePath, line: UInt = #line) -> String {
        do {
            try body()
            return "accepted"
        } catch let error as DeviceProtocolError {
            return error.rawValue
        } catch {
            return "\(error)"
        }
    }

    private func padded(_ data: Data, _ entry: JSON) -> Data {
        guard let length = entry["pad_to"] as? Int else { return data }
        return data + Data(count: length - data.count)
    }

    // MARK: Identity

    func testIdentityVector() throws {
        let vector = try Self.vectors("identity")
        let record = try DeviceRecord(signed: hex(vector["signed_record"]))
        XCTAssertEqual(record.id.text, vector["device_id"] as? String)
        XCTAssertEqual(record.name, "测试 iPhone")
        XCTAssertEqual(record.sequence, 7)
        XCTAssertEqual(record.inboxRelay, "wss://relay.example/v1")
        let signed = record.signed
        for index in signed.indices {
            var changed = signed
            changed[index] ^= 1
            XCTAssertThrowsError(try DeviceRecord(signed: changed), "byte \(index)")
        }
        XCTAssertThrowsError(try DeviceRecord(signed: signed + Data([0])))
        XCTAssertThrowsError(try DeviceRecord(signed: signed.dropLast()))
        XCTAssertThrowsError(try DeviceRecord(signed: Data()))
    }

    func testRecordsThisDeviceSigns() throws {
        let identity = DeviceIdentity()
        let record = try DeviceRecord(identity: identity, platform: .macos, name: "书房的 Mac", sequence: 2)
        XCTAssertEqual(try DeviceRecord(signed: record.signed), record)
        XCTAssertEqual(record.id, identity.id)
        let later = try DeviceRecord(identity: identity, platform: .macos, name: "新名字", sequence: 3)
        XCTAssertTrue(later.canReplace(record))
        XCTAssertFalse(record.canReplace(later))
        let other = try DeviceIdentity(signingSeed: identity.signing.rawRepresentation, agreementSeed: DeviceRandom.bytes(32))
        XCTAssertFalse(try DeviceRecord(identity: other, platform: .macos, name: "a", sequence: 9).canReplace(record), "a device's keys never change")
        for name in ["", String(repeating: "a", count: 129), "a\nb", "a\u{0}"] {
            XCTAssertThrowsError(try DeviceRecord(identity: identity, platform: .ios, name: name, sequence: 1))
        }
        XCTAssertThrowsError(try DeviceRecord(identity: identity, platform: .ios, name: "a", sequence: UInt64(Int64.max) + 1))
    }

    func testDisplayNamesFitARecord() {
        XCTAssertEqual(DeviceRecord.displayName("  我的\u{7}手机\n", fallback: "iPhone"), "我的手机")
        XCTAssertEqual(DeviceRecord.displayName("\n\t", fallback: "iPhone"), "iPhone")
        let long = DeviceRecord.displayName(String(repeating: "👨‍👩‍👧", count: 40), fallback: "x")
        XCTAssertLessThanOrEqual(long.utf8.count, 128)
        XCTAssertEqual(long, String(repeating: "👨‍👩‍👧", count: 128 / 18))
    }

    func testDeviceIDsHaveOneSpellingAndHideWhenPrinted() throws {
        let id = DeviceIdentity().id
        XCTAssertEqual(DeviceID(text: id.text), id)
        XCTAssertEqual(id.text.count, 26)
        XCTAssertNil(DeviceID(text: id.text.uppercased()))
        XCTAssertNil(DeviceID(text: String(id.text.dropLast())))
        XCTAssertNil(DeviceID(text: id.text + "a"))
        // The last character carries three bits of data and two that must be zero.
        let zero = try XCTUnwrap(DeviceID(bytes: Data(count: 16)))
        XCTAssertEqual(zero.text, String(repeating: "a", count: 26))
        XCTAssertNil(DeviceID(text: String(repeating: "a", count: 25) + "b"))
        var dumped = ""
        dump(["device": id], to: &dumped)
        for printed in ["\(id)", String(reflecting: id), "\([id])", "\(Optional(id) as Any)", dumped] {
            XCTAssertFalse(printed.contains(id.text), printed)
        }
        XCTAssertEqual(try JSONDecoder().decode([DeviceID].self, from: JSONEncoder().encode([id])), [id])
    }

    func testBase64HasOneSpelling() {
        XCTAssertEqual(DeviceBase64.decode("_-8"), Data([0xFF, 0xEF]))
        for bad in ["_-9", "_-8=", "/+8", "_-8\n", " _-8", "A", "Aé"] { XCTAssertNil(DeviceBase64.decode(bad), bad) }
        for count in 0..<40 {
            let data = DeviceRandom.bytes(count)
            XCTAssertEqual(DeviceBase64.decode(DeviceBase64.encode(data)), data)
        }
    }

    // MARK: Envelopes

    private func open(_ bytes: Data, as device: Device, from peer: Device, now: Int) throws -> DeviceMessage {
        let envelope = try DeviceEnvelope.authenticate(bytes, recipient: device.identity.id,
                                                       sender: { $0 == peer.record.id ? peer.record : nil }, now: Date(timeIntervalSince1970: TimeInterval(now)))
        return try envelope.open(as: device.identity)
    }

    func testEnvelopeVectors() throws {
        let vectors = try Self.vectors("envelope")
        let mac = try Device(vectors["mac"]), phone = try Device(vectors["phone"])
        let now = try XCTUnwrap(vectors["now"] as? Int)
        for entry in try XCTUnwrap(vectors["valid"] as? [JSON]) {
            let name = try XCTUnwrap(entry["name"] as? String), plaintext = try hex(entry["plaintext"])
            let ephemeral = try Curve25519.KeyAgreement.PrivateKey(rawRepresentation: hex(entry["eph_priv"]))
            let expected = try hex(entry["envelope"])
            let shared = try DeviceAgreement.shared(ephemeral, with: mac.record.agreementKey)
            XCTAssertEqual(shared.withUnsafeBytes { Data($0) }, try hex(entry["shared"]), name)
            let key = DeviceEnvelope.key(shared, header: expected.prefix(100), recipientKey: mac.record.agreementKey)
            XCTAssertEqual(key.withUnsafeBytes { Data($0) }, try hex(entry["key"]), name)
            let sealed = try DeviceEnvelope.seal(plaintext: plaintext, from: phone.identity, to: mac.record, id: hex(entry["id"]),
                                                 createdAt: UInt64(XCTUnwrap(entry["created_at"] as? Int)),
                                                 expiresAt: UInt64(XCTUnwrap(entry["expires_at"] as? Int)), ephemeral: ephemeral)
            XCTAssertEqual(sealed.bytes.dropLast(64), expected.dropLast(64), name)

            for bytes in [expected, sealed.bytes] {
                let message = try open(bytes, as: mac, from: phone, now: now)
                try check(message, XCTUnwrap(entry["content"] as? JSON), name)
                XCTAssertEqual(try message.encoded(), plaintext, name)
            }
        }
        for entry in try XCTUnwrap(vectors["ignored_receipts"] as? [JSON]) {
            XCTAssertEqual(try open(hex(entry["envelope"]), as: mac, from: phone, now: now), .receipt(message: Data(0..<16), .ignored), "\(entry["name"] ?? "")")
        }
        for entry in try XCTUnwrap(vectors["accepted_at_the_limit"] as? [JSON]) {
            XCTAssertEqual(try open(hex(entry["envelope"]), as: mac, from: phone, now: XCTUnwrap(entry["now"] as? Int)), .text(title: "", text: "x"))
        }
        for entry in try XCTUnwrap(vectors["invalid"] as? [JSON]) {
            let bytes = padded(try hex(entry["envelope"]), entry), now = try XCTUnwrap(entry["now"] as? Int)
            XCTAssertEqual(error { _ = try open(bytes, as: mac, from: phone, now: now) }, entry["error"] as? String, "\(entry["name"] ?? "")")
        }
    }

    private func check(_ message: DeviceMessage, _ content: JSON, _ name: String) throws {
        switch message {
        case .text(let title, let text):
            XCTAssertEqual(content["kind"] as? String, "text", name)
            XCTAssertEqual(title, content["title"] as? String, name)
            XCTAssertEqual(text, content["text"] as? String, name)
        case .receipt(let id, let receipt):
            XCTAssertEqual(id, try hex(content["message_id"]), name)
            XCTAssertEqual(receipt, content["status"] as? Int == 1 ? .accepted : .rejected(.tooLarge), name)
        case .hello:
            XCTAssertEqual(content["kind"] as? String, "hello", name)
        case .deviceRemoved(let device, let rotates):
            XCTAssertEqual(device.bytes, try hex(content["device"]), name)
            XCTAssertEqual(rotates, content["rotates"] as? Bool, name)
        case .syncKeyRequest(let id):
            XCTAssertEqual(id, try hex(content["key_id"]), name)
        case .syncKey(let grant):
            XCTAssertEqual(grant.key, try SettingsSyncKey(generation: 2, secret: hex(content["adk"])), name)
            XCTAssertEqual(grant.versions, [.init(className: "settings", object: "shared", version: 41)], name)
            XCTAssertEqual(grant.removed.map(\.bytes), try (content["removed"] as? [String])?.map(hex), name)
        case .clipboardRequest, .clipboardResponse:
            XCTFail("in the vectors of its own: DeviceClipboardTests", file: #filePath, line: #line)
        }
    }

    func testLongestText() throws {
        let vectors = try Self.vectors("envelope")
        let mac = try Device(vectors["mac"]), phone = try Device(vectors["phone"])
        let entry = try XCTUnwrap(vectors["longest_text"] as? JSON)
        let title = String(repeating: "t", count: 512), text = String(repeating: "字", count: 21_845) + "a"
        let sealed = try DeviceEnvelope.seal(plaintext: DeviceMessage.text(title: title, text: text).encoded(), from: phone.identity, to: mac.record,
                                             id: hex(entry["id"]), createdAt: UInt64(XCTUnwrap(entry["created_at"] as? Int)),
                                             expiresAt: UInt64(XCTUnwrap(entry["expires_at"] as? Int)),
                                             ephemeral: .init(rawRepresentation: hex(entry["eph_priv"])))
        XCTAssertEqual(sealed.bytes.count - 64, entry["unsigned_length"] as? Int)
        XCTAssertEqual(Data(SHA256.hash(data: sealed.bytes.dropLast(64))), try hex(entry["unsigned_sha256"]))
        XCTAssertEqual(try open(sealed.bytes, as: mac, from: phone, now: XCTUnwrap(vectors["now"] as? Int)), .text(title: title, text: text))
        XCTAssertThrowsError(try DeviceMessage.text(title: "", text: text + "a").encoded())
        XCTAssertThrowsError(try DeviceMessage.text(title: title + "t", text: "a").encoded())
        XCTAssertThrowsError(try DeviceMessage.text(title: "", text: "").encoded())
        // One byte more on the wire, properly encrypted and signed, is refused as well.
        var long = ByteWriter(Data([1, 0, 0, 0]))
        long.integer(UInt32(65_537))
        long.raw(Data(repeating: 0x61, count: 65_537))
        long.fill(to: DeviceMessage.block)
        XCTAssertEqual(error { _ = try DeviceMessage(decoding: long.data) }, "bad_content")
    }

    /// Whoever carries an envelope sees its size and how long it is good for.
    func testNeitherSizeNorLifetimeGivesTheKindAway() throws {
        let from = DeviceIdentity(), to = DeviceIdentity(), id = DeviceRandom.bytes(16), now = Date()
        let recipient = try DeviceRecord(identity: to, platform: .macos, name: "Mac", sequence: 1)
        let messages: [DeviceMessage] = [.text(title: "", text: "好"), .text(title: "标题", text: String(repeating: "字", count: 70)), .receipt(message: id, .accepted),
                                         .receipt(message: id, .rejected(.uncertain)), .hello, .deviceRemoved(from.id, rotates: true), .syncKeyRequest(keyID: id),
                                         .syncKey(.init(key: try .init(generation: 1), versions: [.init(className: "settings", object: "shared", version: 3)], removed: []))]
        let sealed = try messages.map { try DeviceEnvelope.seal($0, from: from, to: recipient, now: now) }
        XCTAssertEqual(Set(sealed.map(\.bytes.count)), [436])
        XCTAssertEqual(Set(sealed.map(\.expiresAt)), [Date(timeIntervalSince1970: now.timeIntervalSince1970.rounded(.down) + 7 * 86_400)])
        XCTAssertEqual(try DeviceEnvelope.seal(.text(title: "", text: String(repeating: "a", count: 249)), from: from, to: recipient, now: now).bytes.count, 436 + 256)
    }

    func testEveryChangedByteOfAnEnvelopeIsRefused() throws {
        let vectors = try Self.vectors("envelope")
        let mac = try Device(vectors["mac"]), phone = try Device(vectors["phone"])
        let sealed = try DeviceEnvelope.seal(.text(title: "a", text: "b"), from: phone.identity, to: mac.record, now: Date())
        let now = Int(Date().timeIntervalSince1970)
        XCTAssertEqual(try open(sealed.bytes, as: mac, from: phone, now: now), .text(title: "a", text: "b"))
        for index in sealed.bytes.indices {
            for mask: UInt8 in [1, 0x80] {
                var changed = sealed.bytes
                changed[index] ^= mask
                XCTAssertThrowsError(try open(changed, as: mac, from: phone, now: now), "byte \(index)")
            }
        }
        for length in 0..<sealed.bytes.count {
            XCTAssertThrowsError(try open(sealed.bytes.prefix(length), as: mac, from: phone, now: now), "\(length) bytes")
        }
    }

    func testEveryEnvelopeHasItsOwnKeyAndID() throws {
        let vectors = try Self.vectors("envelope")
        let mac = try Device(vectors["mac"]), phone = try Device(vectors["phone"])
        let now = Date()
        let sealed = try (0..<200).map { _ in try DeviceEnvelope.seal(.text(title: "", text: "same"), from: phone.identity, to: mac.record, now: now).bytes }
        XCTAssertEqual(Set(sealed.map { $0[68..<100] }).count, 200)
        XCTAssertEqual(Set(sealed.map { $0[4..<20] }).count, 200)
        XCTAssertEqual(Set(sealed.map { $0[100..<($0.count - 64)] }).count, 200)
    }

    func testSealingToALowOrderKeyIsRefused() throws {
        let vectors = try Self.vectors("envelope")
        let phone = try Device(vectors["phone"])
        for key in try lowOrderKeys() {
            XCTAssertEqual(error { _ = try DeviceAgreement.shared(phone.identity.agreement, with: key) }, "bad_key")
            XCTAssertEqual(error { try DeviceAgreement.check(key) }, "bad_key")
        }
        XCTAssertNoThrow(try DeviceAgreement.check(phone.record.agreementKey))
    }

    private func lowOrderKeys() throws -> [Data] {
        try ["0000000000000000000000000000000000000000000000000000000000000000",
             "0100000000000000000000000000000000000000000000000000000000000000",
             "e0eb7a7c3b41b8ae1656e3faf19fc46ada098deb9c32b1fd866205165f49b800",
             "5f9c95bca3508c24b1d0b1559c83ef5b04445cc4581c8e86d8224eddd09f1157",
             "ecffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
             "edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
             "eeffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f"].map(hex)
    }

    func testReceiptsAndKeyGrantsAreStrict() throws {
        let id = Data(count: 16)
        func receipt(_ status: UInt8, _ reason: UInt8) throws -> DeviceMessage {
            var writer = ByteWriter(Data([2]) + id + Data([status, reason]))
            writer.fill(to: DeviceMessage.block)
            return try DeviceMessage(decoding: writer.data)
        }
        XCTAssertEqual(try receipt(1, 0), .receipt(message: id, .accepted))
        XCTAssertEqual(try receipt(2, 5), .receipt(message: id, .rejected(.uncertain)))
        XCTAssertEqual(try receipt(2, 200), .receipt(message: id, .rejected(.other)), "a reason that is not known is still a no")
        for (status, reason) in [(0, 0), (3, 0), (4, 7)] as [(UInt8, UInt8)] { XCTAssertEqual(try receipt(status, reason), .receipt(message: id, .ignored)) }
        XCTAssertThrowsError(try DeviceMessage.receipt(message: id, .ignored).encoded())
        XCTAssertEqual(error { _ = try DeviceMessage(decoding: Data()) }, "bad_content")
        let devices = (0..<201).map { _ in DeviceIdentity().id }
        let grant = DeviceSyncKeyGrant(key: try .init(generation: 1), versions: [], removed: Array(devices.prefix(200)))
        XCTAssertEqual(try DeviceMessage(decoding: DeviceMessage.syncKey(grant).encoded()), .syncKey(grant))
        XCTAssertThrowsError(try DeviceMessage.syncKey(.init(key: grant.key, versions: [], removed: devices)).encoded())
    }

    /// Bytes changed, cut off, added, or not from here at all. Nothing of that may be taken for
    /// genuine, or be read as something that is written differently, or end the app.
    func testDamagedInput() throws {
        let a = DeviceIdentity(), b = DeviceIdentity(), now = Date()
        let ofA = try DeviceRecord(identity: a, platform: .macos, name: "测试 Mac", sequence: 1), ofB = try DeviceRecord(identity: b, platform: .ios, name: "测试 iPhone", sequence: 1)
        let key = try SettingsSyncKey(generation: 1), code = PairingCode(computer: a.id)
        let envelope = try DeviceEnvelope.seal(.text(title: "t", text: "正文"), from: a, to: ofB, now: now).bytes
        let messages = try [DeviceMessage.text(title: "标题", text: "正文 text"), .receipt(message: Data(count: 16), .accepted), .hello, .deviceRemoved(a.id, rotates: true), .syncKeyRequest(keyID: key.id),
                            .syncKey(.init(key: key, versions: [.init(className: "settings", object: "shared", version: 3)], removed: [a.id, b.id]))].map { try $0.encoded() }
        let request = try PairingMessage(.request, code: code, from: b, record: ofB, to: a.id, now: now).bytes
        let document = try SettingsSyncDocument([.init(name: "a", value: .flag(true), modifiedAt: 5, device: a.id), .init(name: "b", value: .text("zh>en"), modifiedAt: 6, device: b.id)]).encoded()
        let object = try SettingsSyncObject.seal(document, key: key, version: 1)
        var log = DeviceReplayLog(created: 0)
        for index in 0..<5 { log.record(id: DeviceRandom.bytes(16), expiry: 1_000, receipt: index.isMultiple(of: 2) ? .accepted : nil, now: 10) }
        _ = log.refuses(a.id, now: 10)

        var generator = SystemRandomNumberGenerator()
        func damaged(_ data: Data) -> Data {
            var bytes = [UInt8](data)
            func any() -> UInt8 { UInt8.random(in: .min ... .max, using: &generator) }
            switch Int.random(in: 0..<10, using: &generator) {
            case 0: bytes.removeLast(Int.random(in: 1...bytes.count, using: &generator))
            case 1: bytes += (0..<Int.random(in: 1...40, using: &generator)).map { _ in any() }
            case 2: bytes.insert(any(), at: Int.random(in: 0...bytes.count, using: &generator))
            case 3: bytes = (0..<Int.random(in: 0...400, using: &generator)).map { _ in any() }
            case 4:
                // Lengths and counts at their largest.
                let start = Int.random(in: 0..<bytes.count, using: &generator)
                for index in start..<min(bytes.count, start + Int.random(in: 1...8, using: &generator)) { bytes[index] = 0xFF }
            default:
                for _ in 0..<Int.random(in: 1...6, using: &generator) { bytes[Int.random(in: 0..<bytes.count, using: &generator)] = any() }
            }
            return Data(bytes)
        }
        for round in 0..<3_000 {
            let message = damaged(messages[round % messages.count])
            switch try? DeviceMessage(decoding: message) {
            case nil, .receipt(_, .ignored), .receipt(_, .rejected(.other)): break
            case let read?: XCTAssertEqual(try? read.encoded(), message, "read as something else than it says")
            }
            let changed = damaged(document)
            if let read = try? SettingsSyncDocument(decoding: changed) { XCTAssertEqual(try read.encoded(), changed) }
            _ = try? DeviceReplayLog(decoding: damaged(log.encoded()))
            _ = try? PairingCode(scanned: String(decoding: damaged(Data(code.text.utf8)), as: UTF8.self))
            _ = DeviceID(text: String(decoding: damaged(Data(a.id.text.utf8)), as: UTF8.self))
            if let head = try? SettingsSyncObject.head(of: damaged(object)) { XCTAssertTrue((1...UInt32(Int32.max)).contains(head.generation)) }
            guard round.isMultiple(of: 5) else { continue }
            let sealed = damaged(envelope), record = damaged(ofA.signed), asked = damaged(request), stored = damaged(object)
            if sealed != envelope { XCTAssertNil(try? DeviceEnvelope.authenticate(sealed, recipient: b.id, sender: { _ in ofA }, now: now)) }
            if record != ofA.signed { XCTAssertNil(try? DeviceRecord(signed: record)) }
            if asked != request { XCTAssertNil(try? PairingMessage(asked).verified(with: code)) }
            if stored != object { XCTAssertNil(try? SettingsSyncObject.open(stored, key: key, version: 1)) }
        }
    }

    // MARK: Pairing

    func testPairingVectors() throws {
        let vectors = try Self.vectors("pairing")
        let mac = try Device(vectors["mac"]), phone = try Device(vectors["phone"])
        let now = Date(timeIntervalSince1970: TimeInterval(try XCTUnwrap(vectors["now"] as? Int)))
        let code = PairingCode(computer: mac.identity.id, secret: try hex(vectors["secret"]))
        XCTAssertEqual(code.text, vectors["qr"] as? String)
        XCTAssertEqual(try PairingCode(scanned: code.text), code)
        XCTAssertEqual(code.session, try hex(vectors["session"]))
        XCTAssertEqual(code.macKey.withUnsafeBytes { Data($0) }, try hex(vectors["mac_key"]))
        for entry in try XCTUnwrap(vectors["invalid_qr"] as? [JSON]) {
            XCTAssertEqual(error { _ = try PairingCode(scanned: XCTUnwrap(entry["qr"] as? String)) }, entry["error"] as? String, "\(entry["name"] ?? "")")
        }

        let request = try hex(vectors["request"])
        var host = PairingHost(identity: mac.identity, record: mac.record, code: code)
        let guest = PairingGuest(code: code, request: request, me: phone.identity.id)
        for entry in try XCTUnwrap(vectors["invalid"] as? [JSON]) {
            let message = try hex(entry["message"]), name = "\(entry["name"] ?? "")", error = try XCTUnwrap(DeviceProtocolError(rawValue: XCTUnwrap(entry["error"] as? String)))
            if entry["receiver"] as? String == "mac" {
                XCTAssertEqual(try host.receive(message, stored: { _ in nil }, removed: [], now: now), .ignored(error), name)
                XCTAssertTrue(host.isOpen, "an invalid message must not use up the code: \(name)")
            } else {
                XCTAssertEqual(guest.receive(message, stored: { _ in nil }), .ignored(error), name)
            }
        }
        XCTAssertEqual(try host.receive(request, stored: { _ in nil }, removed: [], now: now), .ask(name: "测试 iPhone", platform: .ios))
        XCTAssertFalse(host.isOpen)
        XCTAssertEqual(guest.receive(try hex(vectors["accept"]), stored: { _ in nil }), .accepted(mac.record))
        for entry in try XCTUnwrap(vectors["decline"] as? [JSON]) {
            let reason = try XCTUnwrap(PairingMessage.Reason(rawValue: UInt8(XCTUnwrap(entry["counts_as"] as? Int))))
            XCTAssertEqual(guest.receive(try hex(entry["message"]), stored: { _ in nil }), .declined(reason), "reason \(entry["reason"] ?? "")")
        }
    }

    // MARK: Settings sync

    func testSettingsSyncVectors() throws {
        let vectors = try Self.vectors("settings-sync")
        let key = try SettingsSyncKey(generation: UInt32(XCTUnwrap(vectors["generation"] as? Int)), secret: hex(vectors["adk"]))
        XCTAssertEqual(key.id, try hex(vectors["key_id"]))
        XCTAssertEqual(key.classKey("settings").withUnsafeBytes { Data($0) }, try hex(vectors["class_key"]))
        let other = try XCTUnwrap(vectors["other_class_key"] as? JSON)
        XCTAssertEqual(key.classKey("phrases").withUnsafeBytes { Data($0) }, try hex(other["key"]))
        let nonce = try ChaChaPoly.Nonce(data: hex(vectors["nonce"]))
        for entry in try XCTUnwrap(vectors["valid"] as? [JSON]) {
            let plaintext = try hex(entry["plaintext"]), object = try hex(entry["object"])
            let version = UInt64(try XCTUnwrap(entry["version"] as? Int))
            XCTAssertEqual(try SettingsSyncObject.seal(plaintext, key: key, version: version, nonce: nonce), object)
            XCTAssertEqual(try SettingsSyncObject.open(object, key: key, version: version), plaintext)
            let document = try SettingsSyncDocument(decoding: plaintext)
            XCTAssertEqual(document.items, try items(entry["items"]))
            XCTAssertEqual(try document.encoded(), plaintext)
        }
        for entry in try XCTUnwrap(vectors["invalid"] as? [JSON]) {
            let object = padded(try hex(entry["object"]), entry), version = try XCTUnwrap(entry["version"] as? UInt64)
            XCTAssertEqual(error { _ = try SettingsSyncDocument(decoding: SettingsSyncObject.open(object, key: key, version: version)) },
                           entry["error"] as? String, "\(entry["name"] ?? "")")
        }
        for entry in try XCTUnwrap(vectors["merge"] as? [JSON]) {
            let left = try SettingsSyncDocument(items(entry["left"])), right = try SettingsSyncDocument(items(entry["right"]))
            XCTAssertEqual(left.merged(with: right).items, try items(entry["result"]), "\(entry["name"] ?? "")")
            XCTAssertEqual(right.merged(with: left).items, try items(entry["result"]), "\(entry["name"] ?? "") the other way round")
        }
    }

    private func items(_ json: Any?) throws -> [SettingsSyncItem] {
        try XCTUnwrap(json as? [JSON]).map { item in
            try SettingsSyncItem(name: XCTUnwrap(item["name"] as? String), modifiedAt: UInt64(XCTUnwrap(item["modified_at"] as? Int)),
                                 device: XCTUnwrap(DeviceID(bytes: hex(item["device"]))), type: UInt8(XCTUnwrap(item["type"] as? Int)), value: hex(item["value"]))
        }
    }

    func testMergingInAnyOrderGivesTheSameSettings() throws {
        var generator = SystemRandomNumberGenerator()
        let devices = (0..<3).map { _ in DeviceIdentity().id }
        func document() throws -> SettingsSyncDocument {
            try .init((0..<6).filter { _ in Bool.random(using: &generator) }.map { index in
                try .init(name: "s\(index)", value: [.standard, .flag(true), .flag(false), .text("a"), .text("b")].randomElement(using: &generator)!,
                          modifiedAt: .random(in: 0..<3, using: &generator), device: devices.randomElement(using: &generator)!)
            })
        }
        for _ in 0..<500 {
            let a = try document(), b = try document(), c = try document()
            XCTAssertEqual(a.merged(with: b), b.merged(with: a))
            XCTAssertEqual(a.merged(with: b).merged(with: c), a.merged(with: b.merged(with: c)))
            XCTAssertEqual(a.merged(with: a), a)
            XCTAssertEqual(a.merged(with: b).merged(with: b), a.merged(with: b))
            XCTAssertEqual(try SettingsSyncDocument(decoding: a.encoded()), a)
        }
    }

    func testAChangeMadeHereReplacesOneFromAClockThatRunsAhead() throws {
        let me = DeviceIdentity().id, ahead = DeviceIdentity().id
        let document = try SettingsSyncDocument([.init(name: "translation/speak", value: .flag(true), modifiedAt: 9_000_000, device: ahead)])
        XCTAssertEqual(try document.recording(["translation/speak": .flag(true)], device: me, now: 5), document, "nothing changed")
        let changed = try document.recording(["translation/speak": .flag(false)], device: me, now: 5)
        XCTAssertEqual(changed["translation/speak"]?.modifiedAt, 9_000_001)
        XCTAssertEqual(document.merged(with: changed)["translation/speak"]?.setting, .flag(false))
        XCTAssertEqual(try document.recording(["translation/speak": .standard], device: me, now: 5)["translation/speak"]?.type, 0, "a removal is a change")

        // As far ahead as a time can be. There is no later one, and nothing may run over.
        let last = try SettingsSyncDocument([.init(name: "translation/speak", value: .flag(true), modifiedAt: SettingsSyncItem.maximumTime, device: ahead)])
        XCTAssertEqual(try last.recording(["translation/speak": .flag(false)], device: me, now: .max)["translation/speak"]?.modifiedAt, SettingsSyncItem.maximumTime)
        XCTAssertThrowsError(try SettingsSyncItem(name: "a", value: .flag(true), modifiedAt: SettingsSyncItem.maximumTime + 1, device: me))
    }

    func testNumbersThatNobodyCountsUpToAreRefused() throws {
        for generation in [0, UInt32(Int32.max) + 1, .max] { XCTAssertThrowsError(try SettingsSyncKey(generation: generation)) }
        let key = try SettingsSyncKey(generation: UInt32(Int32.max)), plaintext = Data([1, 0, 0])
        XCTAssertNoThrow(try SettingsSyncObject.seal(plaintext, key: key, version: UInt64(Int64.max)))
        XCTAssertThrowsError(try SettingsSyncObject.seal(plaintext, key: key, version: UInt64(Int64.max) + 1))
        var sync = DeviceVault.Sync(enabled: true)
        XCTAssertTrue(sync.canFollow(1_001_000))
        XCTAssertFalse(sync.canFollow(1_001_001))
        sync.key = try .init(generation: 2_000_000)
        XCTAssertTrue(sync.canFollow(2_001_000))
        XCTAssertFalse(sync.canFollow(2_001_001))
        sync.key = key
        XCTAssertTrue(sync.canFollow(UInt32(Int32.max)), "nothing runs over here either")
    }

    func testJoiningKeepsWhatIsThere() throws {
        let me = DeviceIdentity().id, other = DeviceIdentity().id
        let document = try SettingsSyncDocument([.init(name: "b", value: .flag(true), modifiedAt: 1, device: other)])
        let joined = try document.joined(by: ["a": .text("mine"), "b": .flag(false), "c": .standard], device: me, now: 10)
        XCTAssertEqual(joined.items.map(\.name), ["a", "b"])
        XCTAssertEqual(joined["b"], document["b"])
    }

    func testDocumentLimits() throws {
        let me = DeviceIdentity().id
        let many = try (0..<1_001).map { try SettingsSyncItem(name: String(format: "%04d", $0), value: .flag(true), modifiedAt: 1, device: me) }
        XCTAssertNoThrow(try SettingsSyncDocument(Array(many.prefix(1_000))).encoded())
        XCTAssertThrowsError(try SettingsSyncDocument(many).encoded())
        XCTAssertThrowsError(try SettingsSyncDocument([many[0], many[0]]))
        var writer = ByteWriter(Data([1]))
        writer.integer(UInt16(1_001))
        for item in many {
            try writer.string(item.name)
            writer.integer(UInt64(1)); writer.raw(me.bytes); writer.integer(UInt8(1)); writer.integer(UInt32(1)); writer.raw(Data([1]))
        }
        XCTAssertEqual(error { _ = try SettingsSyncDocument(decoding: writer.data) }, "bad_content")
    }

    func testOnlyKnownSettingsAndValuesAreApplied() {
        XCTAssertTrue(SyncedSettings.accepts(.flag(true), for: "habit/wubi86/full_shape"))
        XCTAssertTrue(SyncedSettings.accepts(.standard, for: "habit/lingxi_wubi/ascii_punct"))
        XCTAssertFalse(SyncedSettings.accepts(.flag(true), for: "habit/wubi86/ascii_mode"))
        XCTAssertFalse(SyncedSettings.accepts(.text("x"), for: "translation/speak"))
        XCTAssertFalse(SyncedSettings.accepts(.flag(true), for: "translation/languages"))
        XCTAssertTrue(SyncedSettings.accepts(.text("zh-Hans>en"), for: "translation/languages"))
        for bad in ["en>en", "en", "en>", ">en", "a>b>c", "zh Hans>en", "zh/Hans>en", "x>en"] {
            XCTAssertFalse(SyncedSettings.accepts(.text(bad), for: "translation/languages"), bad)
        }
        XCTAssertEqual(SyncedSettings.names.count, 12)
    }

    func testOlderOrForkedObjectsAreRefused() throws {
        let seen = SettingsSyncMark(object: Data([1]), generation: 2, version: 7)
        XCTAssertNoThrow(try seen.check(seen))
        XCTAssertNoThrow(try seen.check(.init(object: Data([2]), generation: 2, version: 8)))
        XCTAssertNoThrow(try seen.check(.init(object: Data([2]), generation: 3, version: 1)), "a new key starts a new order")
        XCTAssertEqual(error { try seen.check(.init(object: Data([1]), generation: 2, version: 6)) }, "rolled_back")
        XCTAssertEqual(error { try seen.check(.init(object: Data([1]), generation: 1, version: 99)) }, "rolled_back")
        XCTAssertEqual(error { try seen.check(.init(object: Data([2]), generation: 2, version: 7)) }, "inconsistent")
        XCTAssertNoThrow(try SettingsSyncMark(generation: 2, version: 7, digest: nil).check(seen), "a version we were only told about")
    }
}

func hex(_ value: Any?) throws -> Data {
    let text = try XCTUnwrap(value as? String)
    XCTAssertEqual(text.utf8.count % 2, 0)
    var out = Data(), index = text.startIndex
    while index < text.endIndex {
        let next = text.index(index, offsetBy: 2)
        out.append(try XCTUnwrap(UInt8(text[index..<next], radix: 16)))
        index = next
    }
    return out
}
