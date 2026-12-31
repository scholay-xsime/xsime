import CryptoKit
import XCTest
@testable import RimesCore

/// What a test computer has on its clipboard, and what it was asked and told.
final class TestClipboard: DeviceClipboardSource, @unchecked Sendable {
    private let lock = NSLock()
    private var allowed: Bool
    private var texts: [DeviceClipboardItem]?
    private var seen: [DeviceClipboardRequest] = []
    private var told: [DeviceClipboardReport] = []

    init(allowed: Bool = true, _ texts: [String]? = []) {
        self.allowed = allowed
        self.texts = texts?.map { DeviceClipboardItem(text: $0) }
    }

    private func with<T>(_ body: () -> T) -> T { lock.lock(); defer { lock.unlock() }; return body() }

    func set(allowed: Bool) { with { self.allowed = allowed } }
    func set(_ items: [DeviceClipboardItem]?) { with { texts = items } }
    /// How often the clipboard was read.
    var requests: [DeviceClipboardRequest] { with { seen } }
    var reports: [DeviceClipboardReport] { with { told } }

    func allowsClipboardFetch() async -> Bool { with { allowed } }
    func clipboardTexts(for request: DeviceClipboardRequest) async -> [DeviceClipboardItem]? {
        with {
            seen.append(request)
            return texts
        }
    }
    func answered(_ report: DeviceClipboardReport) async { with { told.append(report) } }
}

/// The two kinds against docs/protocols/vectors/clipboard-fetch-v1.json, and a phone and a
/// computer over a service in memory: docs/architecture/clipboard-fetch.md.
final class DeviceClipboardTests: XCTestCase {
    typealias JSON = [String: Any]
    typealias Device = DeviceProtocolTests.Device

    // MARK: Vectors

    private func open(_ bytes: Data, as device: Device, from peer: Device, now: Int) throws -> DeviceMessage {
        try DeviceEnvelope.authenticate(bytes, recipient: device.identity.id, sender: { $0 == peer.record.id ? peer.record : nil },
                                        now: Date(timeIntervalSince1970: TimeInterval(now))).open(as: device.identity)
    }

    private func error(_ body: () throws -> Void) -> String {
        do {
            try body()
            return "accepted"
        } catch let error as DeviceProtocolError {
            return error.rawValue
        } catch {
            return "\(error)"
        }
    }

    private func items(_ json: Any?) throws -> [DeviceClipboardItem] {
        try XCTUnwrap(json as? [JSON]).map { item in
            let text: String
            if let repeated = item["repeat"] as? String {
                text = String(repeating: repeated, count: try XCTUnwrap(item["count"] as? Int)) + (item["then"] as? String ?? "")
            } else {
                text = try XCTUnwrap(item["text"] as? String)
            }
            let at = try XCTUnwrap(item["copied_at"] as? Int)
            return DeviceClipboardItem(text: text, copiedAt: at == 0 ? nil : Date(timeIntervalSince1970: TimeInterval(at)))
        }
    }

