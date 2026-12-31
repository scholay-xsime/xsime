import CryptoKit
import XCTest
@testable import RimesCore

/// Two or three devices of one account over a service in memory: pairing, texts, removal.
final class DeviceLinkTests: XCTestCase {
    // MARK: Pairing

    func testPairingAndTextsBothWays() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        let macState = await mac.link.currentState, phoneState = await phone.link.currentState
        XCTAssertEqual(macState.devices.map(\.name), ["测试 iPhone"])
        XCTAssertEqual(macState.devices.map(\.status), [.paired])
        XCTAssertEqual(macState.phones.count, 1)
        XCTAssertEqual(phoneState.devices.map(\.platform), [.macos])

        let sent = try await phone.link.send("你好，Mac 👋", title: "标题", to: mac.id())
        XCTAssertEqual(sent.state, .sent)
        await mac.link.refresh()
        let received = await mac.inbox.texts
        XCTAssertEqual(received.map(\.text), ["你好，Mac 👋"])
        XCTAssertEqual(received.map(\.title), ["标题"])
        XCTAssertEqual(received.map(\.deviceName), ["测试 iPhone"])
        XCTAssertEqual(received.first?.device, try phone.id())
        await phone.link.refresh()
        let delivered = await phone.link.currentState.transfers.map(\.state)
        XCTAssertEqual(delivered, [.delivered])

        try await mac.link.send("回一条", to: phone.id())
        await phone.link.refresh()
        let back = await phone.inbox.texts.map(\.text)
        XCTAssertEqual(back, ["回一条"])

