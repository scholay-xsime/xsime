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
        let devices = await mac.link.currentState.devices
        XCTAssertEqual(devices, [])
        XCTAssertEqual(try mac.vault().removed, [try phone.id()])
        await other.link.closePairing()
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
        await other.link.closePairing()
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

        // Clocks that are too far apart, whichever of them is wrong, and by how the service sees it.
        for (ofPhone, ofMac) in [(3_600, 0), (-3_600, 0), (0, 3_600), (0, -3_600)] {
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

        // One that cannot be read stops everything, and nothing is lost at the service.
        mac.clock.offset = 0
        try Data("damaged".utf8).write(to: mac.storage.directory.appendingPathComponent("seen-v1"))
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
        XCTAssertNoThrow(try DeviceReplayLog(created: 0).check(id: id(0), createdAt: 1, expiry: 2), "made with the keys: nothing came before")
        var log = DeviceReplayLog(created: 1_000_000)
        XCTAssertThrowsError(try log.check(id: id(0), createdAt: 1_000_600, expiry: 2_000_000), "a clock may run ten minutes ahead")
        XCTAssertNoThrow(try log.check(id: id(0), createdAt: 1_000_601, expiry: 2_000_000))
        log = DeviceReplayLog(created: 0)
        log.record(id: id(0), expiry: 1_100_000, now: 1_000_000)
        XCTAssertThrowsError(try log.check(id: id(0), createdAt: 1_000_000, expiry: 1_100_000))
        XCTAssertEqual(try DeviceReplayLog(decoding: log.encoded()), log)
        XCTAssertThrowsError(try DeviceReplayLog(decoding: log.encoded().dropLast()))
        XCTAssertThrowsError(try DeviceReplayLog(decoding: Data()))

        // Cleared away a day after it expired, and refused all the same, even when the clock is set back.
        log.record(id: id(1), expiry: 3_000_000, now: 1_100_000 + 86_401)
        XCTAssertNil(log.entries[id(0)])
        XCTAssertThrowsError(try log.check(id: id(0), createdAt: 1_000_000, expiry: 1_100_000))
        XCTAssertNoThrow(try log.check(id: id(2), createdAt: 1_000_000, expiry: 1_100_001))

        for number in 10..<(10 + DeviceReplayLog.maximumEntries) { log.record(id: id(number), expiry: 4_000_000 + UInt64(number), now: 1_200_000) }
        XCTAssertEqual(log.entries.count, DeviceReplayLog.maximumEntries)
        XCTAssertThrowsError(try log.check(id: id(1), createdAt: 1_200_000, expiry: 3_000_000))
    }

    func testAWrongClockIsPointedOut() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        try await phone.link.send("早了", to: mac.id())
        mac.clock.offset = -1_200
        await mac.link.refresh()
        var problem = await mac.link.currentState.problem, texts = await mac.inbox.texts.count
        XCTAssertEqual(problem, .clock)
        XCTAssertEqual(texts, 0)
        mac.clock.offset = 0
        try await phone.link.send("好了", to: mac.id())
        await mac.link.refresh()
        problem = await mac.link.currentState.problem
        texts = await mac.inbox.texts.count
        XCTAssertNil(problem)
        XCTAssertEqual(texts, 1)
        _ = cloud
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
        for (plaintext, reason) in [(Data([99, 1, 2]), DeviceReceipt.Reason.unsupported), (Data([1, 0, 0, 0, 0, 0, 0, 0]), .invalid)] {
            let sealed = try DeviceEnvelope.seal(plaintext: plaintext, from: phone.identity(), to: recipient, id: DeviceRandom.bytes(16), createdAt: now, expiresAt: now + 60, ephemeral: .init())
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
        let sealed = try phone.storage.outbox().waiting.first?.envelope
        await phone.link.refresh()
        XCTAssertEqual(try phone.storage.outbox().waiting.first?.envelope, sealed)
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
        let texts = await phone.inbox.texts.map(\.text) + keyboard.inbox.texts.map(\.text)
        XCTAssertEqual(texts.sorted(), (0..<12).map { "第 \($0) 条" }.sorted(), "each exactly once")
        try await keyboard.link.send("从键盘发", to: mac.id())
        await mac.link.refresh()
        let received = await mac.inbox.texts.map(\.text)
        XCTAssertEqual(received, ["从键盘发"])
    }

    func testAStrangersReceiptCountsForNothing() throws {
        let to = DeviceIdentity().id, other = DeviceIdentity().id, now = Date(), id = DeviceRandom.bytes(16)
        var outbox = DeviceOutbox()
        outbox.add(.init(id: id, recipient: to, expiresAt: now + 60, bytes: Data([1])), isText: true, now: now)
        outbox.markSent(id)
        XCTAssertNil(outbox.entries[0].envelope, "nothing is kept once the service has it")
        outbox.receive(.accepted, for: id, from: other)
        outbox.receive(.accepted, for: DeviceRandom.bytes(16), from: to)
        outbox.receive(.ignored, for: id, from: to)
        XCTAssertEqual(outbox.entries[0].state, .sent)
        outbox.receive(.accepted, for: id, from: to)
        outbox.receive(.rejected(.blocked), for: id, from: to)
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
        await mac.link.remove(gone)
        XCTAssertNil(try mac.vault().peer(gone), "at once, also without a connection")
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

    func testKeysCarriedToAnotherMacAreNotUsedThere() async throws {
        let secrets = MemoryDeviceSecretStore(), root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        let first = DeviceLinkStorage(secrets: secrets, directory: root, host: Data([1])), second = DeviceLinkStorage(secrets: secrets, directory: root, host: Data([2]))
        try first.save(DeviceVault(identity: DeviceIdentity(), host: Data([1]), name: "Mac"))
        XCTAssertNotNil(try first.vault())
        XCTAssertNil(try second.vault())
        XCTAssertNil(try first.vault(), "and they are gone")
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
    var offset: TimeInterval {
        get { lock.lock(); defer { lock.unlock() }; return seconds }
        set { lock.lock(); defer { lock.unlock() }; seconds = newValue }
    }
    var now: Date { Date().addingTimeInterval(offset) }
}

actor TestInbox: DeviceTextInbox {
    private(set) var texts: [ReceivedDeviceText] = []
    private var answer = DeviceInboxAnswer.accepted
    func set(_ answer: DeviceInboxAnswer) { self.answer = answer }
    func receive(_ text: ReceivedDeviceText) async -> DeviceInboxAnswer {
        if answer == .accepted { texts.append(text) }
        return answer
    }
}

actor TestSettings: SyncedSettingsSource {
    struct Refused: Error {}
    private(set) var current: [String: SyncedSettingValue]
    private(set) var applied = 0
    private var refuses = false
    init(_ start: [String: SyncedSettingValue] = [:]) {
        current = Dictionary(uniqueKeysWithValues: SyncedSettings.names.map { ($0, SyncedSettingValue.standard) }).merging(start) { $1 }
    }
    func set(_ name: String, _ value: SyncedSettingValue) { current[name] = value }
    func set(refuses: Bool) { self.refuses = refuses }
    func values() async throws -> [String: SyncedSettingValue] { current }
    func apply(_ values: [String: SyncedSettingValue]) async throws {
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
    private var shown: CloudObject?
    private var brokenInboxes = 0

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
    /// Shows this device something else than what is there.
    func show(_ object: CloudObject?) { with { shown = object } }
    func breakInbox(times: Int) { with { brokenInboxes = times } }

    func entitlements() async -> Set<String>? { await base.entitlements() }
    func register(record: Data) async throws { try await base.register(record: record) }
    func devices() async throws -> CloudDeviceList { try await base.devices() }
    func remove(_ device: DeviceID) async throws { try await base.remove(device) }
    func send(_ bytes: Data, id: Data, to device: DeviceID, expiresAt: Date) async throws {
        let hook = with { () -> (@Sendable () async throws -> Void)? in defer { beforeSend = nil }; return beforeSend }
        try await hook?()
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
    func events() async throws -> AsyncThrowingStream<DeviceCloudEvent, Error> { try await base.events() }
}

/// One device: a sign-in, keys, files, and what the app would show.
final class TestDevice: @unchecked Sendable {
    let connection: TestConnection
    let secrets: MemoryDeviceSecretStore
    let storage: DeviceLinkStorage
    let inbox: TestInbox
    let settings: TestSettings
    let clock: TestClock
    let link: DeviceLink
    let platform: DevicePlatform
    let name: String

    convenience init(_ cloud: MemoryDeviceCloud, _ platform: DevicePlatform, _ name: String, settings: [String: SyncedSettingValue] = [:]) {
        self.init(TestConnection(cloud.signIn()), platform, name, settings: settings)
    }

    init(_ connection: TestConnection, _ platform: DevicePlatform, _ name: String, settings: [String: SyncedSettingValue] = [:]) {
        self.connection = connection
        secrets = MemoryDeviceSecretStore()
        storage = DeviceLinkStorage(secrets: secrets, directory: FileManager.default.temporaryDirectory.appendingPathComponent("rimes-device-tests-" + UUID().uuidString))
        inbox = TestInbox()
        self.settings = TestSettings(settings)
        clock = TestClock()
        self.platform = platform
        self.name = name
        link = DeviceLink(cloud: connection, storage: storage, platform: platform, name: name, inbox: inbox, settings: self.settings, pace: 0.03, now: { [clock] in clock.now })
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
        link = DeviceLink(cloud: connection, storage: storage, platform: platform, name: name, inbox: inbox, settings: settings, pace: 0.03, now: { [clock] in clock.now })
    }

    /// The app after a restart: same sign-in, same storage, nothing in memory.
    func restarted() -> TestDevice { TestDevice(self, connection: connection, inbox: TestInbox()) }
    /// A second process of the same device, such as the keyboard.
    func sameDevice() -> TestDevice { restarted() }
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

    func pair(_ host: TestDevice, _ guest: TestDevice, computer: Bool = true) async throws {
        let code = try await host.showCode()
        await guest.link.scan(code)
        try await eventually("asked") { await host.link.currentState.pairing == .asking(name: guest.name, platform: guest.platform) }
        await host.link.allowPairing()
        try await eventually("the phone knows") { await guest.link.currentState.pairing == .paired(name: host.name) }
        try await eventually("the computer knows") { await host.link.currentState.pairing == .paired(name: guest.name) }
        await host.link.closePairing()
        await guest.link.closePairing()
    }

    func pairedDevices(macSettings: [String: SyncedSettingValue] = [:], phoneSettings: [String: SyncedSettingValue] = [:]) async throws -> (MemoryDeviceCloud, TestDevice, TestDevice) {
        let cloud = MemoryDeviceCloud()
        let mac = TestDevice(cloud, .macos, "测试 Mac", settings: macSettings), phone = TestDevice(cloud, .ios, "测试 iPhone", settings: phoneSettings)
        try await pair(mac, phone)
        return (cloud, mac, phone)
    }
}