    func testVectors() throws {
        let vectors = try DeviceProtocolTests.vectors("clipboard-fetch")
        let mac = try Device(vectors["mac"]), phone = try Device(vectors["phone"])
        let now = try XCTUnwrap(vectors["now"] as? Int), asked = try hex(vectors["request"])
        func ends(_ entry: JSON) -> (from: Device, to: Device) { entry["from"] as? String == "ios" ? (phone, mac) : (mac, phone) }

        let valid = try XCTUnwrap(vectors["valid"] as? [JSON])
        XCTAssertEqual(valid.count, 10)
        for entry in valid {
            let name = try XCTUnwrap(entry["name"] as? String), plaintext = try hex(entry["plaintext"]), (from, to) = ends(entry)
            let ephemeral = try Curve25519.KeyAgreement.PrivateKey(rawRepresentation: hex(entry["eph_priv"]))
            let expected = try hex(entry["envelope"])
            let sealed = try DeviceEnvelope.seal(plaintext: plaintext, from: from.identity, to: to.record, id: hex(entry["id"]),
                                                 createdAt: UInt64(XCTUnwrap(entry["created_at"] as? Int)),
                                                 expiresAt: UInt64(XCTUnwrap(entry["expires_at"] as? Int)), ephemeral: ephemeral)
            XCTAssertEqual(sealed.bytes.dropLast(64), expected.dropLast(64), name)
            let content = try XCTUnwrap(entry["content"] as? JSON)
            for bytes in [expected, sealed.bytes] {
                let message = try open(bytes, as: to, from: from, now: now)
                XCTAssertEqual(try message.encoded(), plaintext, name)
                switch message {
                case .clipboardRequest(let limit):
                    XCTAssertEqual(content["kind"] as? String, "clipboard_request", name)
                    XCTAssertEqual(limit, content["max_items"] as? Int, name)
                case .clipboardResponse(let request, let answer):
                    XCTAssertEqual(content["kind"] as? String, "clipboard_response", name)
                    XCTAssertEqual(request, asked, name)
                    switch answer {
                    case .items(let given):
                        XCTAssertEqual(content["status"] as? Int, 0, name)
                        XCTAssertEqual(given, try items(content["items"]), name)
                    case .refused(let refusal):
                        XCTAssertEqual(Int(refusal.rawValue), content["status"] as? Int, name)
                        XCTAssertEqual(refusal.name, content["refusal"] as? String, name)
                    }
                default:
                    XCTFail(name)
                }
            }
        }
        let names = try XCTUnwrap(vectors["refusals"] as? [String: Int])
        XCTAssertEqual(names.count, 5)
        for (name, status) in names { XCTAssertEqual(DeviceClipboardRefusal(rawValue: UInt8(status))?.name, name) }

        for entry in try XCTUnwrap(vectors["unknown_refusals"] as? [JSON]) {
            XCTAssertEqual(try open(hex(entry["envelope"]), as: phone, from: mac, now: now), .clipboardResponse(request: asked, .refused(.other)), "\(entry["name"] ?? "")")
        }
        let invalid = try XCTUnwrap(vectors["invalid"] as? [JSON])
        XCTAssertEqual(invalid.count, 13)
        for entry in invalid {
            let (from, to) = ends(entry), bytes = try hex(entry["envelope"])
            XCTAssertEqual(error { _ = try open(bytes, as: to, from: from, now: now) }, entry["error"] as? String, "\(entry["name"] ?? "")")
        }

        let limits = try XCTUnwrap(vectors["limits"] as? [String: Int])
        XCTAssertEqual(limits["max_items"], DeviceClipboard.maximumItems)
        XCTAssertEqual(limits["max_text_bytes"], DeviceMessage.maximumTextBytes)
        XCTAssertEqual(limits["max_plaintext_bytes"], DeviceClipboard.maximumContentBytes)
        XCTAssertEqual(limits["fresh_seconds"], Int(DeviceClipboard.freshSeconds))
        XCTAssertEqual(limits["service_lifetime_seconds"], Int(DeviceClipboard.serviceLifetime))
    }

    func testLongestAnswerAndATextThatIsTooLong() throws {
        let vectors = try DeviceProtocolTests.vectors("clipboard-fetch")
        let mac = try Device(vectors["mac"]), phone = try Device(vectors["phone"]), now = try XCTUnwrap(vectors["now"] as? Int)
        func sealed(_ entry: JSON, _ plaintext: Data) throws -> SealedDeviceEnvelope {
            let sealed = try DeviceEnvelope.seal(plaintext: plaintext, from: mac.identity, to: phone.record, id: hex(entry["id"]),
                                                 createdAt: UInt64(XCTUnwrap(entry["created_at"] as? Int)), expiresAt: UInt64(XCTUnwrap(entry["expires_at"] as? Int)),
                                                 ephemeral: .init(rawRepresentation: hex(entry["eph_priv"])))
            XCTAssertEqual(sealed.bytes.count - 64, entry["unsigned_length"] as? Int)
            XCTAssertEqual(Data(SHA256.hash(data: sealed.bytes.dropLast(64))), try hex(entry["unsigned_sha256"]))
            return sealed
        }
        let longest = try XCTUnwrap(vectors["longest_answer"] as? JSON), asked = try hex(longest["request"])
        let item = DeviceClipboardItem(text: String(repeating: "字", count: 21_845) + "a", copiedAt: Date(timeIntervalSince1970: TimeInterval(now)))
        let message = DeviceMessage.clipboardResponse(request: asked, .items([item]))
        XCTAssertEqual(try open(sealed(longest, message.encoded()).bytes, as: phone, from: mac, now: now), message)

        // One byte more cannot be written by this code, so it is put together by hand.
        let over = try XCTUnwrap(vectors["oversize_text"] as? JSON)
        XCTAssertThrowsError(try DeviceMessage.clipboardResponse(request: asked, .items([.init(text: String(repeating: "a", count: 65_537))])).encoded())
        var writer = ByteWriter(Data([8]) + asked + Data([0, 1]))
        writer.integer(UInt64(0))
        writer.integer(UInt32(65_537))
        writer.raw(Data(repeating: 0x61, count: 65_537))
        writer.fill(to: DeviceMessage.block)
        let bytes = try sealed(over, writer.data).bytes
        XCTAssertEqual(error { _ = try open(bytes, as: phone, from: mac, now: now) }, over["error"] as? String)
    }