        // Nothing is left at the service, and nothing it saw contains a text.
        let waiting = await cloud.waiting.values.map(\.count).reduce(0, +), seen = await cloud.sent
        XCTAssertEqual(waiting, 1, "only the receipt of the last text")
        for text in ["你好，Mac", "标题", "回一条"] { XCTAssertFalse(seen.contains { $0.range(of: Data(text.utf8)) != nil }) }
        for device in [mac, phone] { try device.assertFilesDoNotContain(["你好", "标题", "回一条"]) }
    }

    func testTheUserHasToAllowIt() async throws {
        let cloud = MemoryDeviceCloud(), mac = TestDevice(cloud, .macos, "Mac"), phone = TestDevice(cloud, .ios, "手机")
        let code = try await mac.showCode()
        await phone.link.scan(code)
        try await eventually { await mac.link.currentState.pairing == .asking(name: "手机", platform: .ios) }
        let before = await mac.link.currentState.devices
        XCTAssertEqual(before, [])
        await mac.link.declinePairing()
        try await eventually { await phone.link.currentState.pairing == .failed(.declined) }
        let devices = await [mac.link.currentState.devices, phone.link.currentState.devices]
        XCTAssertEqual(devices, [[], []])
        // The code is used up.
        await phone.link.scan(code)
        try await Task.sleep(nanoseconds: 200_000_000)
        let state = await mac.link.currentState.pairing
        XCTAssertEqual(state, .idle)
        await phone.link.closePairing()
    }

    func testNothingIsSentToAPhoneThatHasNotConfirmed() async throws {
        let cloud = MemoryDeviceCloud(), mac = TestDevice(cloud, .macos, "Mac"), phone = TestDevice(cloud, .ios, "手机")
        await phone.link.scan(try await mac.showCode())
        try await eventually { await mac.link.currentState.pairing == .asking(name: "手机", platform: .ios) }
        await phone.link.closePairing()
        await mac.link.allowPairing()
        let state = await mac.link.currentState
        XCTAssertEqual(state.devices.map(\.status), [.waiting])
        XCTAssertEqual(state.phones, [])
        let before = await cloud.sent.count
        do {
            try await mac.link.send("给谁？", to: phone.id())
            XCTFail("sent before the phone confirmed")
        } catch {
            XCTAssertEqual(error as? DeviceSendError, .notConfirmed)
        }
        let after = await cloud.sent.count
        XCTAssertEqual(before, after)
        await mac.link.closePairing()
    }

    func testASecondDeviceWithTheSameCodeUndoesThePairing() async throws {
        let cloud = MemoryDeviceCloud(), mac = TestDevice(cloud, .macos, "Mac"), phone = TestDevice(cloud, .ios, "手机"), other = TestDevice(cloud, .ios, "别人的")
        let code = try await mac.showCode()
        await phone.link.scan(code)
        try await eventually { await mac.link.currentState.pairing == .asking(name: "手机", platform: .ios) }
        await mac.link.allowPairing()
        try await eventually { await mac.link.currentState.pairing == .paired(name: "手机") }
        await mac.link.closePairing()
        await other.link.scan(code)
        await mac.link.refresh()
        try await eventually { await mac.link.currentState.pairing == .failed(.codeSeenElsewhere) }
        var devices = await mac.link.currentState.devices
        XCTAssertEqual(devices, [])
        // Undone, and not removed: the phone that was allowed may well be the user's own.
        XCTAssertEqual(try mac.vault().removed, [])
        XCTAssertEqual(try mac.vault().removalsToReport, [])
        // Both hear why, also the one that had been told yes.
        try await eventually { await other.link.currentState.pairing == .failed(.codeSeenElsewhere) }
        await phone.link.closePairing()
        await phone.link.refresh()
        let state = await phone.link.currentState.pairing
        devices = await phone.link.currentState.devices
        XCTAssertEqual(state, .failed(.codeSeenElsewhere))
        XCTAssertEqual(devices, [], "the phone does not go on trusting the computer")
        let removed = await cloud.removed, registered = await cloud.devices.count
        XCTAssertEqual(removed, [])
        XCTAssertEqual(registered, 3, "all of them stay in the account")
        try await pair(mac, phone)
    }

    /// The phone listens for that as long as the code would have been good, and no longer.
    func testAPairingCanBeTakenBackForFiveMinutes() throws {
        let mac = DeviceIdentity(), phone = DeviceIdentity(), now = Date(), start = ContinuousClock.now
        let macRecord = try DeviceRecord(identity: mac, platform: .macos, name: "Mac", sequence: 1)
        var host = PairingHost(identity: mac, record: macRecord, started: start)
        let guest = try PairingGuest(scanned: host.code.text, identity: phone, record: DeviceRecord(identity: phone, platform: .ios, name: "手机", sequence: 1), now: now, started: start)
        _ = try host.receive(guest.request, stored: { _ in nil }, removed: [], now: now, at: start)
        let yes = try host.allow(now: now).answer
        XCTAssertEqual(host.allowed, phone.id)
        let paired = guest.accepted(at: start.advanced(by: .seconds(200)))
        let (device, no) = try host.decline(.codeSeen, now: now)
        XCTAssertEqual(device, phone.id)
        XCTAssertNil(host.allowed)
        XCTAssertEqual(paired.receive(no, stored: { _ in macRecord }, at: start.advanced(by: .seconds(499))), .declined(.codeSeen))
        XCTAssertEqual(paired.receive(no, stored: { _ in macRecord }, at: start.advanced(by: .seconds(500))), .ignored(.expired))
        // Whoever missed it asks again, and no longer gets the yes.
        XCTAssertEqual(try host.receive(guest.request, stored: { _ in nil }, removed: [], now: now, at: start), .answer(no, to: phone.id))
        XCTAssertNotEqual(yes, no)
        XCTAssertThrowsError(try host.decline(now: now), "once is enough")
        XCTAssertThrowsError(try host.allow(now: now))
    }

    func testASecondDeviceBeforeTheAnswerCancelsThePairing() async throws {
        let cloud = MemoryDeviceCloud(), mac = TestDevice(cloud, .macos, "Mac"), phone = TestDevice(cloud, .ios, "手机"), other = TestDevice(cloud, .ios, "别人的")
        let code = try await mac.showCode()
        await other.link.scan(code)
        try await eventually { await mac.link.currentState.pairing == .asking(name: "别人的", platform: .ios) }
        await phone.link.scan(code)
        try await eventually { await mac.link.currentState.pairing == .failed(.codeSeenElsewhere) }
        await mac.link.allowPairing()
        let devices = await mac.link.currentState.devices
        XCTAssertEqual(devices, [], "allowing after that does nothing")
        for guest in [other, phone] { try await eventually { await guest.link.currentState.pairing == .failed(.codeSeenElsewhere) } }
    }

    /// A phone that has not answered may be removed from the list. Nobody else has heard of it, so
    /// nobody has to be told, and it may be paired again.
    func testTakingBackAPhoneThatHasNotAnswered() async throws {
        let (cloud, mac, friend) = try await pairedDevices(), phone = TestDevice(cloud, .ios, "手机")
        await phone.link.scan(try await mac.showCode())
        try await eventually { await mac.link.currentState.pairing == .asking(name: "手机", platform: .ios) }
        // Its hello is lost, so the computer still waits for it.
        phone.connection.loseSends(true)
        await mac.link.allowPairing()
        await mac.link.closePairing()
        try await eventually { await phone.link.currentState.pairing == .paired(name: "测试 Mac") }
        await phone.link.closePairing()
        try await rest(mac, phone)
        let id = try phone.id()
        XCTAssertEqual(try mac.vault().peer(id)?.confirmed, false)
        await mac.link.remove(id)
        let vault = try mac.vault(), removed = await cloud.removed, registered = await cloud.devices[id]
        XCTAssertNil(vault.peer(id))
        XCTAssertEqual(vault.removed, [])
        XCTAssertEqual(vault.notices, [])
        XCTAssertEqual(vault.removalsToReport, [])
        XCTAssertEqual(removed, [])
        XCTAssertNotNil(registered, "it stays signed in")

        // The phone is told as well, and does not go on trusting the computer.
        await phone.link.refresh()
        let state = await phone.link.currentState
        XCTAssertEqual(state.devices, [])
        XCTAssertEqual(state.pairing, .failed(.declined))
        XCTAssertNotNil(try mac.vault().peer(friend.id()))
        phone.connection.loseSends(false)
        try await pair(mac, phone)
    }

    /// Somebody who is not there must not leave the phone waiting, nor the question open.
    func testAQuestionNobodyAnswersIsANo() async throws {
        let cloud = MemoryDeviceCloud(), mac = TestDevice(cloud, .macos, "Mac"), phone = TestDevice(cloud, .ios, "手机")
        await phone.link.scan(try await mac.showCode())
        try await eventually { await mac.link.currentState.pairing == .asking(name: "手机", platform: .ios) }
        try await eventually { await mac.link.currentState.pairing == .failed(.expired) }
        try await eventually { await phone.link.currentState.pairing == .failed(.declined) }
        await mac.link.allowPairing()
        let devices = await mac.link.currentState.devices
        XCTAssertEqual(devices, [])

        // Closing the page, or showing another code, while the question is open is a no too.
        for shows in [false, true] {
            await phone.link.scan(try await mac.showCode())
            try await eventually { await mac.link.currentState.pairing == .asking(name: "手机", platform: .ios) }
            if shows { await mac.link.showCode() } else { await mac.link.closePairing() }
            try await eventually { await phone.link.currentState.pairing == .failed(.declined) }
            await mac.link.closePairing()
        }
        // And a code that is not shown any more is no good.
        let code = try await mac.showCode()
        await mac.link.closePairing()
        await phone.link.scan(code)
        await mac.link.refresh()
        let pairing = await mac.link.currentState.pairing
        XCTAssertEqual(pairing, .idle)
        await phone.link.closePairing()
    }

    func testPairingFailures() async throws {
        let cloud = MemoryDeviceCloud(), mac = TestDevice(cloud, .macos, "Mac"), phone = TestDevice(cloud, .ios, "手机")
        await phone.link.scan("https://xsime.com")
        var state = await phone.link.currentState.pairing
        XCTAssertEqual(state, .failed(.notACode))
        XCTAssertNil(try phone.storage.vault(), "a wrong picture does not make a device")

        // A computer in another account.
        let elsewhere = TestDevice(MemoryDeviceCloud(), .macos, "Mac")
        await phone.link.scan(try await elsewhere.showCode())
        state = await phone.link.currentState.pairing
        XCTAssertEqual(state, .failed(.otherAccount))

        // Clocks that are too far apart, whichever of them is wrong, by an hour or a month.
        for (ofPhone, ofMac) in [3_600, -3_600, 30 * 86_400, -30 * 86_400].flatMap({ [($0, 0), (0, $0)] }) {
            phone.clock.offset = TimeInterval(ofPhone)
            mac.clock.offset = TimeInterval(ofMac)
            await phone.link.scan(try await mac.showCode())
            try await eventually { await phone.link.currentState.pairing == .failed(.clocksDiffer) }
            state = await mac.link.currentState.pairing
            XCTAssertEqual(state, .failed(.clocksDiffer))
        }
        phone.clock.offset = 0
        mac.clock.offset = 0

        // Members only.
        await cloud.setMember(false)
        await mac.link.showCode()
        state = await mac.link.currentState.pairing
        XCTAssertEqual(state, .failed(.service(.membership)))
        await elsewhere.link.closePairing()
    }

    func testACodeExpires() async throws {
        let mac = DeviceIdentity(), phone = DeviceIdentity(), now = Date()
        let macRecord = try DeviceRecord(identity: mac, platform: .macos, name: "Mac", sequence: 1)
        let phoneRecord = try DeviceRecord(identity: phone, platform: .ios, name: "手机", sequence: 1)
        let start = ContinuousClock.now
        var host = PairingHost(identity: mac, record: macRecord, started: start)
        let guest = try PairingGuest(scanned: host.code.text, identity: phone, record: phoneRecord, now: now, started: start)
        XCTAssertEqual(try host.receive(guest.request, stored: { _ in nil }, removed: [], now: now, at: start.advanced(by: .seconds(300))), .ignored(.expired))
        XCTAssertEqual(try host.receive(guest.request, stored: { _ in nil }, removed: [], now: now, at: start.advanced(by: .seconds(299))), .ask(name: "手机", platform: .ios))
        let (device, answer) = try host.allow(now: now)
        XCTAssertEqual(device, phoneRecord)
        XCTAssertEqual(guest.receive(answer, stored: { _ in nil }, at: start.advanced(by: .seconds(300))), .ignored(.expired))
        XCTAssertEqual(guest.receive(answer, stored: { _ in nil }, at: start.advanced(by: .seconds(299))), .accepted(macRecord))
        // The same request gets the same answer, another one from the same phone gets none.
        XCTAssertEqual(try host.receive(guest.request, stored: { _ in nil }, removed: [], now: now, at: start), .answer(answer, to: phone.id))
        let again = try PairingGuest(scanned: host.code.text, identity: phone, record: phoneRecord, now: now.addingTimeInterval(1))
        XCTAssertEqual(try host.receive(again.request, stored: { _ in nil }, removed: [], now: now, at: start), .ignored(.replayed))
    }

    /// Two came with one code: both get a no, and the same no when they ask again.
    func testBothWhoCameWithOneCodeAreRefused() throws {
        let mac = DeviceIdentity(), first = DeviceIdentity(), second = DeviceIdentity(), now = Date()
        for allows in [false, true] {
            var host = PairingHost(identity: mac, record: try DeviceRecord(identity: mac, platform: .macos, name: "Mac", sequence: 1))
            let guests = try [first, second].map { try PairingGuest(scanned: host.code.text, identity: $0, record: DeviceRecord(identity: $0, platform: .ios, name: "手机", sequence: 1), now: now) }
            _ = try host.receive(guests[0].request, stored: { _ in nil }, removed: [], now: now)
            if allows { _ = try host.allow(now: now) }
            guard case .conflict(let allowed, let refusals) = try host.receive(guests[1].request, stored: { _ in nil }, removed: [], now: now) else { return XCTFail("not noticed") }
            XCTAssertEqual(allowed, allows ? first.id : nil)
            XCTAssertEqual(refusals.map(\.device), [first.id, second.id])
            for (guest, refusal) in zip(guests, refusals) {
                XCTAssertEqual(guest.receive(refusal.answer, stored: { _ in nil }), .declined(.codeSeen))
                XCTAssertEqual(try host.receive(guest.request, stored: { _ in nil }, removed: [], now: now), .answer(refusal.answer, to: refusal.device))
            }
            XCTAssertNil(host.allowed)
            XCTAssertThrowsError(try host.allow(now: now))
        }
    }

    func testAPairedDeviceCannotComeBackWithOtherKeys() throws {
        let mac = DeviceIdentity(), phone = DeviceIdentity(), now = Date()
        let stored = try DeviceRecord(identity: phone, platform: .ios, name: "手机", sequence: 5)
        var host = PairingHost(identity: mac, record: try DeviceRecord(identity: mac, platform: .macos, name: "Mac", sequence: 1))
        let changed = try DeviceIdentity(signingSeed: phone.signing.rawRepresentation, agreementSeed: DeviceRandom.bytes(32))
        for (identity, sequence) in [(changed, UInt64(9)), (phone, 4)] {
            let guest = try PairingGuest(scanned: host.code.text, identity: identity, record: DeviceRecord(identity: identity, platform: .ios, name: "手机", sequence: sequence), now: now)
            XCTAssertEqual(try host.receive(guest.request, stored: { _ in stored }, removed: [], now: now), .ignored(.badRecord))
        }
    }

    // MARK: What is not taken

    func testOnlyPairedDevicesAreHeard() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        let stranger = TestDevice(cloud, .ios, "同账号的陌生设备")
        await stranger.link.loadDevices()
        let known = await mac.link.currentState
        XCTAssertFalse(known.devices.contains { $0.name == "同账号的陌生设备" })
        await mac.link.loadDevices()
        let unpaired = await mac.link.currentState.unpaired.map(\.name)
        XCTAssertEqual(unpaired, ["同账号的陌生设备"], "listed, not trusted")

        // The stranger knows the Mac's record from the service's list and seals to it properly.
        let record = try mac.ownRecord(), envelope = try DeviceEnvelope.seal(.text(title: "", text: "混进来"), from: stranger.identity(), to: record, now: Date())
        await cloud.inject(envelope.bytes, to: try mac.id(), from: try stranger.id())
        await mac.link.refresh()
        let texts = await mac.inbox.texts, waiting = await cloud.waiting[try mac.id()]?.count ?? 0
        XCTAssertEqual(texts, [])
        XCTAssertEqual(waiting, 0, "dropped, and gone from the service")
        let answered = await cloud.waiting[try stranger.id()]?.count ?? 0
        XCTAssertEqual(answered, 0, "a stranger gets no answer")
        do {
            try await stranger.link.send("x", to: mac.id())
            XCTFail("sent to a device that is not paired")
        } catch {
            XCTAssertEqual(error as? DeviceSendError, .notPaired)
        }
        _ = phone
    }

    func testReplaysAreDroppedAlsoAfterARestart() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        try await phone.link.send("一次", to: mac.id())
        let envelope = try await XCTUnwrapAsync(await cloud.sent.last)
        await mac.link.refresh()
        for _ in 0..<3 {
            await cloud.inject(envelope, to: try mac.id(), from: try phone.id())
            await mac.link.refresh()
        }
        let restarted = mac.restarted()
        await cloud.inject(envelope, to: try mac.id(), from: try phone.id())
        await restarted.link.refresh()
        let texts = await mac.inbox.texts + restarted.inbox.texts
        XCTAssertEqual(texts.map(\.text), ["一次"])
    }

    func testALostReplayLogDoesNotForgetWhatWasSeen() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        try await phone.link.send("一次", to: mac.id())
        let envelope = try await XCTUnwrapAsync(await cloud.sent.last)
        await mac.link.refresh()
        try FileManager.default.removeItem(at: mac.storage.directory.appendingPathComponent("seen-v1"))
        await cloud.inject(envelope, to: try mac.id(), from: try phone.id())
        await mac.link.refresh()
        var texts = await mac.inbox.texts.count
        XCTAssertEqual(texts, 1, "it may have been seen before the log was started")

        // One that is there and cannot be read now stops everything, and nothing is lost at the service.
        let file = mac.storage.directory.appendingPathComponent("seen-v1")
        try FileManager.default.removeItem(at: file)
        try FileManager.default.createDirectory(at: file, withIntermediateDirectories: false)
        try await phone.link.send("两次", to: mac.id())
        await mac.link.refresh()
        texts = await mac.inbox.texts.count
        let waiting = await cloud.waiting[try mac.id()]?.count, problem = await mac.link.currentState.problem
        XCTAssertEqual(texts, 1)
        XCTAssertEqual(waiting, 1)
        XCTAssertEqual(problem, .storage)
    }

    func testWhatWasSentBeforeTheFirstMessageArrivesIsTaken() async throws {
        let (_, mac, phone) = try await pairedDevices()
        try await mac.link.send("一小时前", to: phone.id())
        phone.clock.offset = 3_600
        await phone.link.refresh()
        let texts = await phone.inbox.texts.map(\.text)
        XCTAssertEqual(texts, ["一小时前"])
    }

    func testReplayLog() throws {
        func id(_ number: Int) -> Data { withUnsafeBytes(of: UInt64(number).bigEndian) { Data(count: 8) + Data($0) } }
        XCTAssertTrue(DeviceReplayLog(created: 0).covers(1), "made with the keys: nothing came before")
        var log = DeviceReplayLog(created: 1_000_000)
        XCTAssertFalse(log.covers(1_000_600), "a clock may run ten minutes ahead")
        XCTAssertTrue(log.covers(1_000_601))

        // Started while the clock ran ahead. Once that is put right, texts are not older than it for days.
        XCTAssertFalse(log.followClock(999_400), "within what clocks may differ")
        XCTAssertTrue(log.followClock(999_399))
        XCTAssertEqual(log.created, 999_399)

        log = DeviceReplayLog(created: 0)
        let device = DeviceIdentity().id
        log.record(id: id(0), expiry: 1_100_000, receipt: .accepted, answered: true, now: 1_000_000)
        log.record(id: id(5), expiry: 1_100_000, receipt: .rejected(.tooLarge), now: 1_000_000)
        log.record(id: id(6), expiry: 1_100_000, now: 1_000_000)
        XCTAssertTrue(log.refuses(device, now: 1_000_000))
        XCTAssertEqual(log.entries[id(5)]?.receipt, .rejected(.tooLarge))
        let read = try DeviceReplayLog(decoding: log.encoded())
        XCTAssertEqual(read, log)
        XCTAssertThrowsError(try DeviceReplayLog(decoding: log.encoded().dropLast()))
        XCTAssertThrowsError(try DeviceReplayLog(decoding: Data()))

        // One answer has to do for an hour.
        XCTAssertTrue(log.isAnswered(id(0), now: 1_003_599))
        XCTAssertFalse(log.isAnswered(id(0), now: 1_003_600))
        XCTAssertFalse(log.isAnswered(id(0), now: 999_999), "the clock has been put right since")
        XCTAssertFalse(log.isAnswered(id(6), now: 1_000_000))
        XCTAssertFalse(log.refuses(device, now: 1_003_599))
        XCTAssertTrue(log.refuses(DeviceIdentity().id, now: 1_003_599), "each device on its own")
        XCTAssertTrue(log.refuses(device, now: 1_003_600))

        // Cleared away a day after it expired, and refused all the same, even when the clock is set back.
        log.record(id: id(1), expiry: 3_000_000, now: 1_100_000 + 86_401)
        XCTAssertNil(log.entries[id(0)])
        XCTAssertTrue(log.hasDropped(expiry: 1_100_000))
        XCTAssertFalse(log.hasDropped(expiry: 1_100_001))

        // As full as it gets, and one more: the one that expires first makes room.
        var full = ByteWriter(Data("XSR".utf8))
        full.integer(UInt8(1))
        full.integer(UInt64(0))
        full.integer(UInt64(0))
        full.integer(UInt32(DeviceReplayLog.maximumEntries))
        for number in 0..<DeviceReplayLog.maximumEntries {
            full.raw(id(number))
            full.integer(4_000_000 + UInt64(number))
            full.integer(UInt16(0))
            full.integer(UInt64(0))
        }
        full.integer(UInt16(0))
        log = try DeviceReplayLog(decoding: full.data)
        XCTAssertEqual(log.entries.count, DeviceReplayLog.maximumEntries)
        log.record(id: id(DeviceReplayLog.maximumEntries), expiry: 5_000_000, now: 1_200_000)
        XCTAssertEqual(log.entries.count, DeviceReplayLog.maximumEntries)
        XCTAssertNil(log.entries[id(0)])
        XCTAssertTrue(log.hasDropped(expiry: 4_000_000))
        XCTAssertFalse(log.hasDropped(expiry: 4_000_001))
    }

    /// Slow or fast: what does not fit this device's clock stays at the service, and comes in once
    /// the clock is right.
    func testAWrongClockLosesNothing() async throws {
        for offset in [-1_200, 30 * 86_400] as [TimeInterval] {
            let (cloud, mac, phone) = try await pairedDevices()
            try await phone.link.send("等时间改对", to: mac.id())
            mac.clock.offset = offset
            await mac.link.refresh()
            var problem = await mac.link.currentState.problem, texts = await mac.inbox.texts.map(\.text)
            XCTAssertEqual(problem, .clock)
            XCTAssertEqual(texts, [])
            let waiting = await cloud.waiting[try mac.id()]?.count
            XCTAssertEqual(waiting, 1, "not acknowledged")
            // It does not hide what comes after it. Sent a while later, this one fits a slow clock.
            await cloud.set(inboxPage: 1)
            mac.clock.offset = 0
            try await phone.link.send("后来的", to: mac.id())
            await mac.link.refresh()
            problem = await mac.link.currentState.problem
            texts = await mac.inbox.texts.map(\.text)
            XCTAssertNil(problem)
            XCTAssertEqual(texts, ["等时间改对", "后来的"])
        }
    }

    func testWhatDoesNotFitTheClockDoesNotHideWhatIsBehindIt() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        await cloud.set(inboxPage: 2)
        // Signed by the phone, and written by a clock that runs an hour ahead of all others.
        let record = try mac.ownRecord(), id = try mac.id(), from = try phone.id()
        for _ in 0..<5 {
            let early = try DeviceEnvelope.seal(.text(title: "", text: "早了"), from: phone.identity(), to: record, now: Date().addingTimeInterval(3_600))
            await cloud.inject(early.bytes, to: id, from: from)
        }
        try await phone.link.send("正好", to: id)
        await mac.link.refresh()
        let texts = await mac.inbox.texts.map(\.text), problem = await mac.link.currentState.problem, waiting = await cloud.waiting[id]?.count
        XCTAssertEqual(texts, ["正好"])
        XCTAssertEqual(problem, .clock)
        XCTAssertEqual(waiting, 5)
    }

    func testRefusalsReachTheSender() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        for (answer, expected) in [(DeviceInboxAnswer.tooLarge, DeviceTransfer.State.tooLong), (.blocked, .blocked)] {
            await mac.inbox.set(answer)
            try await phone.link.send("x", to: mac.id())
            await mac.link.refresh()
            await phone.link.refresh()
            let state = await phone.link.currentState.transfers.first?.state
            XCTAssertEqual(state, expected)
        }
        // A message of a kind this version does not know, and one that is not well formed.
        let mine = try phone.vault().record(of: try mac.id())
        let recipient = try XCTUnwrap(mine), now = UInt64(Date().timeIntervalSince1970)
        for (start, reason) in [(Data([99, 1, 2]), DeviceReceipt.Reason.unsupported), (Data([1, 0, 0, 0, 0, 0, 0, 0]), .invalid)] {
            var plaintext = ByteWriter(start)
            plaintext.fill(to: DeviceMessage.block)
            let sealed = try DeviceEnvelope.seal(plaintext: plaintext.data, from: phone.identity(), to: recipient, id: DeviceRandom.bytes(16), createdAt: now, expiresAt: now + 60, ephemeral: .init())
            await cloud.inject(sealed.bytes, to: try mac.id(), from: try phone.id())
            await mac.link.refresh()
            let answer = try await XCTUnwrapAsync(await cloud.sent.last)
            let opened = try DeviceEnvelope.authenticate(answer, recipient: phone.id(), sender: { _ in recipient }, now: Date()).open(as: phone.identity())
            XCTAssertEqual(opened, .receipt(message: sealed.id, .rejected(reason)))
        }
    }

    // MARK: Delivery

    func testAFullInboxLeavesTheTextAtTheService() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        await mac.inbox.set(.later)
        try await phone.link.send("等位子", to: mac.id())
        await mac.link.refresh()
        let waiting = await cloud.waiting[try mac.id()]?.count
        XCTAssertEqual(waiting, 1)
        await phone.link.refresh()
        var state = await phone.link.currentState.transfers.first?.state
        XCTAssertEqual(state, .sent, "no receipt before it is on disk")
        await mac.inbox.set(.accepted)
        await mac.link.inboxHasRoom()
        await phone.link.refresh()
        let texts = await mac.inbox.texts.map(\.text)
        state = await phone.link.currentState.transfers.first?.state
        XCTAssertEqual(texts, ["等位子"])
        XCTAssertEqual(state, .delivered)
    }

    func testTextsThatHaveToWaitDoNotHideWhatIsBehindThem() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        await mac.inbox.set(.later)
        // More than one page of them.
        await cloud.set(inboxPage: 3)
        for number in 0..<7 { try await phone.link.send("第 \(number) 条", to: mac.id()) }
        await mac.link.refresh()
        let second = TestDevice(cloud, .ios, "第二台手机")
        await second.link.scan(try await mac.showCode())
        try await eventually { await mac.link.currentState.pairing == .asking(name: "第二台手机", platform: .ios) }
        await mac.link.declinePairing()
        await mac.inbox.set(.accepted)
        await mac.link.inboxHasRoom()
        try await eventually { await mac.inbox.texts.map(\.text) == (0..<7).map { "第 \($0) 条" } }
        let id = try mac.id()
        try await eventually { await cloud.waiting[id]?.isEmpty == true }
    }

    func testSendingAgainSendsTheSameBytes() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        await cloud.setOffline(true)
        let transfer = try await phone.link.send("离线写的", to: mac.id())
        XCTAssertEqual(transfer.state, .waiting)
        let sealed = try phone.storage.outbox().entries.first?.envelope
        XCTAssertNotNil(sealed)
        await phone.link.refresh()
        XCTAssertEqual(try phone.storage.outbox().entries.first?.envelope, sealed)
        await cloud.setOffline(false)
        let restarted = phone.restarted()
        await restarted.link.refresh()
        let last = await cloud.sent.last
        XCTAssertEqual(last, sealed)
        await mac.link.refresh()
        let texts = await mac.inbox.texts.map(\.text)
        XCTAssertEqual(texts, ["离线写的"])
    }

    func testSendingLimits() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        func failure(_ text: String) async -> DeviceSendError? {
            do {
                try await phone.link.send(text, to: mac.id())
                return nil
            } catch {
                return error as? DeviceSendError
            }
        }
        var error = await failure(" \n")
        XCTAssertEqual(error, .empty)
        error = await failure(String(repeating: "a", count: 20_001))
        XCTAssertEqual(error, .tooLong)
        error = await failure(String(repeating: "字", count: 20_000))
        XCTAssertNil(error)
        await cloud.setMember(false)
        error = await failure("x")
        XCTAssertEqual(error, .membership)

        // Receiving does not need a membership; the receipt waits until there is one.
        await mac.link.refresh()
        let texts = await mac.inbox.texts.count
        XCTAssertEqual(texts, 1)
        await phone.link.refresh()
        var state = await phone.link.currentState.transfers.first?.state
        XCTAssertEqual(state, .sent)
        await cloud.setMember(true)
        await mac.link.refresh()
        await phone.link.refresh()
        state = await phone.link.currentState.transfers.first?.state
        XCTAssertEqual(state, .delivered)
    }

    func testTheAppAndItsKeyboardAreOneDevice() async throws {
        let (_, mac, phone) = try await pairedDevices()
        let keyboard = phone.sameDevice()
        for number in 0..<12 { try await mac.link.send("第 \(number) 条", to: phone.id()) }
        await withTaskGroup(of: Void.self) { group in
            for link in [phone.link, keyboard.link, phone.link, keyboard.link] { group.addTask { await link.refresh() } }
        }
        await phone.link.refresh()
        let texts = await phone.inbox.texts.map(\.text)
        XCTAssertEqual(texts.sorted(), (0..<12).map { "第 \($0) 条" }.sorted(), "each exactly once")
        try await keyboard.link.send("从键盘发", to: mac.id())
        await mac.link.refresh()
        let received = await mac.inbox.texts.map(\.text)
        XCTAssertEqual(received, ["从键盘发"])
    }

    func testAStrangersReceiptCountsForNothing() throws {
        let to = DeviceIdentity().id, other = DeviceIdentity().id, now = Date(), id = DeviceRandom.bytes(16)
        var outbox = DeviceOutbox()
        outbox.add(.init(id: id, recipient: to, expiresAt: now + 60, bytes: Data([1])), as: .text, now: now)
        outbox.tried(id, wasTaken: true, now: now)
        XCTAssertNotNil(outbox.entries[0].envelope, "it may have to be sent again")
        outbox.receive(.accepted, for: id, from: other)
        outbox.receive(.accepted, for: DeviceRandom.bytes(16), from: to)
        outbox.receive(.ignored, for: id, from: to)
        XCTAssertEqual(outbox.entries[0].state, .sent)
        XCTAssertEqual(outbox.receive(.accepted, for: id, from: to), .text)
        XCTAssertNil(outbox.entries[0].envelope, "nothing is kept once it has arrived")
        XCTAssertNil(outbox.receive(.rejected(.blocked), for: id, from: to))
        XCTAssertEqual(outbox.entries[0].state, .accepted, "the first one stands")
        outbox.prune(now: now + 86_401)
        XCTAssertEqual(outbox.entries, [])
    }

    func testAConnectedDeviceHearsAtOnce() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        await mac.link.start()
        try await eventually { await cloud.listenerCount == 1 }
        try await phone.link.send("马上到", to: mac.id())
        try await eventually { await mac.inbox.texts.map(\.text) == ["马上到"] }
        await cloud.setOffline(true)
        await cloud.setOffline(false)
        try await phone.link.send("断线以后", to: mac.id())
        try await eventually { await mac.inbox.texts.count == 2 }
        await mac.link.stop()
        try await eventually { await cloud.listenerCount == 0 }
    }

    /// As when an app has been updated and its old copy still runs. The service gives a sign-in one
    /// connection, and two that took it back from each other would do so for ever.
    func testAConnectionThatAnotherProcessTookIsLeftToIt() async throws {
        let (cloud, mac, phone) = try await pairedDevices(), other = mac.sameDevice()
        await mac.link.start()
        try await eventually { await cloud.listenerCount == 1 }
        let before = mac.connection.streamCount
        await other.link.start()
        try await eventually { mac.connection.streamCount == before + 1 }
        // Forty times what it waits after a connection that broke.
        try await Task.sleep(nanoseconds: 600_000_000)
        XCTAssertEqual(mac.connection.streamCount, before + 1, "it was taken back")
        // The other one may be gone: this one asks now and then.
        await other.link.stop()
        for count in 1...2 {
            try await phone.link.send("过一会儿到", to: mac.id())
            try await eventually { await mac.inbox.texts.count == count }
        }
        XCTAssertEqual(mac.connection.streamCount, before + 1, "asking does not take it either")
        // The user is back at this one.
        await mac.link.refresh()
        try await eventually { await cloud.listenerCount == 1 }
        // So is an app that comes to the front.
        await other.link.start()
        try await eventually { mac.connection.streamCount == before + 3 }
        await mac.link.stop()
        await mac.link.start()
        try await eventually { mac.connection.streamCount == before + 4 }
        await mac.link.stop()
        await other.link.stop()
        try await eventually { await cloud.listenerCount == 0 }
    }

    /// As when an app is left and opened again at once, while a text is coming in: the connection
    /// from before is still busy with it when the next one takes its place.
    func testAConnectionFromBeforeDoesNotEndTheNextOne() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        await mac.link.start()
        try await eventually { await cloud.listenerCount == 1 }
        try await rest(mac)
        let before = mac.connection.streamCount
        mac.connection.onNextSend {
            await mac.link.stop()
            await mac.link.start()
            try await self.eventually { mac.connection.streamCount == before + 1 }
            try await Task.sleep(nanoseconds: 50_000_000)
        }
        for text in ["正在收", "马上到", "也马上到"] {
            try await phone.link.send(text, to: mac.id())
            try await eventually { await mac.inbox.texts.last?.text == text }
            try await rest(mac)
        }
        let listeners = await cloud.listenerCount
        XCTAssertEqual(listeners, 1, "it closed the connection it had just opened")
        XCTAssertEqual(mac.connection.streamCount, before + 1)
        await mac.link.stop()
    }

    func testAFailedFetchIsTriedAgainWhileTheConnectionStands() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        await mac.link.start()
        try await eventually { await cloud.listenerCount == 1 }
        try await eventually { await mac.link.currentState.problem == nil }
        mac.connection.breakInbox(times: 1)
        try await phone.link.send("晚一点到", to: mac.id())
        try await eventually { await mac.inbox.texts.map(\.text) == ["晚一点到"] }
        await mac.link.stop()
    }

    /// One event comes for each text. That of the second arrives while the receipt for the first
    /// is on its way.
    func testATextThatComesWhileTheReceiptIsSentIsFetched() async throws {
        let (_, mac, phone) = try await pairedDevices()
        let id = try mac.id()
        try await phone.link.send("第一条", to: id)
        mac.connection.onNextSend {
            try await phone.link.send("第二条", to: id)
            Task { await mac.link.fetch() }
            try await Task.sleep(nanoseconds: 50_000_000)
        }
        await mac.link.fetch()
        try await eventually { await mac.inbox.texts.map(\.text) == ["第一条", "第二条"] }
    }

    func testTextsSentAtOnceAreAllSent() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        let id = try mac.id()
        let states = try await withThrowingTaskGroup(of: DeviceTransfer.State.self) { group in
            for number in 0..<8 { group.addTask { try await phone.link.send("第 \(number) 条", to: id).state } }
            return try await group.reduce(into: []) { $0.append($1) }
        }
        XCTAssertEqual(states, Array(repeating: .sent, count: 8), "sent by the time the user is told how it went")
        let waiting = await cloud.waiting[id]?.count
        XCTAssertEqual(waiting, 8)
    }

    /// A page that asked for something may close before it is done.
    func testWhatIsUnderWayOutlivesWhoeverAskedForIt() async throws {
        let (_, mac, phone) = try await pairedDevices()
        let id = try mac.id()
        let asked = Task { try await phone.link.send("页面关了也要送到", to: id) }
        phone.connection.onNextSend { asked.cancel() }
        _ = try await asked.value
        let state = await phone.link.currentState.transfers.first?.state
        XCTAssertEqual(state, .sent)
    }

    func testAProblemWithTheServiceIsOverOnceItAnswers() async throws {
        let (_, mac, _) = try await pairedDevices()
        mac.connection.breakInbox(times: 1)
        await mac.link.refresh()
        var problem = await mac.link.currentState.problem
        XCTAssertEqual(problem, .service(.offline))
        await mac.link.refresh()
        problem = await mac.link.currentState.problem
        XCTAssertNil(problem)
    }

    func testNothingConnectsBeforeItIsUsed() async throws {
        let cloud = MemoryDeviceCloud(), mac = TestDevice(cloud, .macos, "Mac")
        await mac.link.start()
        await mac.link.refresh()
        try await Task.sleep(nanoseconds: 100_000_000)
        let devices = await cloud.devices.count, listeners = await cloud.listenerCount
        XCTAssertEqual(devices, 0)
        XCTAssertEqual(listeners, 0)
        XCTAssertNil(try mac.storage.vault())
    }

    // MARK: Removing

    func testARemovedDeviceIsOut() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        let second = TestDevice(cloud, .ios, "第二台")
        try await pair(mac, second)
        try await pair(phone, second, computer: false)
        let gone = try phone.id()
        await cloud.setOffline(true)
        try await mac.link.send("还没发出去", to: gone)
        await mac.link.remove(gone)
        XCTAssertNil(try mac.vault().peer(gone), "at once, also without a connection")
        XCTAssertFalse(try mac.storage.outbox().entries.contains { $0.recipient == gone })
        XCTAssertEqual(try mac.vault().removalsToReport, [gone])
        await cloud.setOffline(false)
        await mac.link.refresh()
        XCTAssertEqual(try mac.vault().removalsToReport, [])
        let listed = await cloud.devices[gone]
        XCTAssertNil(listed)
        await second.link.refresh()
        XCTAssertEqual(try second.vault().removed, [gone], "the other device is told")
        XCTAssertNil(try second.vault().peer(gone))
        let left = await second.link.currentState.devices.map(\.platform)
        XCTAssertEqual(left, [.macos])

        // Its sign-in is over, and what it still has sealed is not taken.
        let state = await phone.link.currentState
        await phone.link.refresh()
        let after = await phone.link.currentState
        XCTAssertTrue(state.isSignedIn)
        XCTAssertFalse(after.isSignedIn)
        let envelope = try DeviceEnvelope.seal(.text(title: "", text: "还在吗"), from: phone.identity(), to: mac.ownRecord(), now: Date())
        await cloud.inject(envelope.bytes, to: try mac.id(), from: gone)
        await mac.link.refresh()
        let texts = await mac.inbox.texts
        XCTAssertEqual(texts, [])

        // Signed in again it has to become a new device, and be allowed again.
        let back = phone.signedInAgain(cloud)
        await back.link.loadDevices()
        XCTAssertNotEqual(try back.id(), gone)
        XCTAssertEqual(try back.vault().peers.count, 0)
        try await pair(mac, back)
    }

    func testARemovedPhoneThatDoesNotKnowIsToldWhenItScans() async throws {
        // A service that lets the removed device register again.
        let mac = DeviceIdentity(), phone = DeviceIdentity(), now = Date()
        var host = PairingHost(identity: mac, record: try DeviceRecord(identity: mac, platform: .macos, name: "Mac", sequence: 1))
        let guest = try PairingGuest(scanned: host.code.text, identity: phone, record: DeviceRecord(identity: phone, platform: .ios, name: "手机", sequence: 1), now: now)
        guard case .answer(let answer, _, .removed) = try host.receive(guest.request, stored: { _ in nil }, removed: [phone.id], now: now) else { return XCTFail("not refused") }
        XCTAssertEqual(guest.receive(answer, stored: { _ in nil }), .declined(.removed))
        XCTAssertThrowsError(try host.allow(now: now))
    }

    /// The service ties a sign-in to the keys it was first used with. So a phone that has to have
    /// new ones has to sign in anew, and only then can it be paired again.
    func testAPhoneThatHadBeenRemovedIsSignedOutWhenItScans() async throws {
        let (cloud, mac, phone) = try await pairedDevices(), gone = try phone.id()
        // The computer could not tell the service about it yet.
        var vault = try mac.vault()
        vault.remove(gone, replacingKeyFrom: nil)
        try mac.storage.save(vault)
        await mac.link.look()
        await phone.link.scan(try await mac.showCode())
        try await eventually { await phone.link.currentState.pairing == .failed(.removedBefore) }
        let state = await phone.link.currentState, entitlements = await phone.connection.entitlements()
        XCTAssertFalse(state.isSignedIn)
        XCTAssertNil(entitlements, "at the service as well")
        XCTAssertEqual(state.devices, [])
        XCTAssertNil(try phone.storage.vault(), "keys that were removed are of no use any more")
        let onMac = await mac.link.currentState.pairing
        XCTAssertEqual(onMac, .failed(.removedBefore))

        let back = phone.signedInAgain(cloud)
        try await pair(mac, back)
        XCTAssertNotEqual(try back.id(), gone)
    }

    func testAComputerThatHadBeenRemovedIsNotAsked() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        var vault = try phone.vault()
        vault.remove(try mac.id(), replacingKeyFrom: nil)
        try phone.storage.save(vault)
        await phone.link.look()
        let code = try await mac.showCode(), before = phone.connection.sendCount
        await phone.link.scan(code)
        let state = await phone.link.currentState.pairing
        XCTAssertEqual(state, .failed(.computerRemovedBefore))
        XCTAssertEqual(phone.connection.sendCount, before)
        XCTAssertNil(try phone.vault().peer(mac.id()))
        await mac.link.closePairing()
        _ = cloud
    }

    /// Computers are not paired with each other, so the phone between them passes it on.
    func testARemovalIsPassedOn() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        let other = TestDevice(cloud, .macos, "另一台 Mac"), lost = TestDevice(cloud, .ios, "丢了的")
        try await pair(other, phone)
        try await pair(other, lost)
        try await pair(mac, lost)
        let gone = try lost.id()
        await mac.link.remove(gone)
        phone.connection.breakSends(times: 1)
        await phone.link.refresh()
        XCTAssertEqual(try phone.vault().removed, [gone])
        XCTAssertEqual(try phone.vault().notices.map(\.recipient), [try other.id()], "not back to where it came from")
        phone.clock.offset += 1
        await phone.link.refresh()
        await other.link.refresh()
        XCTAssertEqual(try other.vault().removed, [gone])
        XCTAssertNil(try other.vault().peer(gone))
        XCTAssertEqual(try other.vault().notices, [], "nobody is left who does not know")
        for _ in 0..<3 { for device in [mac, phone, other] { await device.link.refresh() } }
        for device in [mac, phone, other] { XCTAssertEqual(try device.vault().notices, []) }

        // What is known already is not passed on again.
        let count = await cloud.sent.count, again = try DeviceEnvelope.seal(.deviceRemoved(gone, rotates: false), from: other.identity(), to: phone.ownRecord(), now: Date())
        await cloud.inject(again.bytes, to: try phone.id(), from: try other.id())
        for _ in 0..<2 { for device in [phone, mac, other] { await device.link.refresh() } }
        let after = await cloud.sent.count
        XCTAssertEqual(after, count + 1, "only the receipt")
    }

    // MARK: Typing at the computer's cursor

    func testAPhoneMayTypeOnlyOnceTheComputersUserSaysSo() async throws {
        let (cloud, mac, phone) = try await pairedDevices(), second = TestDevice(cloud, .ios, "第二台")
        try await pair(mac, second)
        let allowed = try phone.id(), other = try second.id()
        func mayType(_ text: String, from sender: TestDevice) async throws -> Bool {
            try await sender.link.send(text, to: mac.id())
            await mac.link.refresh()
            return try await XCTUnwrapAsync(await mac.inbox.texts.first { $0.text == text }).mayType
        }
        func shown() async -> [DeviceID: Bool] {
            Dictionary(uniqueKeysWithValues: await mac.link.currentState.devices.map { ($0.id, $0.mayType) })
        }
        var now = await shown()
        XCTAssertEqual(now, [allowed: false, other: false], "off until somebody turns it on")
        var may = try await mayType("还没打开", from: phone)
        XCTAssertFalse(may)

        let sent = await cloud.sent.count, written = await cloud.written.count, registrations = mac.connection.registrationCount
        await mac.link.setMayType(true, for: allowed)
        now = await shown()
        XCTAssertEqual(now, [allowed: true, other: false])
        may = try await mayType("打开了", from: phone)
        XCTAssertTrue(may)
        may = try await mayType("另一台", from: second)
        XCTAssertFalse(may, "each phone by itself")
        // It stays as it is until it is changed here, and it is told to nobody.
        let restarted = mac.restarted()
        await restarted.link.look()
        let after = await restarted.link.currentState.devices.first { $0.id == allowed }
        XCTAssertEqual(after?.mayType, true)
        let onPhone = await phone.link.currentState.devices.map(\.mayType)
        XCTAssertEqual(onPhone, [false])
        let sentAfter = await cloud.sent.count, writtenAfter = await cloud.written.count
        XCTAssertEqual(sentAfter, sent + 4, "two texts and their receipts")
        XCTAssertEqual(writtenAfter, written)
        XCTAssertEqual(mac.connection.registrationCount, registrations)

        await mac.link.setMayType(false, for: allowed)
        now = await shown()
        XCTAssertEqual(now, [allowed: false, other: false])
        may = try await mayType("又关了", from: phone)
        XCTAssertFalse(may)
    }

    func testTheRightToTypeEndsWithThePairing() async throws {
        let (cloud, mac, phone) = try await pairedDevices(), id = try phone.id(), record = try phone.ownRecord()
        await mac.link.setMayType(true, for: id)
        XCTAssertEqual(try mac.vault().peer(id)?.mayType, true)
        // A new name is not a new phone.
        await phone.link.rename("新名字")
        await mac.link.loadDevices()
        XCTAssertEqual(try mac.vault().peer(id)?.mayType, true)
        await phone.link.rename("")

        var anew = try mac.vault()
        try anew.add(record, confirmed: true, now: Date())
        XCTAssertNil(anew.peer(id)?.mayType, "paired anew")
        var takenBack = try mac.vault()
        takenBack.revoke(id, now: Date())
        try takenBack.add(record, confirmed: true, now: Date())
        XCTAssertNil(takenBack.peer(id)?.mayType)

        await mac.link.remove(id)
        await mac.link.setMayType(true, for: id)
        XCTAssertNil(try mac.vault().peer(id))
        let back = phone.signedInAgain(cloud)
        await back.link.loadDevices()
        try await pair(mac, back)
        let shown = await mac.link.currentState.devices.map(\.mayType)
        XCTAssertEqual(shown, [false])
    }

    func testOnlyAPhoneMayTypeAndOnlyOnAComputer() async throws {
        let (_, mac, phone) = try await pairedDevices()
        await phone.link.setMayType(true, for: try mac.id())
        XCTAssertNil(try phone.vault().peer(mac.id())?.mayType)
        // Computers are not paired with each other today.
        let other = DeviceIdentity()
        var vault = try mac.vault()
        try vault.add(DeviceRecord(identity: other, platform: .windows, name: "另一台电脑", sequence: 1), confirmed: true, now: Date())
        try mac.storage.save(vault)
        await mac.link.setMayType(true, for: other.id)
        XCTAssertNil(try mac.vault().peer(other.id)?.mayType)
    }

    /// An earlier version wrote no such field, and must be able to read what this one writes.
    func testStoredPairingsFromBeforeMayNotType() async throws {
        let (_, mac, phone) = try await pairedDevices(), id = try phone.id()
        func stored() throws -> String { String(decoding: try XCTUnwrap(mac.secrets.read()), as: UTF8.self) }
        let before = try stored()
        XCTAssertFalse(before.contains("mayType"))
        await mac.link.setMayType(true, for: id)
        XCTAssertTrue(try stored().contains(#""mayType":true"#))
        await mac.link.setMayType(false, for: id)
        XCTAssertFalse(try stored().contains("mayType"))
        try mac.secrets.write(Data(before.utf8))
        let restarted = mac.restarted()
        await restarted.link.look()
        let shown = await restarted.link.currentState.devices.map(\.mayType)
        XCTAssertEqual(shown, [false])
    }

    // MARK: The account

    func testSigningOutByHandForgetsTheDevice() async throws {
        let (_, mac, phone) = try await pairedDevices()
        let before = try phone.id()
        await phone.link.signedOut()
        XCTAssertNil(try phone.storage.vault())
        let state = await phone.link.currentState
        XCTAssertEqual(state.devices, [])
        await phone.link.loadDevices()
        XCTAssertNotEqual(try phone.id(), before)
        _ = mac
    }

    func testASignInTheServiceEndedKeepsThePairing() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        await cloud.endSession(phone.connection.session)
        await phone.link.refresh()
        var state = await phone.link.currentState
        XCTAssertFalse(state.isSignedIn)
        XCTAssertEqual(state.devices.count, 1)
        await mac.link.loadDevices()
        state = await mac.link.currentState
        XCTAssertEqual(state.devices.map(\.status), [.away])

        let back = phone.signedInAgain(cloud)
        await back.link.accountChanged()
        await mac.link.loadDevices()
        state = await mac.link.currentState
        XCTAssertEqual(state.devices.map(\.status), [.paired])
        try await back.link.send("我回来了", to: mac.id())
        await mac.link.refresh()
        let texts = await mac.inbox.texts.map(\.text)
        XCTAssertEqual(texts, ["我回来了"])
    }

    /// The user signs out on the phone, signs in again and pairs anew. The page lists the old one
    /// until it is removed. A menu with the same name twice would leave the user to guess.
    func testAPhoneThatCameBackAsANewDeviceIsOfferedOnce() async throws {
        let (cloud, mac, phone) = try await pairedDevices(), was = try phone.id()
        await phone.link.signedOut()
        await phone.connection.signOut()
        await mac.link.loadDevices()
        var state = await mac.link.currentState
        XCTAssertEqual(state.devices.map(\.status), [.away])
        XCTAssertEqual(state.phones.map(\.id), [was], "the only one there is")

        let back = phone.signedInAgain(cloud)
        await back.link.loadDevices()
        try await pair(mac, back)
        await mac.link.loadDevices()
        state = await mac.link.currentState
        XCTAssertEqual(state.devices.map(\.status), [.paired, .away])
        XCTAssertEqual(state.phones.map(\.id), [try back.id()])

        // For all anybody can tell, another name is another phone. So is another kind of device.
        await back.link.rename("新手机")
        await mac.link.loadDevices()
        state = await mac.link.currentState
        XCTAssertEqual(state.phones.map(\.name), ["新手机", "测试 iPhone"])
        let tablet = TestDevice(cloud, .android, phone.name)
        try await pair(mac, tablet)
        await mac.link.loadDevices()
        state = await mac.link.currentState
        XCTAssertEqual(state.phones.map(\.platform), [.android, .ios, .ios])
    }

    func testAnotherAccountStartsAnew() async throws {
        let (_, _, phone) = try await pairedDevices()
        let before = try phone.id(), elsewhere = MemoryDeviceCloud()
        await elsewhere.set(account: "someone-else")
        let moved = phone.signedInAgain(elsewhere)
        await moved.link.accountChanged()
        XCTAssertNotEqual(try moved.id(), before)
        XCTAssertEqual(try moved.vault().peers.count, 0)
        XCTAssertEqual(try moved.vault().account, "someone-else")
    }

    private func folder() throws -> URL {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("rimes-device-tests-" + UUID().uuidString)
        try FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
        return url
    }

    func testKeysCarriedToAnotherMacAreNotUsedThere() async throws {
        let secrets = MemoryDeviceSecretStore(), root = try folder()
        let first = DeviceLinkStorage(secrets: secrets, directory: root, host: Data([1])), second = DeviceLinkStorage(secrets: secrets, directory: root, host: Data([2]))
        try first.begin(DeviceVault(identity: DeviceIdentity(), host: Data([1]), name: "Mac"))
        XCTAssertNotNil(try first.vault())
        XCTAssertFalse(try first.needsRepair(now: 1))
        // Looking changes nothing: another process may just be making new ones.
        XCTAssertNil(try second.vault())
        XCTAssertNotNil(try first.vault())
        XCTAssertTrue(try second.needsRepair(now: 1))

        // A machine that cannot tell which one it is neither uses them nor deletes them.
        let unknown = DeviceLinkStorage(secrets: secrets, directory: root, host: Data())
        for work in [{ _ = try unknown.vault() }, { _ = try unknown.needsRepair(now: 1) }, { try unknown.repair(now: 1) }] {
            XCTAssertThrowsError(try work()) { XCTAssertEqual($0 as? DeviceStorageError, .unavailable) }
        }
        XCTAssertNotNil(try first.vault())

        try second.repair(now: 1)
        XCTAssertNil(try first.vault(), "gone, now that this is another machine")
        let device = TestDevice(TestConnection(MemoryDeviceCloud().signIn()), .macos, "Mac", storage: second)
        await device.link.loadDevices()
        XCTAssertEqual(try second.vault()?.host, Data([2]))
    }

    func testKeysFromAnotherMacAreDeletedWhenTheAppLooks() async throws {
        let secrets = MemoryDeviceSecretStore(), root = try folder()
        try DeviceLinkStorage(secrets: secrets, directory: root, host: Data([1])).begin(DeviceVault(identity: DeviceIdentity(), host: Data([1]), name: "Mac"))
        let here = TestDevice(TestConnection(MemoryDeviceCloud().signIn()), .macos, "Mac", storage: .init(secrets: secrets, directory: root, host: Data([2])))
        await here.link.look()
        XCTAssertNil(try secrets.read())
    }

    func testDataOfANewerVersionIsLeftAlone() async throws {
        let device = TestDevice(MemoryDeviceCloud(), .macos, "Mac")
        try device.secrets.write(Data(#"{"version":2,"something":"else"}"#.utf8))
        await device.link.refresh()
        await device.link.loadDevices()
        let problem = await device.link.currentState.problem
        XCTAssertEqual(problem, .newerData)
        XCTAssertEqual(try device.secrets.read(), Data(#"{"version":2,"something":"else"}"#.utf8))
    }

    func testRenaming() async throws {
        let (_, mac, phone) = try await pairedDevices()
        await phone.link.rename("  我的\n小手机 ")
        await mac.link.loadDevices()
        var name = await mac.link.currentState.devices.first?.name
        XCTAssertEqual(name, "我的小手机")
        await phone.link.rename("")
        await mac.link.loadDevices()
        name = await mac.link.currentState.devices.first?.name
        XCTAssertEqual(name, "测试 iPhone")
    }

    func testANameCannotRearrangeTheQuestion() throws {
        let identity = DeviceIdentity(), name = "我的\u{202E}enohPi\u{2066} \u{2028}👨\u{200D}👩\u{200D}👧"
        let record = try DeviceRecord(identity: identity, platform: .ios, name: name, sequence: 1)
        XCTAssertEqual(record.name, name)
        XCTAssertEqual(record.shownName, "我的enohPi 👨\u{200D}👩\u{200D}👧")
        XCTAssertEqual(try DeviceRecord(identity: identity, platform: .ios, name: "\u{202E}", sequence: 1).shownName, "ios")
        XCTAssertThrowsError(try DeviceRecord(identity: identity, platform: .ios, name: "a\nb", sequence: 1))
    }

    // MARK: Privacy

    func testNothingSecretIsPrinted() async throws {
        let (_, mac, phone) = try await pairedDevices()
        let code = try await mac.showCode(), vault = try mac.vault(), id = try phone.id()
        let key = try SettingsSyncKey(generation: 1), received = ReceivedDeviceText(id: "1", text: "秘密正文", title: "秘密标题", device: id, deviceName: "x", platform: .ios, sentAt: Date())
        let secrets = [code, String(code.dropFirst(11)), "秘密", vault.signingSeed.base64EncodedString(), vault.agreementSeed.base64EncodedString(), key.secret.base64EncodedString(), id.text]
        let state = await mac.link.currentState
        let things: [Any] = [state, state.pairing, vault, vault.peers, try vault.identity(), key, received, DeviceMessage.text(title: "秘密标题", text: "秘密正文"),
                             try PairingCode(scanned: code), try mac.ownRecord(), DeviceSyncKeyGrant(key: key, versions: [], removed: [id])]
        for thing in things {
            var dumped = ""
            dump(thing, to: &dumped)
            for printed in ["\(thing)", String(reflecting: thing), dumped, "\([thing])"] {
                for secret in secrets { XCTAssertFalse(printed.contains(secret), "\(type(of: thing)) prints a secret") }
            }
        }
        await mac.link.closePairing()
    }
}

// MARK: - Harness

final class TestClock: @unchecked Sendable {
    private let lock = NSLock()
    private var seconds: TimeInterval = 0
    private var stopped: Date?
    private var lag: TimeInterval = 0
    var offset: TimeInterval {
        get { lock.lock(); defer { lock.unlock() }; return seconds }
        set { lock.lock(); defer { lock.unlock() }; seconds = newValue }
    }
    var now: Date { lock.lock(); defer { lock.unlock() }; return (stopped ?? Date().addingTimeInterval(-lag)).addingTimeInterval(seconds) }
    /// From here on time passes only when the test says so, and not while a slow machine works.
    func stop() { lock.lock(); defer { lock.unlock() }; stopped = stopped ?? Date().addingTimeInterval(-lag) }
    /// Goes on from where it stopped.
    func start() {
        lock.lock()
        defer { lock.unlock() }
        if let stopped { lag = Date().timeIntervalSince(stopped) }
        stopped = nil
    }
}

/// Keeps a text under its number, as an app has to: one that is handed in again is there already.
actor TestInbox: DeviceTextInbox {
    private(set) var texts: [ReceivedDeviceText] = []
    /// How many are being handed in at this moment.
    private(set) var held = 0
    private var answer = DeviceInboxAnswer.accepted, holds = false, waiting: [CheckedContinuation<Void, Never>] = []
    func set(_ answer: DeviceInboxAnswer) { self.answer = answer }
    /// Lets whoever hands in a text wait until `release`.
    func hold() { holds = true }
    func release() {
        holds = false
        waiting.forEach { $0.resume() }
        waiting = []
    }
    func receive(_ text: ReceivedDeviceText) async -> DeviceInboxAnswer {
        if holds {
            held += 1
            await withCheckedContinuation { waiting.append($0) }
            held -= 1
        }
        if texts.contains(where: { $0.id == text.id }) { return .accepted }
        if answer == .accepted { texts.append(text) }
        return answer
    }
}

actor TestSettings: SyncedSettingsSource {
    struct Refused: Error {}
    private(set) var current: [String: SyncedSettingValue]
    private(set) var applied = 0
    private var refuses = false
    private var beforeApply: (@Sendable () async -> Void)?
    init(_ start: [String: SyncedSettingValue] = [:]) {
        current = Dictionary(uniqueKeysWithValues: SyncedSettings.names.map { ($0, SyncedSettingValue.standard) }).merging(start) { $1 }
    }
    func set(_ name: String, _ value: SyncedSettingValue) { current[name] = value }
    func set(refuses: Bool) { self.refuses = refuses }
    /// Runs once, while the app is changing its settings.
    func onNextApply(_ hook: @escaping @Sendable () async -> Void) { beforeApply = hook }
    func values() async throws -> [String: SyncedSettingValue] { current }
    func apply(_ values: [String: SyncedSettingValue]) async throws {
        let hook = beforeApply
        beforeApply = nil
        await hook?()
        if refuses { throw Refused() }
        applied += 1
        current.merge(values) { $1 }
    }
}

/// A device's connection to its service, with places for a test to step in.
final class TestConnection: DeviceCloud, @unchecked Sendable {
    let base: DeviceCloud
    let session: UUID
    private let lock = NSLock()
    private var beforeWrite: (@Sendable () async throws -> Void)?
    private var beforeSend: (@Sendable () async throws -> Void)?
    private var beforeRegistration: (@Sendable () async throws -> Void)?
    private var shown: CloudObject?
    private var brokenInboxes = 0, brokenSends = 0
    private var losesSends = false, refusal: DeviceCloudError?
    private var staleRecord: UInt64?
    private var registrations = 0
    private var attempts = 0
    private var streams = 0

    init(_ base: MemoryDeviceConnection) {
        self.base = base
        session = base.session
    }

    init(_ base: DeviceCloud, session: UUID) {
        self.base = base
        self.session = session
    }

    private func with<T>(_ work: () -> T) -> T { lock.lock(); defer { lock.unlock() }; return work() }

    /// Runs once, after this device has read and before its write arrives.
    func onNextWrite(_ hook: @escaping @Sendable () async throws -> Void) { with { beforeWrite = hook } }
    /// Runs once, before the next message of this device reaches the service.
    func onNextSend(_ hook: @escaping @Sendable () async throws -> Void) { with { beforeSend = hook } }
    /// Runs once, before the next record of this device reaches the service.
    func onNextRegistration(_ hook: @escaping @Sendable () async throws -> Void) { with { beforeRegistration = hook } }
    /// Shows this device something else than what is there.
    func show(_ object: CloudObject?) { with { shown = object } }
    func breakInbox(times: Int) { with { brokenInboxes = times } }
    func breakSends(times: Int) { with { brokenSends = times } }
    /// Whether the service loses what this device sends, although it says that it has taken it.
    /// Who asks for it, and when, makes no difference then.
    func loseSends(_ loses: Bool) { with { losesSends = loses } }
    /// The service refuses all that this device sends, until this is nil again.
    func refuseSends(with error: DeviceCloudError?) { with { refusal = error } }
    /// Says once that the service already has a record with this number.
    func claimRecord(_ sequence: UInt64) { with { staleRecord = sequence } }
    var registrationCount: Int { with { registrations } }
    /// How often this device has asked the service to pass something on, taken or not.
    var sendCount: Int { with { attempts } }
    /// How often a connection for events was opened.
    var streamCount: Int { with { streams } }

    func entitlements() async -> Set<String>? { await base.entitlements() }
    func signOut() async { await base.signOut() }
    func register(record: Data) async throws {
        if let stale = with({ () -> UInt64? in registrations += 1; defer { staleRecord = nil }; return staleRecord }) { throw DeviceCloudError.staleRecord(stale) }
        let hook = with { () -> (@Sendable () async throws -> Void)? in defer { beforeRegistration = nil }; return beforeRegistration }
        try await hook?()
        try await base.register(record: record)
    }
    func devices() async throws -> CloudDeviceList { try await base.devices() }
    func remove(_ device: DeviceID) async throws { try await base.remove(device) }
    func send(_ bytes: Data, id: Data, to device: DeviceID, expiresAt: Date?) async throws {
        let hook = with { () -> (@Sendable () async throws -> Void)? in attempts += 1; defer { beforeSend = nil }; return beforeSend }
        try await hook?()
        if with({ brokenSends > 0 ? { brokenSends -= 1; return true }() : false }) { throw DeviceCloudError.offline }
        if let refusal = with({ refusal }) { throw refusal }
        if with({ losesSends }) { return }
        try await base.send(bytes, id: id, to: device, expiresAt: expiresAt)
    }
    func inbox(after receipt: String?) async throws -> CloudInbox {
        if with({ brokenInboxes > 0 ? { brokenInboxes -= 1; return true }() : false }) { throw DeviceCloudError.offline }
        return try await base.inbox(after: receipt)
    }
    func acknowledge(_ receipts: [String]) async throws { try await base.acknowledge(receipts) }
    func object(className: String, object: String) async throws -> CloudObject {
        if let shown = with({ shown }) { return shown }
        return try await base.object(className: className, object: object)
    }
    func write(_ bytes: Data, className: String, object: String, over current: CloudObject) async throws -> CloudWrite {
        let hook = with { () -> (@Sendable () async throws -> Void)? in defer { beforeWrite = nil }; return beforeWrite }
        try await hook?()
        return try await base.write(bytes, className: className, object: object, over: current)
    }
    func clear(epoch: Int) async throws { try await base.clear(epoch: epoch) }
    func events() async throws -> AsyncThrowingStream<DeviceCloudEvent, Error> {
        with { streams += 1 }
        return try await base.events()
    }
}

/// One device: a sign-in, keys, files, and what the app would show.
final class TestDevice: @unchecked Sendable {
    let connection: TestConnection
    let secrets: DeviceSecretStore
    let storage: DeviceLinkStorage
    let inbox: TestInbox
    let settings: TestSettings
    let clock: TestClock
    let link: DeviceLink
    let platform: DevicePlatform
    let name: String
    private let pace: TimeInterval

    convenience init(_ cloud: MemoryDeviceCloud, _ platform: DevicePlatform, _ name: String, settings: [String: SyncedSettingValue] = [:]) {
        self.init(TestConnection(cloud.signIn()), platform, name, settings: settings)
    }

    init(_ connection: TestConnection, _ platform: DevicePlatform, _ name: String, settings: [String: SyncedSettingValue] = [:], storage: DeviceLinkStorage? = nil,
         backgroundTime: BackgroundTime = .unlimited, clock: TestClock = TestClock(), pace: TimeInterval = 0.03) {
        self.connection = connection
        self.storage = storage ?? DeviceLinkStorage(secrets: MemoryDeviceSecretStore(),
                                                    directory: FileManager.default.temporaryDirectory.appendingPathComponent("rimes-device-tests-" + UUID().uuidString))
        secrets = self.storage.secrets
        inbox = TestInbox()
        self.settings = TestSettings(settings)
        self.clock = clock
        self.platform = platform
        self.name = name
        self.pace = pace
        link = DeviceLink(cloud: connection, storage: self.storage, platform: platform, name: name, inbox: inbox, settings: self.settings, backgroundTime: backgroundTime,
                          pace: pace, now: { clock.now })
    }

    private init(_ other: TestDevice, connection: TestConnection, inbox: TestInbox) {
        self.connection = connection
        secrets = other.secrets
        storage = other.storage
        self.inbox = inbox
        settings = other.settings
        clock = other.clock
        platform = other.platform
        name = other.name
        pace = other.pace
        link = DeviceLink(cloud: connection, storage: storage, platform: platform, name: name, inbox: inbox, settings: settings, pace: pace, now: { [clock] in clock.now })
    }

    /// The app after a restart: same sign-in, same storage, nothing in memory.
    func restarted() -> TestDevice { TestDevice(self, connection: connection, inbox: TestInbox()) }
    /// A second process of the same device, such as the keyboard.
    func sameDevice() -> TestDevice { TestDevice(self, connection: connection, inbox: inbox) }
    func signedInAgain(_ cloud: MemoryDeviceCloud) -> TestDevice { TestDevice(self, connection: TestConnection(cloud.signIn()), inbox: inbox) }

    func vault() throws -> DeviceVault { try XCTUnwrap(storage.vault()) }
    func identity() throws -> DeviceIdentity { try vault().identity() }
    func id() throws -> DeviceID { try identity().id }
    func ownRecord() throws -> DeviceRecord {
        let vault = try vault()
        return try DeviceRecord(identity: vault.identity(), platform: platform, name: vault.name, sequence: vault.sequence)
    }

    func showCode() async throws -> String {
        await link.showCode()
        guard case .showing(let code, _) = await link.currentState.pairing else {
            XCTFail("no code: \(await link.currentState.pairing)")
            throw DeviceProtocolError.malformed
        }
        return code
    }

    func assertFilesDoNotContain(_ texts: [String]) throws {
        for name in try FileManager.default.contentsOfDirectory(atPath: storage.directory.path) {
            let data = try Data(contentsOf: storage.directory.appendingPathComponent(name))
            for text in texts { XCTAssertNil(data.range(of: Data(text.utf8)), "\(name) holds a text") }
        }
    }
}

extension DeviceLink {
    var isAtWork: Bool { isFetching || flushing != nil || isSyncing }
}

extension XCTestCase {
    func eventually(_ message: String = "", timeout: TimeInterval = 8, file: StaticString = #filePath, line: UInt = #line, _ condition: () async throws -> Bool) async throws {
        let end = Date().addingTimeInterval(timeout)
        while Date() < end {
            if try await condition() { return }
            try await Task.sleep(nanoseconds: 10_000_000)
        }
        XCTFail("did not happen in time. \(message)", file: file, line: line)
        throw CancellationError()
    }

    func XCTUnwrapAsync<T>(_ value: T?, file: StaticString = #filePath, line: UInt = #line) async throws -> T { try XCTUnwrap(value, file: file, line: line) }

    /// Waits for what nobody waits for any more, such as a fetch that a pairing began. On a slow
    /// machine it could still take in what the test is about to lose.
    func rest(_ devices: TestDevice..., file: StaticString = #filePath, line: UInt = #line) async throws {
        for device in devices { try await eventually("still at work", file: file, line: line) { await !device.link.isAtWork } }
    }

    /// Nothing is under way any more when this returns.
    func pair(_ host: TestDevice, _ guest: TestDevice, computer: Bool = true) async throws {
        let code = try await host.showCode()
        await guest.link.scan(code)
        try await eventually("asked") { await host.link.currentState.pairing == .asking(name: guest.name, platform: guest.platform) }
        await host.link.allowPairing()
        try await eventually("the phone knows") { await guest.link.currentState.pairing == .paired(name: host.name) }
        try await eventually("the computer knows") { await host.link.currentState.pairing == .paired(name: guest.name) }
        await host.link.closePairing()
        await guest.link.closePairing()
        // The computer answers hello. A phone that shows the code does not.
        if host.platform.isComputer {
            let id = try host.id()
            try await eventually("the phone is answered") {
                await guest.link.refresh()
                return try guest.vault().peer(id)?.needsHello == false
            }
            // Where a minute is short, hello may have been said twice before the answer came.
            await host.link.refresh()
        }
        try await rest(host, guest)
    }

    /// Their clocks stand still from then on. A test that waits for what a device does after some
    /// time, by itself, starts them again.
    func pairedDevices(macSettings: [String: SyncedSettingValue] = [:], phoneSettings: [String: SyncedSettingValue] = [:]) async throws -> (MemoryDeviceCloud, TestDevice, TestDevice) {
        let cloud = MemoryDeviceCloud()
        let mac = TestDevice(cloud, .macos, "测试 Mac", settings: macSettings), phone = TestDevice(cloud, .ios, "测试 iPhone", settings: phoneSettings)
        try await pair(mac, phone)
        mac.clock.stop()
        phone.clock.stop()
        return (cloud, mac, phone)
    }
}