    func testWhatAComputerGives() throws {
        let vectors = try DeviceProtocolTests.vectors("clipboard-fetch"), asked = try hex(vectors["request"])
        let cases = try XCTUnwrap(vectors["fitting"] as? [JSON])
        XCTAssertEqual(cases.count, 9)
        for entry in cases {
            let name = try XCTUnwrap(entry["name"] as? String), offered = try items(entry["offered"])
            let kept = DeviceClipboard.fitting(offered, limit: try XCTUnwrap(entry["max_items"] as? Int))
            XCTAssertEqual(kept, try XCTUnwrap(entry["kept"] as? [Int]).map { offered[$0] }, name)
            let content = try DeviceMessage.clipboardResponse(request: asked, .items(kept)).encoded()
            XCTAssertEqual(content.count, entry["plaintext_length"] as? Int, name)
            XCTAssertEqual(Data(SHA256.hash(data: content)), try hex(entry["plaintext_sha256"]), name)
            XCTAssertLessThanOrEqual(content.count, DeviceClipboard.maximumContentBytes, name)
        }
        // By this platform's count, as for a text that is sent: 20,000 characters.
        let long = String(repeating: "字", count: 20_001)
        XCTAssertLessThan(long.utf8.count, DeviceMessage.maximumTextBytes)
        XCTAssertEqual(DeviceClipboard.fitting([.init(text: long), .init(text: "甲")], limit: 10).map(\.text), ["甲"])
        XCTAssertEqual(DeviceClipboard.fitting([.init(text: String(long.dropLast()))], limit: 10).count, 1)
    }

    func testNothingOfItPrints() {
        let item = DeviceClipboardItem(text: "口令 hunter2", copiedAt: Date())
        let message = DeviceMessage.clipboardResponse(request: Data(count: 16), .items([item]))
        var dumped = ""
        dump([item], to: &dumped)
        dump(message, to: &dumped)
        for printed in ["\(item)", String(reflecting: item), "\([item])", "\(message)", "\(DeviceClipboardAnswer.items([item]))", dumped] {
            XCTAssertFalse(printed.contains("hunter2"), printed)
        }
        let report = DeviceClipboardReport(id: "Ab3dE9xQ", deviceName: "我的 iPhone", count: 3, refusal: nil, wasSent: true)
        XCTAssertEqual(report.logLine, "clipboard-fetch id=Ab3dE9xQ count=3")
        XCTAssertEqual(DeviceClipboardReport(id: "Ab3dE9xQ", deviceName: "我的 iPhone", count: 0, refusal: .off, wasSent: true).logLine, "clipboard-fetch id=Ab3dE9xQ refused=off")
        XCTAssertFalse(report.logLine.contains("iPhone"))
    }

    // MARK: A phone and a computer

    private func devices(_ clipboard: TestClipboard?, phonePace: TimeInterval = 0.25, macPace: TimeInterval = 0.03, listening: Bool = true) async throws
        -> (MemoryDeviceCloud, mac: TestDevice, phone: TestDevice) {
        let cloud = MemoryDeviceCloud()
        let mac = TestDevice(cloud, .macos, "测试 Mac", clipboard: clipboard, pace: macPace), phone = TestDevice(cloud, .ios, "测试 iPhone", pace: phonePace)
        try await pair(mac, phone)
        mac.clock.stop()
        phone.clock.stop()
        if listening { await mac.link.start() }
        addTeardownBlock { await mac.link.stop() }
        return (cloud, mac, phone)
    }

    private func failure(_ body: () async throws -> [DeviceClipboardItem], file: StaticString = #filePath, line: UInt = #line) async -> DeviceClipboardFailure? {
        do {
            let items = try await body()
            XCTFail("got \(items.count) texts", file: file, line: line)
            return nil
        } catch {
            return error as? DeviceClipboardFailure
        }
    }

    func testOffUnlessTheUserTurnedItOn() async throws {
        let clipboard = TestClipboard(allowed: false, ["不该给出去"])
        let (cloud, mac, phone) = try await devices(clipboard)
        let refused = await failure { try await phone.link.requestClipboard(from: try mac.id()) }
        XCTAssertEqual(refused, .off)
        XCTAssertEqual(clipboard.requests, [], "the clipboard is not even read")
        XCTAssertEqual(clipboard.reports.map(\.refusal), [.off])
        XCTAssertEqual(clipboard.reports.map(\.count), [0])
        let seen = await cloud.sent
        XCTAssertFalse(seen.contains { $0.range(of: Data("不该给出去".utf8)) != nil })
    }

    func testTextsComeBackInOrderAndNothingIsKept() async throws {
        let now = Date(timeIntervalSince1970: 1_800_000_000)
        let clipboard = TestClipboard()
        clipboard.set([.init(text: "现在的剪贴板", copiedAt: nil), .init(text: " \n"), .init(text: "历史一", copiedAt: now), .init(text: "现在的剪贴板"), .init(text: "历史二", copiedAt: now - 60)])
        let (cloud, mac, phone) = try await devices(clipboard)
        let before = await cloud.sent.count
        let items = try await phone.link.requestClipboard(from: mac.id())
        XCTAssertEqual(items.map(\.text), ["现在的剪贴板", "历史一", "历史二"])
        XCTAssertEqual(items.map(\.copiedAt), [nil, now, now - 60])
        XCTAssertEqual(clipboard.requests.map(\.limit), [10])
        XCTAssertEqual(clipboard.requests.map(\.deviceName), ["测试 iPhone"])
        XCTAssertEqual(clipboard.requests.map(\.device), [try phone.id()])
        XCTAssertEqual(clipboard.reports, [DeviceClipboardReport(id: clipboard.reports[0].id, deviceName: "测试 iPhone", count: 3, refusal: nil, wasSent: true)])
        XCTAssertEqual(clipboard.reports[0].id.count, 8)

        // One request, one answer, both gone from the service, and no text anywhere but in memory.
        try await rest(mac, phone)
        let sent = await cloud.sent
        XCTAssertEqual(sent.count, before + 2)
        for text in ["现在的剪贴板", "历史一", "历史二"] { XCTAssertFalse(sent.contains { $0.range(of: Data(text.utf8)) != nil }) }
        for device in [mac, phone] {
            try device.assertFilesDoNotContain(["剪贴板", "历史"])
            XCTAssertEqual(try device.storage.clipboardAsks(now: UInt64(Date().timeIntervalSince1970)), [])
        }
        let macOutbox = try mac.storage.outbox().entries.count, phoneOutbox = try phone.storage.outbox().entries.count
        XCTAssertEqual([macOutbox, phoneOutbox], [0, 0], "neither is ever queued")
        try await eventually { try await cloud.waiting[phone.id()]?.isEmpty ?? true }

        // Fewer when fewer are asked for.
        try await Task.sleep(nanoseconds: 60_000_000)
        let one = try await phone.link.requestClipboard(from: mac.id(), limit: 1)
        XCTAssertEqual(one.map(\.text), ["现在的剪贴板"])
        XCTAssertEqual(clipboard.requests.map(\.limit), [10, 1])
    }

    func testAnEmptyClipboardIsAnAnswer() async throws {
        let clipboard = TestClipboard(["", "\t"])
        let (_, mac, phone) = try await devices(clipboard)
        let items = try await phone.link.requestClipboard(from: mac.id())
        XCTAssertEqual(items, [])
        XCTAssertEqual(clipboard.reports.map(\.count), [0])
        XCTAssertEqual(clipboard.reports.map(\.refusal), [nil])
    }

    func testAClipboardThatCannotBeReadNow() async throws {
        let clipboard = TestClipboard(nil)
        let (_, mac, phone) = try await devices(clipboard)
        let refused = await failure { try await phone.link.requestClipboard(from: try mac.id()) }
        XCTAssertEqual(refused, .unavailable)
        XCTAssertEqual(clipboard.reports.map(\.refusal), [.unavailable])
    }

    func testADeviceWithoutAClipboardSaysSo() async throws {
        let (_, mac, phone) = try await devices(nil)
        let refused = await failure { try await phone.link.requestClipboard(from: try mac.id()) }
        XCTAssertEqual(refused, .notPaired)
        // And a phone is never asked: it is no computer.
        let other = await failure { try await mac.link.requestClipboard(from: try phone.id()) }
        XCTAssertEqual(other, .unknownComputer)
    }

    func testAComputerDoesNotGiveItToAnotherComputer() async throws {
        let clipboard = TestClipboard(["只给手机"])
        let cloud = MemoryDeviceCloud()
        let mac = TestDevice(cloud, .macos, "测试 Mac", clipboard: clipboard), linux = TestDevice(cloud, .linux, "另一台电脑", pace: 0.25)
        try await pair(mac, linux)
        await mac.link.start()
        let refused = await failure { try await linux.link.requestClipboard(from: try mac.id()) }
        await mac.link.stop()
        XCTAssertEqual(refused, .notPaired)
        XCTAssertEqual(clipboard.requests, [])
        XCTAssertEqual(clipboard.reports.map(\.refusal), [.notPaired])
    }

    func testADeviceThatIsNotPairedGetsNoAnswerAtAll() async throws {
        let clipboard = TestClipboard(["不给陌生设备"])
        let (cloud, mac, phone) = try await devices(clipboard)
        let stranger = TestDevice(cloud, .ios, "别人的手机")
        try await stranger.link.register()
        let request = try DeviceEnvelope.seal(.clipboardRequest(limit: 10), from: stranger.identity(), to: mac.ownRecord(), now: Date())
        let before = await cloud.sent.count
        await cloud.inject(request.bytes, to: try mac.id(), from: try stranger.id())
        await mac.link.refresh()
        try await rest(mac)
        let after = await cloud.sent.count
        XCTAssertEqual(after, before, "nothing goes out")
        XCTAssertEqual(clipboard.requests, [])
        XCTAssertEqual(clipboard.reports, [])
        // Nor does it ask a computer it does not know itself.
        let unknown = await failure { try await stranger.link.requestClipboard(from: try mac.id()) }
        XCTAssertEqual(unknown, .unknownComputer)
        let still = await cloud.sent.count
        XCTAssertEqual(still, before)

        // A phone that was removed is as unknown as one that never was there.
        let phoneID = try phone.id(), macRecord = try mac.ownRecord(), phoneIdentity = try phone.identity()
        await mac.link.remove(phoneID)
        try await rest(mac)
        let removed = try DeviceEnvelope.seal(.clipboardRequest(limit: 10), from: phoneIdentity, to: macRecord, now: Date())
        let sentBefore = await cloud.sent.count
        await cloud.inject(removed.bytes, to: try mac.id(), from: phoneID)
        await mac.link.refresh()
        try await rest(mac)
        let sentAfter = await cloud.sent.count
        XCTAssertEqual(sentAfter, sentBefore)
        XCTAssertEqual(clipboard.requests, [])
        XCTAssertEqual(clipboard.reports, [])
    }

    func testOncePerTwoSecondsForEachPhone() async throws {
        let clipboard = TestClipboard(["甲"])
        // The computer's pace is what its two seconds are counted in.
        let (_, mac, phone) = try await devices(clipboard, macPace: 0.6)
        let first = try await phone.link.requestClipboard(from: mac.id())
        XCTAssertEqual(first.map(\.text), ["甲"])
        let second = await failure { try await phone.link.requestClipboard(from: try mac.id()) }
        XCTAssertEqual(second, .busy)
        XCTAssertEqual(clipboard.requests.count, 1, "not read for the one that came too soon")
        XCTAssertEqual(clipboard.reports.map(\.refusal), [nil, .busy])
        try await Task.sleep(nanoseconds: 700_000_000)
        let third = try await phone.link.requestClipboard(from: mac.id())
        XCTAssertEqual(third.map(\.text), ["甲"])
        // Off is said before busy: that is what the user has to know.
        clipboard.set(allowed: false)
        let fourth = await failure { try await phone.link.requestClipboard(from: try mac.id()) }
        XCTAssertEqual(fourth, .off)
    }

    func testAnOldRequestGetsNoTexts() async throws {
        let clipboard = TestClipboard(["甲"])
        let (cloud, mac, phone) = try await devices(clipboard)
        // By the computer's clock the request was made more than two minutes ago.
        mac.clock.offset = 125
        let late = await failure { try await phone.link.requestClipboard(from: try mac.id()) }
        XCTAssertEqual(late, .stale)
        XCTAssertEqual(clipboard.requests, [])
        mac.clock.offset = 115
        let before = await cloud.sent.count
        let fresh = try await phone.link.requestClipboard(from: mac.id())
        XCTAssertEqual(fresh.map(\.text), ["甲"])
        try await rest(mac, phone)

        // The same request again, as a service could send it: within the hour it is dropped, later
        // it is old. It never gets the clipboard a second time.
        let request = await cloud.sent[before], sent = await cloud.sent.count
        await cloud.inject(request, to: try mac.id(), from: try phone.id())
        await mac.link.refresh()
        try await rest(mac)
        var count = await cloud.sent.count
        XCTAssertEqual(count, sent, "\(clipboard.reports.map(\.logLine))")
        XCTAssertEqual(clipboard.requests.count, 1)
        mac.clock.offset = 2 * 3_600
        await cloud.inject(request, to: try mac.id(), from: try phone.id())
        await mac.link.refresh()
        try await rest(mac)
        count = await cloud.sent.count
        XCTAssertEqual(count, sent + 1, "told that it is old")
        XCTAssertEqual(clipboard.requests.count, 1)
        XCTAssertEqual(clipboard.reports.last?.refusal, .stale)
    }

    func testAPhoneWhoseClockIsBehindHearsThatFromTheService() async throws {
        let clipboard = TestClipboard(["甲"])
        let (_, mac, phone) = try await devices(clipboard)
        phone.clock.offset = -300
        let refused = await failure { try await phone.link.requestClipboard(from: try mac.id()) }
        XCTAssertEqual(refused, .service(.expired))
        XCTAssertEqual(clipboard.requests, [])
        XCTAssertEqual(try phone.storage.clipboardAsks(now: UInt64(Date().timeIntervalSince1970) - 300), [])
    }

    func testNoAnswerInTimeAndALateOneIsDropped() async throws {
        let clipboard = TestClipboard(["来晚了"])
        let (cloud, mac, phone) = try await devices(clipboard, phonePace: 0.05, listening: false)
        let start = Date()
        let none = await failure { try await phone.link.requestClipboard(from: try mac.id()) }
        XCTAssertEqual(none, .noAnswer)
        XCTAssertLessThan(Date().timeIntervalSince(start), 2)
        XCTAssertGreaterThanOrEqual(Date().timeIntervalSince(start), 0.2)
        // The computer was asleep. It answers when it wakes up; nobody is waiting any more.
        await mac.link.refresh()
        try await rest(mac)
        XCTAssertEqual(clipboard.reports.map(\.count), [1])
        await phone.link.refresh()
        try await rest(phone)
        let waiting = await cloud.waiting[try phone.id()]?.count ?? 0
        XCTAssertEqual(waiting, 0, "dropped and acknowledged")
        try phone.assertFilesDoNotContain(["来晚了"])
        // And the next one works.
        await mac.link.start()
        let phoneLink = phone.link
        try await eventually {
            (try? await phoneLink.requestClipboard(from: mac.id()))?.map(\.text) == ["来晚了"]
        }
    }

    func testOneRequestAtATimeForAComputer() async throws {
        let clipboard = TestClipboard(["甲"])
        let (_, mac, phone) = try await devices(clipboard, phonePace: 0.1, listening: false)
        let macID = try mac.id(), link = phone.link
        let first = Task { try await link.requestClipboard(from: macID) }
        try await eventually { await link.clipboardAsking.contains(macID) }
        let second = await failure { try await link.requestClipboard(from: macID) }
        XCTAssertEqual(second, .pending)
        do {
            _ = try await first.value
            XCTFail("nobody answered")
        } catch {
            XCTAssertEqual(error as? DeviceClipboardFailure, .noAnswer)
        }
    }

    func testAnOlderComputerSaysThatItNeedsAnUpdate() async throws {
        // A version that does not know the request refuses it as unsupported: that is what all
        // five platforms do today with a kind they do not know.
        let (cloud, mac, phone) = try await devices(TestClipboard(["甲"]), listening: false)
        let macID = try mac.id(), phoneID = try phone.id(), link = phone.link
        let asking = Task { try await link.requestClipboard(from: macID) }
        try await eventually { await !(cloud.waiting[macID] ?? []).isEmpty }
        let request = try await XCTUnwrapAsync(await cloud.waiting[macID]?.last?.id)
        let receipt = try DeviceEnvelope.seal(.receipt(message: request, .rejected(.unsupported)), from: mac.identity(), to: phone.ownRecord(), now: Date())
        await cloud.inject(receipt.bytes, to: phoneID, from: macID)
        do {
            _ = try await asking.value
            XCTFail("an old computer gives nothing")
        } catch {
            XCTAssertEqual(error as? DeviceClipboardFailure, .needsUpdate)
        }
    }

    func testTodaysReceiversRefuseAnUnknownKindWithoutShowingIt() async throws {
        // What stands in for an older version: a kind that this one does not know either.
        let (cloud, mac, phone) = try await devices(TestClipboard(["甲"]), listening: false)
        var content = Data([200]) + Data("anything".utf8)
        content.append(Data(count: 256 - content.count))
        let id = DeviceRandom.bytes(16), created = UInt64(Date().timeIntervalSince1970)
        let unknown = try DeviceEnvelope.seal(plaintext: content, from: phone.identity(), to: mac.ownRecord(), id: id, createdAt: created,
                                              expiresAt: created + 7 * 86_400, ephemeral: .init())
        await cloud.inject(unknown.bytes, to: try mac.id(), from: try phone.id())
        await mac.link.refresh()
        try await rest(mac)
        let shown = await mac.inbox.texts
        XCTAssertEqual(shown, [], "nothing reaches the user")
        let answers = try await XCTUnwrapAsync(await cloud.waiting[try phone.id()]).map { waiting in
            try DeviceEnvelope.authenticate(waiting.bytes, recipient: phone.id(), sender: { _ in try? mac.ownRecord() }, now: Date()).open(as: phone.identity())
        }
        XCTAssertEqual(answers.filter { $0 != .hello }, [.receipt(message: id, .rejected(.unsupported))])
    }

    func testTheOtherProcessLeavesTheAnswerAlone() async throws {
        let clipboard = TestClipboard(["给键盘的"])
        let (cloud, mac, phone) = try await devices(clipboard, listening: false)
        let macID = try mac.id(), phoneID = try phone.id()
        // The keyboard asked. Its request is noted where the app can see it.
        let id = DeviceRandom.bytes(16), clock = await phone.link.clock
        try phone.storage.setClipboardAsk(id, isOpen: true, now: clock)
        let answer = try DeviceEnvelope.seal(.clipboardResponse(request: id, .items([.init(text: "给键盘的")])), from: mac.identity(), to: phone.ownRecord(), now: Date())
        await phone.link.refresh()
        try await rest(phone)
        let base = await cloud.waiting[phoneID]?.count ?? 0
        XCTAssertEqual(base, 0)
        await cloud.inject(answer.bytes, to: phoneID, from: macID)
        await phone.link.refresh()
        try await rest(phone)
        var waiting = await cloud.waiting[phoneID]?.count ?? 0
        XCTAssertEqual(waiting, 1, "the app does not take what the keyboard waits for")
        // The same for an old computer's receipt.
        let receipt = try DeviceEnvelope.seal(.receipt(message: id, .rejected(.unsupported)), from: mac.identity(), to: phone.ownRecord(), now: Date())
        await cloud.inject(receipt.bytes, to: phoneID, from: macID)
        await phone.link.refresh()
        try await rest(phone)
        waiting = await cloud.waiting[phoneID]?.count ?? 0
        XCTAssertEqual(waiting, 2)
        // The keyboard is done, or gone for half a minute: then it is nobody's, and dropped.
        try phone.storage.setClipboardAsk(id, isOpen: false, now: clock)
        await phone.link.refresh()
        try await rest(phone)
        waiting = await cloud.waiting[phoneID]?.count ?? 0
        XCTAssertEqual(waiting, 0)
        try phone.assertFilesDoNotContain(["给键盘的"])
        try phone.storage.setClipboardAsk(id, isOpen: true, now: clock)
        XCTAssertEqual(try phone.storage.clipboardAsks(now: clock + 30), [id])
        XCTAssertEqual(try phone.storage.clipboardAsks(now: clock + 31), [])
        XCTAssertEqual(try phone.storage.clipboardAsks(now: clock - 1), [], "from a clock that was put right")

        // For real: the keyboard asks, the computer answers, and the app looks first.
        let keyboard = phone.sameDevice(), keyboardLink = keyboard.link
        let asking = Task { try await keyboardLink.requestClipboard(from: macID) }
        try await eventually { await !(cloud.waiting[macID] ?? []).isEmpty }
        await mac.link.refresh()
        await phone.link.refresh()
        let items = try await asking.value
        XCTAssertEqual(items.map(\.text), ["给键盘的"])
    }

    func testOnlyTheComputerThatWasAskedCanAnswer() async throws {
        let (cloud, mac, phone) = try await devices(TestClipboard(["甲"]), phonePace: 0.1, listening: false)
        let other = TestDevice(cloud, .windows, "另一台电脑")
        try await pair(other, phone)
        let macID = try mac.id(), phoneID = try phone.id(), link = phone.link
        let asking = Task { try await link.requestClipboard(from: macID) }
        try await eventually { await !(cloud.waiting[macID] ?? []).isEmpty }
        let request = try await XCTUnwrapAsync(await cloud.waiting[macID]?.last?.id)
        let forged = try DeviceEnvelope.seal(.clipboardResponse(request: request, .items([.init(text: "别的电脑塞进来的")])), from: other.identity(), to: phone.ownRecord(), now: Date())
        await cloud.inject(forged.bytes, to: phoneID, from: try other.id())
        do {
            _ = try await asking.value
            XCTFail("taken from a computer that was not asked")
        } catch {
            XCTAssertEqual(error as? DeviceClipboardFailure, .noAnswer)
        }
    }

    func testMembersOnlyAsTheServiceSays() async throws {
        let clipboard = TestClipboard(["甲"])
        let (cloud, mac, phone) = try await devices(clipboard)
        await cloud.setMember(false)
        let refused = await failure { try await phone.link.requestClipboard(from: try mac.id()) }
        XCTAssertEqual(refused, .membership)
        XCTAssertEqual(clipboard.requests, [])
        await cloud.setMember(true)
        await cloud.setOffline(true)
        let offline = await failure { try await phone.link.requestClipboard(from: try mac.id()) }
        XCTAssertEqual(offline, .service(.offline))
        await cloud.setOffline(false)
    }

    func testWhatThePhoneSays() {
        XCTAssertEqual(DeviceLinkText.clipboard(.noAnswer, chinese: true), "电脑没有回应")
        XCTAssertEqual(DeviceLinkText.clipboard(.off, chinese: true), "这台电脑没有打开“允许手机取剪贴板”")
        XCTAssertEqual(DeviceLinkText.clipboard(.membership, chinese: true), DeviceLinkText.membersOnly(chinese: true))
        XCTAssertEqual(DeviceLinkText.clipboardSwitch(chinese: true), "允许我的手机取这台电脑的剪贴板")
        XCTAssertEqual(DeviceLinkText.clipboardFetched(by: "我的 iPhone", chinese: true), "手机「我的 iPhone」取了剪贴板")
        let all: [DeviceClipboardFailure] = [.off, .notPaired, .busy, .stale, .unavailable, .refused, .needsUpdate, .noAnswer, .signedOut, .membership,
                                             .unknownComputer, .pending, .storage, .service(.offline)]
        for chinese in [true, false] { XCTAssertEqual(Set(all.map { DeviceLinkText.clipboard($0, chinese: chinese) }).count, all.count) }
    }
}
