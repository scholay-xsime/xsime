import CryptoKit
import XCTest
@testable import RimesCore

/// That the service has taken something does not mean that it arrives: what waits there can be
/// lost. Whatever was lost has to arrive in the end, or the user has to be told that it did not.
/// And what arrives more than once must not count more than once.
final class DeviceDeliveryTests: XCTestCase {
    /// With the pace of the tests, long enough for the first new attempt.
    private let aMinute: TimeInterval = 1
    /// Really that long: how often a question is answered does not depend on the pace.
    private let anHour: TimeInterval = 3_700

    private func pass(_ seconds: TimeInterval, _ devices: TestDevice...) { devices.forEach { $0.clock.offset += seconds } }

    private func waiting(_ cloud: MemoryDeviceCloud, _ device: TestDevice) async throws -> Int { await cloud.waiting[try device.id()]?.count ?? 0 }

    /// What one device told another, sealed properly, without going through its own outbox.
    @discardableResult
    private func tell(_ message: DeviceMessage, from: TestDevice, to: TestDevice, _ cloud: MemoryDeviceCloud) async throws -> SealedDeviceEnvelope {
        let sealed = try DeviceEnvelope.seal(message, from: from.identity(), to: to.ownRecord(), now: from.clock.now)
        await cloud.inject(sealed.bytes, to: try to.id(), from: try from.id())
        return sealed
    }

    /// The last thing a device was sent, opened.
    private func lastAnswer(_ cloud: MemoryDeviceCloud, to device: TestDevice, from sender: TestDevice) async throws -> DeviceMessage {
        let bytes = try await XCTUnwrapAsync(await cloud.sent.last), record = try sender.ownRecord()
        return try DeviceEnvelope.authenticate(bytes, recipient: device.id(), sender: { _ in record }, now: device.clock.now).open(as: device.identity())
    }

    // MARK: Lost at the service

    func testWhenThingsAreSentAgain() {
        let to = DeviceIdentity().id, start = Date(timeIntervalSince1970: 1_800_000_000), id = Data(count: 16)
        var outbox = DeviceOutbox()
        outbox.add(.init(id: id, recipient: to, expiresAt: start + 7 * 86_400, bytes: Data([1])), as: .text, now: start)
        func isDue(_ date: Date, freshStart: Bool = false) -> Bool { !outbox.due(at: date, minute: 60, isFreshStart: freshStart).isEmpty }
        XCTAssertTrue(isDue(start))
        var now = start
        for minutes in [1, 10, 60, 360, 720, 720, 720] as [Double] {
            outbox.tried(id, wasTaken: true, now: now)
            let next = now + minutes * 60
            XCTAssertFalse(isDue(next - 1), "\(minutes)")
            XCTAssertTrue(isDue(next), "\(minutes)")
            XCTAssertEqual(outbox.nextDue(after: now, minute: 60), next)
            XCTAssertFalse(isDue(now + 59, freshStart: true))
            XCTAssertTrue(isDue(now + 60, freshStart: true), "at every start, and when a connection stands anew")
            now = next
        }
        outbox.tried(id, wasTaken: true, now: now)
        XCTAssertTrue(isDue(now - 1), "the clock was set back: nobody knows how long it has been")
        XCTAssertTrue(isDue(start + 7 * 86_400))
        XCTAssertFalse(isDue(start + 7 * 86_400 + 1), "it has expired")
        outbox.receive(.accepted, for: id, from: to)
        XCTAssertFalse(isDue(start + 7 * 86_400))
    }

    func testALostText() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        try await phone.link.send("丢过一次", to: mac.id())
        let envelope = await cloud.sent.last
        await cloud.loseWaiting()
        var count = await cloud.sent.count
        await phone.link.refresh()
        var after = await cloud.sent.count
        XCTAssertEqual(after, count, "not at once")
        pass(aMinute, phone)
        await phone.link.refresh()
        let again = await cloud.sent.last
        after = await cloud.sent.count
        XCTAssertEqual(after, count + 1)
        XCTAssertEqual(again, envelope, "the same bytes")
        await mac.link.refresh()
        await phone.link.refresh()
        let texts = await mac.inbox.texts.map(\.text), state = await phone.link.currentState.transfers.map(\.state)
        XCTAssertEqual(texts, ["丢过一次"])
        XCTAssertEqual(state, [.delivered])

        count = await cloud.sent.count
        pass(anHour * 100, phone, mac)
        await phone.restarted().link.refresh()
        after = await cloud.sent.count
        XCTAssertEqual(after, count, "nothing more, once it is known to be there")
    }

    /// After a few attempts hours pass between two of them. Whoever opens the app, or gets a
    /// connection back, does not have to wait for that.
    func testAStartAndANewConnectionSendAgainAtOnce() async throws {
        let (cloud, mac, phone) = try await pairedDevices(), id = try mac.id()
        try await phone.link.send("早就该到了", to: id)
        for wait in [aMinute, 10, 60] {
            await cloud.loseWaiting()
            pass(wait, phone)
            await phone.link.refresh()
            let asked = try await waiting(cloud, mac)
            XCTAssertEqual(asked, 1)
        }
        await cloud.loseWaiting()
        pass(aMinute, phone)
        await phone.link.refresh()
        var asked = try await waiting(cloud, mac)
        XCTAssertEqual(asked, 0, "now it is six of the tests' hours")
        let restarted = phone.restarted()
        await restarted.link.refresh()
        asked = try await waiting(cloud, mac)
        XCTAssertEqual(asked, 1)

        await cloud.loseWaiting()
        pass(aMinute, phone)
        await restarted.link.refresh()
        asked = try await waiting(cloud, mac)
        XCTAssertEqual(asked, 0)
        await restarted.link.start()
        try await eventually { await cloud.waiting[id]?.count == 1 }
        await restarted.link.stop()
    }

    func testATextThatNeverArrivesIsNotCalledDelivered() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        try await phone.link.send("一直没到", to: mac.id())
        await cloud.loseWaiting()
        pass(7 * 86_400 + 60, phone)
        await phone.link.refresh()
        let state = await phone.link.currentState.transfers.map(\.state)
        XCTAssertEqual(state, [.expired])
    }

    /// The sender goes on asking until it hears how it went. It is told what was decided the first
    /// time, whatever the app would say now, and the user gets the text once.
    func testALostReceipt() async throws {
        for (answer, expected) in [(DeviceInboxAnswer.accepted, DeviceTransfer.State.delivered), (.tooLarge, .tooLong), (.blocked, .blocked)] {
            let (cloud, mac, phone) = try await pairedDevices()
            await mac.inbox.set(answer)
            try await phone.link.send("回执丢了", to: mac.id())
            await mac.link.refresh()
            await cloud.loseWaiting()
            await phone.link.refresh()
            var state = await phone.link.currentState.transfers.map(\.state)
            XCTAssertEqual(state, [.sent])

            let restarted = mac.restarted()
            await restarted.inbox.set(answer == .accepted ? .blocked : .accepted)
            for _ in 0..<3 {
                pass(aMinute * 60, phone, mac)
                await phone.link.refresh()
                let asked = try await waiting(cloud, mac)
                XCTAssertEqual(asked, 1)
                await restarted.link.refresh()
                let answers = try await waiting(cloud, phone)
                XCTAssertEqual(answers, 0, "one answer has to do for an hour")
            }
            pass(anHour, phone, mac)
            await phone.restarted().link.refresh()
            await restarted.link.refresh()
            await phone.link.refresh()
            state = await phone.link.currentState.transfers.map(\.state)
            XCTAssertEqual(state, [expected])
            let first = await mac.inbox.texts.count, second = await restarted.inbox.texts.count
            XCTAssertEqual(first, answer == .accepted ? 1 : 0)
            XCTAssertEqual(second, 0)
        }
    }

    func testALostRemoval() async throws {
        // Lost at the service, or together with everything but the keychain.
        for forgets in [false, true] {
            let (cloud, mac, phone) = try await pairedDevices(), gone = DeviceIdentity().id
            await mac.link.remove(gone)
            XCTAssertEqual(try mac.vault().notices.map(\.recipient), [try phone.id()])
            let first = await cloud.sent.last
            await cloud.loseWaiting()
            // The phone was off for so long that nothing sent back then is still good.
            pass(20 * 86_400, mac, phone)
            if forgets { try FileManager.default.removeItem(at: mac.storage.directory) }
            await mac.restarted().link.refresh()
            let second = await cloud.sent.last
            XCTAssertNotEqual(second, first, "sealed anew")
            await phone.link.refresh()
            XCTAssertEqual(try phone.vault().removed, [gone])
            await mac.link.refresh()
            XCTAssertEqual(try mac.vault().notices, [])

            let count = await cloud.sent.count
            pass(20 * 86_400, mac, phone)
            await mac.restarted().link.refresh()
            let after = await cloud.sent.count
            XCTAssertEqual(after, count, "nothing more, once it is known there")
        }
    }

    /// The receipt for a removal is what the one who removed waits for, also when it comes twice.
    func testALostReceiptForARemoval() async throws {
        let (cloud, mac, phone) = try await pairedDevices(), gone = DeviceIdentity().id
        await mac.link.remove(gone)
        await phone.link.refresh()
        await cloud.loseWaiting()
        await mac.link.refresh()
        XCTAssertEqual(try mac.vault().notices.count, 1)
        pass(anHour, mac, phone)
        await mac.link.refresh()
        await phone.link.refresh()
        await mac.link.refresh()
        XCTAssertEqual(try mac.vault().notices, [])
        XCTAssertEqual(try phone.vault().removed, [gone])
    }

    /// The computer sends nothing to a phone that has not answered. Were hello said only once, the
    /// two could stay like this for good.
    func testALostHello() async throws {
        let cloud = MemoryDeviceCloud(), mac = TestDevice(cloud, .macos, "Mac"), phone = TestDevice(cloud, .ios, "手机")
        await phone.link.scan(try await mac.showCode())
        try await eventually { await mac.link.currentState.pairing == .asking(name: "手机", platform: .ios) }
        phone.connection.loseSends(true)
        await mac.link.allowPairing()
        await mac.link.closePairing()
        try await eventually { await phone.link.currentState.pairing == .paired(name: "Mac") }
        await phone.link.closePairing()
        try await rest(mac, phone)
        phone.connection.loseSends(false)
        await mac.link.refresh()
        var devices = await mac.link.currentState.devices.map(\.status)
        XCTAssertEqual(devices, [.waiting])
        XCTAssertEqual(try phone.vault().peers.map(\.needsHello), [true])

        // The computer's answer gets lost as well.
        mac.connection.loseSends(true)
        pass(aMinute, phone, mac)
        await phone.restarted().link.refresh()
        await mac.link.refresh()
        mac.connection.loseSends(false)
        devices = await mac.link.currentState.devices.map(\.status)
        XCTAssertEqual(devices, [.paired])
        await phone.link.refresh()
        XCTAssertEqual(try phone.vault().peers.map(\.needsHello), [true])
        pass(anHour, phone, mac)
        await phone.restarted().link.refresh()
        await mac.link.refresh()
        await phone.link.refresh()
        XCTAssertEqual(try phone.vault().peers.map(\.needsHello), [false])

        // And that is the end of it: neither goes on greeting the other.
        let count = await cloud.sent.count
        for _ in 0..<3 {
            pass(anHour * 24, phone, mac)
            await phone.restarted().link.refresh()
            await mac.restarted().link.refresh()
        }
        let after = await cloud.sent.count
        XCTAssertEqual(after, count)
    }

    func testAnythingFromTheComputerAnswersHello() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        var vault = try phone.vault()
        try vault.add(mac.ownRecord(), confirmed: true, now: Date())
        try phone.storage.save(vault)
        await phone.link.refresh()
        await cloud.loseWaiting()
        try await mac.link.send("任何一条都行", to: phone.id())
        await phone.link.refresh()
        XCTAssertEqual(try phone.vault().peers.map(\.needsHello), [false])
    }

    func testALostKeyRequestAndALostKey() async throws {
        let name = SyncedSettings.habit(scheme: "wubi86", option: "full_shape")
        let (cloud, mac, phone) = try await pairedDevices(macSettings: [name: .flag(true)])
        await mac.link.setSync(true)
        await phone.link.setSync(true)
        var state = await phone.link.currentState.sync
        XCTAssertEqual(state, .waitingForKey)
        await cloud.loseWaiting()
        await mac.link.refresh()

        // The wish is not something the app remembers while it runs. It stands until the key is here.
        pass(aMinute, phone, mac)
        await phone.restarted().link.refresh()
        await mac.link.refresh()
        var asked = try await waiting(cloud, phone)
        XCTAssertEqual(asked, 1, "the key is on its way")
        await cloud.loseWaiting()
        await phone.link.refresh()
        state = await phone.link.currentState.sync
        XCTAssertEqual(state, .waitingForKey)

        pass(anHour, phone, mac)
        await phone.restarted().link.refresh()
        await mac.link.refresh()
        await phone.link.refresh()
        guard case .upToDate = await phone.link.currentState.sync else { return XCTFail("no key: \(await phone.link.currentState.sync)") }
        let value = await phone.settings.current[name]
        XCTAssertEqual(value, .flag(true))
        XCTAssertNil(try phone.vault().sync?.wanted)
        await phone.link.refresh()
        XCTAssertEqual(try phone.storage.outbox().entries, [], "nothing more is asked for")
        asked = try await waiting(cloud, mac)
        XCTAssertEqual(asked, 0)
    }

    /// The request and the answers of a pairing are not kept in the outbox: the phone goes on
    /// asking for as long as the code is good, and gets the same answer each time.
    func testLostPairingMessages() async throws {
        let cloud = MemoryDeviceCloud(), mac = TestDevice(cloud, .macos, "Mac"), phone = TestDevice(cloud, .ios, "手机")
        let code = try await mac.showCode()
        mac.connection.breakInbox(times: 5)
        await phone.link.scan(code)
        await cloud.loseWaiting()
        try await eventually { await mac.link.currentState.pairing == .asking(name: "手机", platform: .ios) }
        phone.connection.breakInbox(times: 10)
        await mac.link.allowPairing()
        await cloud.loseWaiting()
        try await eventually { await phone.link.currentState.pairing == .paired(name: "Mac") }
        try await eventually { await mac.link.currentState.pairing == .paired(name: "手机") }

        // A no as well.
        let other = TestDevice(cloud, .ios, "另一台")
        await other.link.scan(try await mac.showCode())
        try await eventually { await mac.link.currentState.pairing == .asking(name: "另一台", platform: .ios) }
        other.connection.breakInbox(times: 10)
        await mac.link.declinePairing()
        await cloud.loseWaiting()
        await mac.link.start()
        try await eventually { await other.link.currentState.pairing == .failed(.declined) }
        await mac.link.stop()
    }

    func testWhatWasLostArrivesWithoutAnybodyAskingForIt() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        phone.clock.start()
        await phone.link.start()
        try await eventually { await cloud.listenerCount == 1 }
        try await phone.link.send("自己会到", to: mac.id())
        await cloud.loseWaiting()
        await mac.link.start()
        try await eventually { await mac.inbox.texts.map(\.text) == ["自己会到"] }
        try await eventually { await phone.link.currentState.transfers.map(\.state) == [.delivered] }
        await phone.link.stop()
        await mac.link.stop()
    }

    /// No event of the service tells that it has time again, or that it has to be told anew which
    /// device this is.
    func testWhatTheServiceRefusesForNowIsSentAgain() async throws {
        for refusal in [DeviceCloudError.busy, .notRegistered] {
            let (cloud, mac, phone) = try await pairedDevices()
            await phone.link.start()
            try await eventually { await cloud.listenerCount == 1 }
            phone.connection.refuseSends(with: refusal)
            let text = try await phone.link.send("过一会儿再发", to: mac.id())
            XCTAssertEqual(text.state, .waiting)
            // What a new connection prompts may go on meanwhile, and an answer to that ends the problem for now.
            try await eventually("it says so") { await phone.link.currentState.problem == .service(refusal) }
            phone.connection.refuseSends(with: nil)
            try await eventually("\(refusal)") {
                let state = await phone.link.currentState
                return state.transfers.map(\.state) == [.sent] && state.problem == nil
            }
            await phone.link.stop()
        }
    }

    /// Nor does any tell that the keychain can be read again.
    func testAKeychainThatIsLockedForAWhile() async throws {
        let secrets = WatchedStore(), cloud = MemoryDeviceCloud(), phone = TestDevice(cloud, .ios, "手机")
        let storage = DeviceLinkStorage(secrets: secrets, directory: FileManager.default.temporaryDirectory.appendingPathComponent("rimes-device-tests-" + UUID().uuidString))
        let mac = TestDevice(TestConnection(cloud.signIn()), .macos, "Mac", storage: storage)
        try await pair(mac, phone)
        let id = try mac.id(), other = try phone.id()
        await mac.link.start()
        try await eventually { await cloud.listenerCount == 1 }
        secrets.isLocked = true
        try await phone.link.send("锁着的时候", to: id)
        try await eventually("it says so") { await mac.link.currentState.problem == .storage }
        do {
            try await mac.link.send("发不出去", to: other)
            XCTFail("sent without keys")
        } catch {
            XCTAssertEqual(error as? DeviceSendError, .storage)
        }
        let texts = await mac.inbox.texts.map(\.text)
        XCTAssertEqual(texts, [])
        secrets.isLocked = false
        try await eventually("it goes on by itself") {
            let problem = await mac.link.currentState.problem
            return await mac.inbox.texts.map(\.text) == ["锁着的时候"] && problem == nil
        }
        await mac.link.stop()
    }

    /// No event of the service tells that this device's clock was put right.
    func testAClockThatWasPutRightIsNoticed() async throws {
        let (_, mac, phone) = try await pairedDevices()
        mac.clock.offset = 30 * 86_400
        await mac.link.start()
        try await phone.link.send("时间改对就到", to: mac.id())
        try await eventually { await mac.link.currentState.problem == .clock }
        mac.clock.offset = 0
        try await eventually(timeout: 20) { await mac.inbox.texts.map(\.text) == ["时间改对就到"] }
        await mac.link.stop()
    }

    // MARK: Arrived twice

    /// Everything but a text is simply done again when it comes again, so that nothing has to be
    /// thrown away unread. That is only right as long as twice is the same as once.
    func testTwiceIsTheSameAsOnce() async throws {
        struct Stand: Equatable {
            var vault: DeviceVault
            var texts: [String]
            var transfers: [DeviceTransfer.State]
            var settings: [String: SyncedSettingValue]
            var object: UInt64?
        }
        let (cloud, mac, phone) = try await pairedDevices(macSettings: [SyncedSettings.speakTranslation: .flag(true)])
        for device in [mac, phone, mac, phone, mac] {
            await device.link.setSync(true)
            await device.link.refresh()
        }
        func stand() async throws -> Stand {
            for _ in 0..<3 {
                await mac.link.refresh()
                await phone.link.refresh()
            }
            return await Stand(vault: try mac.vault(), texts: mac.inbox.texts.map(\.text), transfers: mac.link.currentState.transfers.map(\.state),
                               settings: mac.settings.current, object: cloud.objects["settings/shared"]?.version)
        }
        // The Mac's own text is still under way when the receipt for it comes.
        await phone.inbox.set(.later)
        let transfer = try await mac.link.send("等回执", to: phone.id()), sent = try XCTUnwrap(DeviceBase64.decode(transfer.id))
        let key = try XCTUnwrap(mac.vault().sync?.key), start = try await stand()
        let messages: [(name: String, message: DeviceMessage, changes: Bool)] = [
            ("text", .text(title: "", text: "只有一次"), true),
            ("receipt", .receipt(message: sent, .accepted), true),
            ("receipt that says something else", .receipt(message: sent, .rejected(.tooLarge)), false),
            ("hello", .hello, false),
            ("key request", .syncKeyRequest(keyID: key.id), false),
            ("removal that somebody makes up for", .deviceRemoved(DeviceIdentity().id, rotates: true), true),
            ("removal that nobody makes up for", .deviceRemoved(DeviceIdentity().id, rotates: false), true),
            ("removal of the Mac itself", .deviceRemoved(try mac.id(), rotates: true), false),
            ("removal of the sender", .deviceRemoved(try phone.id(), rotates: true), false),
            ("key", .syncKey(.init(key: try .init(generation: 9), versions: [.init(className: "settings", object: "shared", version: 40)], removed: [DeviceIdentity().id])), true),
        ]
        var before = start
        for (name, message, changes) in messages {
            let envelope = try await tell(message, from: phone, to: mac, cloud)
            let once = try await stand()
            XCTAssertEqual(once != before, changes, name)
            for wait in [0, anHour, anHour] {
                pass(wait, mac, phone)
                await cloud.inject(envelope.bytes, to: try mac.id(), from: try phone.id())
                let again = try await stand()
                XCTAssertEqual(again, once, name)
            }
            before = once
        }
        XCTAssertEqual(before.texts, ["只有一次"])
        XCTAssertEqual(before.transfers, [.delivered])
        XCTAssertEqual(before.vault.removed.count, 3)
        XCTAssertNotNil(before.vault.peer(try phone.id()))
    }

    /// What has been seen is noted until it has expired. A clock that runs ahead for a while
    /// clears it away too early. Then nobody can tell a text that has been here from one that was
    /// only on its way: neither is taken in, and the sender hears of it.
    func testWhatWasClearedAwayTooEarly() async throws {
        let (cloud, mac, phone) = try await pairedDevices(), other = TestDevice(cloud, .macos, "时间也不对的电脑"), days: TimeInterval = 9 * 86_400
        try await pair(other, phone)
        mac.clock.offset = 60
        try await mac.link.send("只有一次", to: phone.id())
        let seen = try await XCTUnwrapAsync(await cloud.sent.last), record = try mac.ownRecord()
        let id = try DeviceEnvelope.authenticate(seen, recipient: phone.id(), sender: { _ in record }, now: phone.clock.now).id
        func isNoted() throws -> Bool { try phone.storage.replayLog(now: UInt64(phone.clock.now.timeIntervalSince1970)).entries[id] != nil }
        await phone.link.refresh()
        await mac.link.refresh()
        XCTAssertTrue(try isNoted())
        mac.clock.offset = 0
        try await mac.link.send("还在路上", to: phone.id())
        let gone = DeviceIdentity().id
        await mac.link.remove(gone)
        pass(days, other, phone)
        try await other.link.send("两边都快了九天", to: phone.id())
        await phone.link.refresh()
        XCTAssertFalse(try isNoted())
        pass(-days, other, phone)

        // As after pairing anew: the phone waits for a word from the computer.
        var vault = try phone.vault()
        try vault.add(record, confirmed: true, now: Date())
        try phone.storage.save(vault)
        await cloud.inject(seen, to: try phone.id(), from: try mac.id())
        await phone.link.refresh()
        XCTAssertEqual(try phone.vault().peer(mac.id())?.needsHello, true, "what may be old is no such word")
        XCTAssertEqual(try phone.vault().removed, [gone], "a notice counts: done twice it is the same")
        await mac.link.refresh()
        var texts = await phone.inbox.texts.map(\.text)
        let states = await mac.link.currentState.transfers.map(\.state)
        XCTAssertEqual(texts, ["只有一次", "两边都快了九天"])
        XCTAssertEqual(states, [.uncertain, .delivered], "what the sender knows stands")

        // What is written from then on arrives.
        pass(120, mac, phone)
        try await mac.link.send("时间改对以后", to: phone.id())
        await phone.link.refresh()
        texts = await phone.inbox.texts.map(\.text)
        XCTAssertEqual(texts.last, "时间改对以后")
    }

    func testAppAndKeyboardWithTheSameTextInHand() async throws {
        let (cloud, mac, phone) = try await pairedDevices(), keyboard = phone.sameDevice()
        await phone.inbox.hold()
        try await mac.link.send("两边同时收", to: phone.id())
        let both = [phone, keyboard].map { device in Task { await device.link.refresh() } }
        try await eventually { await phone.inbox.held == 2 }
        await phone.inbox.release()
        for one in both { await one.value }
        let texts = await phone.inbox.texts.map(\.text), receipts = try await waiting(cloud, mac)
        XCTAssertEqual(texts, ["两边同时收"])
        XCTAssertEqual(receipts, 1)
    }

    // MARK: Without its files

    /// What an iPhone has after the app was deleted and installed again: the keys are still in the
    /// keychain, the files are gone. Or the file is there and makes no sense.
    func testAfterTheRecordOfSeenMessagesIsGone() async throws {
        for damaged in [false, true] {
            let (cloud, mac, phone) = try await pairedDevices(), file = phone.storage.directory.appendingPathComponent("seen-v1")
            try await mac.link.send("以前收到过", to: phone.id())
            let seen = try await XCTUnwrapAsync(await cloud.sent.last)
            await phone.link.refresh()
            await mac.link.refresh()
            if damaged { try Data("damaged".utf8).write(to: file) } else { try FileManager.default.removeItem(at: phone.storage.directory) }

            let again = phone.restarted()
            await again.link.look()
            let started = try Data(contentsOf: file)
            XCTAssertNoThrow(try DeviceReplayLog(decoding: started), "started anew before the first message, and kept")
            await cloud.inject(seen, to: try phone.id(), from: try mac.id())
            await again.link.refresh()
            await mac.link.refresh()
            var texts = await again.inbox.texts.map(\.text), states = await mac.link.currentState.transfers.map(\.state)
            XCTAssertEqual(texts, [], "nobody can tell any more whether it has been here")
            XCTAssertEqual(states, [.delivered], "what the sender knows stands")

            // For ten minutes the sender is told so, and what to do about it.
            pass(60, mac, phone)
            try await mac.link.send("一分钟后", to: phone.id())
            await again.link.refresh()
            await mac.link.refresh()
            texts = await again.inbox.texts.map(\.text)
            states = await mac.link.currentState.transfers.map(\.state)
            XCTAssertEqual(texts, [])
            XCTAssertEqual(states, [.uncertain, .delivered])

            // Everything else counts: done twice it is the same, and to miss a removal would be worse.
            let gone = DeviceIdentity().id
            await mac.link.remove(gone)
            await again.link.refresh()
            XCTAssertEqual(try phone.vault().removed, [gone])

            for minutes in [11, 60, 1_440, 4_320] as [Double] {
                phone.clock.offset = minutes * 60
                mac.clock.offset = minutes * 60
                try await mac.link.send("\(minutes) 分钟后", to: phone.id())
                await again.link.refresh()
                await mac.link.refresh()
                texts = await again.inbox.texts.map(\.text)
                states = await mac.link.currentState.transfers.map(\.state)
                XCTAssertEqual(texts.last, "\(minutes) 分钟后")
                XCTAssertEqual(states.first, .delivered)
            }
        }
    }

    func testARecordStartedWhileTheClockRanAhead() async throws {
        let (_, mac, phone) = try await pairedDevices()
        try FileManager.default.removeItem(at: phone.storage.directory)
        phone.clock.offset = 5 * 86_400
        await phone.link.look()
        phone.clock.offset = 0
        await phone.link.look()
        pass(660, mac, phone)
        try await mac.link.send("时间已经改对", to: phone.id())
        await phone.link.refresh()
        let texts = await phone.inbox.texts.map(\.text)
        XCTAssertEqual(texts, ["时间已经改对"])
    }

    // MARK: What gets no answer

    /// Two versions that cannot read each other must not go on telling each other so.
    func testAReceiptIsNeverAnswered() async throws {
        let (cloud, mac, phone) = try await pairedDevices(), recipient = try mac.ownRecord()
        let start = Data([2]) + Data(count: 16), endings: [[UInt8]] = [[1, 1], [2, 0], [77, 9], [1, 0, 5]]
        let contents = [Data([2]), Data([2]) + Data(repeating: 7, count: 300)] + endings.map { start + $0 }
        for content in contents {
            for isFilled in [true, false] {
                var writer = ByteWriter(content)
                if isFilled { writer.fill(to: DeviceMessage.block) }
                let now = UInt64(Date().timeIntervalSince1970)
                let sealed = try DeviceEnvelope.seal(plaintext: writer.data, from: phone.identity(), to: recipient, id: DeviceRandom.bytes(16), createdAt: now, expiresAt: now + 600, ephemeral: .init())
                await cloud.inject(sealed.bytes, to: recipient.id, from: try phone.id())
            }
        }
        let before = mac.connection.sendCount
        await mac.link.refresh()
        let left = try await waiting(cloud, mac)
        XCTAssertEqual(left, 0)
        XCTAssertEqual(mac.connection.sendCount, before)
        XCTAssertEqual(try mac.storage.outbox().entries, [])
    }

    func testAnUnknownVersionIsRefusedOnceAnHour() async throws {
        let (cloud, mac, phone) = try await pairedDevices(), identity = try phone.identity()
        func newer() async throws {
            var body = try DeviceEnvelope.seal(.text(title: "", text: "x"), from: identity, to: mac.ownRecord(), now: phone.clock.now).bytes.dropLast(64)
            body[body.startIndex + 3] = 2
            let signature = try identity.signing.signature(for: Data("xsime-envelope-sig-v1\0".utf8) + body)
            await cloud.inject(body + signature, to: try mac.id(), from: try phone.id())
        }
        for _ in 0..<4 { try await newer() }
        await mac.link.refresh()
        var answers = try await waiting(cloud, phone), left = try await waiting(cloud, mac)
        XCTAssertEqual(answers, 1)
        XCTAssertEqual(left, 0)
        guard case .receipt(_, .rejected(.unsupported)) = try await lastAnswer(cloud, to: phone, from: mac) else { return XCTFail("said something else") }
        pass(anHour, mac, phone)
        for _ in 0..<2 { try await newer() }
        await mac.restarted().link.refresh()
        answers = try await waiting(cloud, phone)
        left = try await waiting(cloud, mac)
        XCTAssertEqual(answers, 2)
        XCTAssertEqual(left, 0)
    }

    // MARK: A clock that is days behind

    /// What it seals has expired before it is sent. The user hears that it is the clock, not that
    /// the text goes out later.
    func testATextFromAClockThatIsDaysBehind() async throws {
        let (_, mac, phone) = try await pairedDevices()
        phone.clock.offset = -8 * 86_400
        let refused = try await phone.link.send("时间慢了八天", to: mac.id())
        XCTAssertEqual(refused.state, .failed(.clockBehind))
        let problem = await phone.link.currentState.problem
        XCTAssertNil(problem, "the text says it already")
        let tries = phone.connection.sendCount
        pass(anHour, phone)
        await phone.link.refresh()
        XCTAssertEqual(phone.connection.sendCount, tries, "it would be as late again")

        phone.clock.offset = 0
        let sent = try await phone.link.send("时间对了", to: mac.id())
        XCTAssertEqual(sent.state, .sent)
        await mac.link.refresh()
        let texts = await mac.inbox.texts.map(\.text)
        XCTAssertEqual(texts, ["时间对了"])
    }

    /// A text that waited for a connection until its very end has expired, and that is all.
    func testWhatRunsOutOnTheWayIsNotTheClocksFault() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        await cloud.setOffline(true)
        try await phone.link.send("七天没有网络", to: mac.id())
        await cloud.setOffline(false)
        // Over by the service's clock, and almost by the phone's.
        await cloud.setClock(ahead: 7 * 86_400 + 60)
        for (left, expected) in [(540, DeviceTransfer.State.waiting), (-60, .expired)] {
            phone.clock.offset = TimeInterval(7 * 86_400 - left)
            await phone.link.refresh()
            let state = await phone.link.currentState
            XCTAssertEqual(state.transfers.map(\.state), [expected])
            XCTAssertNil(state.problem)
        }
    }

    /// Nobody waits for these to go out, so it is the page that says what is wrong, for as long as
    /// it is. Once the clock is right they are sealed anew.
    func testANoticeFromAClockThatIsDaysBehind() async throws {
        let (_, mac, phone) = try await pairedDevices(), gone = DeviceIdentity().id
        mac.clock.offset = -8 * 86_400
        await mac.link.remove(gone)
        // Whatever the service answers to other things, and also where nothing is tried again yet.
        for look in [{ await mac.link.refresh() }, { await mac.link.loadDevices() }, { await mac.link.fetch() }] {
            await look()
            let problem = await mac.link.currentState.problem
            XCTAssertEqual(problem, .clockBehind)
        }
        let restarted = mac.restarted()
        await restarted.link.look()
        var problem = await restarted.link.currentState.problem
        XCTAssertEqual(problem, .clockBehind)
        await phone.link.refresh()
        XCTAssertEqual(try phone.vault().removed, [])

        // Still two days behind: that is as wrong.
        mac.clock.offset = -2 * 86_400
        await mac.link.look()
        problem = await mac.link.currentState.problem
        XCTAssertEqual(problem, .clockBehind)

        mac.clock.offset = 0
        await mac.link.refresh()
        problem = await mac.link.currentState.problem
        XCTAssertNil(problem)
        await phone.link.refresh()
        XCTAssertEqual(try phone.vault().removed, [gone])
    }

    /// The service has had this one, lost it, and says when it comes again that it is over. That is
    /// the clock too, until the text is over by this clock as well.
    func testATextThatRanOutWhileTheClockWasBehind() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        try await phone.link.send("早就发过", to: mac.id())
        await cloud.loseWaiting()
        await cloud.setClock(ahead: 8 * 86_400)
        pass(anHour, phone)
        await phone.link.refresh()
        var state = await phone.link.currentState
        XCTAssertEqual(state.transfers.map(\.state), [.sent])
        XCTAssertEqual(state.problem, .clockBehind)
        phone.clock.offset = 7 * 86_400 + 60
        await phone.link.refresh()
        state = await phone.link.currentState
        XCTAssertEqual(state.transfers.map(\.state), [.expired])
        XCTAssertNil(state.problem)
    }

    /// No event of the service tells of that either, and the next try may be half a day away.
    func testAClockThatWasPutRightIsNoticedWhereNothingComesIn() async throws {
        let (cloud, mac, phone) = try await pairedDevices(), gone = DeviceIdentity().id
        mac.clock.offset = -8 * 86_400
        await mac.link.remove(gone)
        for _ in 0..<4 {
            pass(anHour, mac)
            await mac.link.refresh()
        }
        await mac.link.start()
        try await eventually { await cloud.listenerCount == 1 }
        // What a new connection prompts is over.
        try await Task.sleep(nanoseconds: 500_000_000)
        mac.clock.offset = 0
        try await eventually(timeout: 20) {
            await phone.link.refresh()
            return try phone.vault().removed == [gone]
        }
        await mac.link.stop()
    }

    /// Also where there is nothing left to say to anybody by then, or no device any more.
    func testAClockThatIsRightAgainIsNoProblem() async throws {
        for signsOut in [false, true] {
            let (_, mac, phone) = try await pairedDevices()
            mac.clock.offset = -8 * 86_400
            await mac.link.remove(DeviceIdentity().id)
            var problem = await mac.link.currentState.problem
            XCTAssertEqual(problem, .clockBehind)
            if signsOut {
                await mac.link.signedOut()
            } else {
                mac.clock.offset = 0
                await mac.link.remove(try phone.id())
            }
            problem = await mac.link.currentState.problem
            XCTAssertNil(problem)
        }
    }

    // MARK: One of many

    /// A computer that is switched off for days leaves the phone with much to send again.
    func testWhatIsNewGoesFirst() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        for text in ["没有回音", "也没有回音"] { try await phone.link.send(text, to: mac.id()) }
        await cloud.loseWaiting()
        await cloud.setOffline(true)
        try await phone.link.send("刚写的", to: mac.id())
        await cloud.setOffline(false)
        pass(anHour, phone)
        await phone.link.refresh()
        let sent = await cloud.sent.suffix(3), kept = try phone.storage.outbox().entries.compactMap(\.envelope)
        XCTAssertEqual(kept.count, 3)
        XCTAssertEqual(Array(sent), [kept[2], kept[0], kept[1]])
    }

    func testWhatCannotBeSentDoesNotHoldBackTheRest() async throws {
        let (cloud, mac, phone) = try await pairedDevices(), second = TestDevice(cloud, .ios, "第二台")
        try await pair(mac, second)
        await cloud.setOffline(true)
        let first = try await mac.link.send("给不在的", to: phone.id()), last = try await mac.link.send("给第二台", to: second.id())
        XCTAssertEqual([first, last].map(\.deviceName), ["测试 iPhone", "第二台"])
        await cloud.setOffline(false)
        await cloud.endSession(phone.connection.session)
        await mac.link.refresh()
        let transfers = await mac.link.currentState.transfers
        XCTAssertEqual(transfers.map(\.state), [.sent, .failed(.recipientAway)])
        XCTAssertEqual(transfers.map(\.deviceName), ["第二台", "测试 iPhone"])
        await second.link.refresh()
        let texts = await second.inbox.texts.map(\.text)
        XCTAssertEqual(texts, ["给第二台"])
    }

    func testWithoutAMembershipNothingIsTriedOverAndOver() async throws {
        let (cloud, mac, phone) = try await pairedDevices()
        try await phone.link.send("还能收", to: mac.id())
        await cloud.setMember(false)
        let before = mac.connection.sendCount
        for _ in 0..<5 {
            await mac.link.refresh()
            pass(anHour, mac)
        }
        let texts = await mac.inbox.texts.map(\.text)
        XCTAssertEqual(texts, ["还能收"])
        XCTAssertEqual(mac.connection.sendCount, before)
        await cloud.setMember(true)
        await mac.link.refresh()
        await phone.link.refresh()
        let state = await phone.link.currentState.transfers.map(\.state)
        XCTAssertEqual(state, [.delivered])
    }

    // MARK: The lock

    /// iOS ends a process that it suspends while it holds a lock on a file both share. So nothing
    /// that takes its time may happen in between, and the other process is not kept waiting.
    func testTheLockIsFreeWhileTheAppTakesItsTime() async throws {
        let (_, mac, phone) = try await pairedDevices(macSettings: [SyncedSettings.speakTranslation: .flag(true)]), keyboard = phone.sameDevice()
        await phone.inbox.hold()
        try await mac.link.send("慢慢收", to: phone.id())
        let fetching = Task { await phone.link.refresh() }
        try await eventually { await phone.inbox.held == 1 }
        XCTAssertTrue(phone.isLockFree)
        try await keyboard.link.send("不用等", to: mac.id())
        await phone.inbox.release()
        await fetching.value

        let applied = expectation(description: "settings are changed without the lock")
        await phone.settings.onNextApply {
            XCTAssertTrue(phone.isLockFree)
            applied.fulfill()
        }
        await mac.link.setSync(true)
        await phone.link.setSync(true)
        await mac.link.refresh()
        await phone.link.refresh()
        await fulfillment(of: [applied], timeout: 5)
    }

    func testTheLockIsHeldOnlyInTimeAskedFor() async throws {
        let time = TestTime(), secrets = WatchedStore { XCTAssertTrue(time.isRunning, "changed without having asked for time") }
        let storage = DeviceLinkStorage(secrets: secrets, directory: FileManager.default.temporaryDirectory.appendingPathComponent("rimes-device-tests-" + UUID().uuidString))
        let cloud = MemoryDeviceCloud(), mac = TestDevice(cloud, .macos, "Mac")
        let phone = TestDevice(TestConnection(cloud.signIn()), .ios, "手机", storage: storage, backgroundTime: time.value)
        // It is given back only after the lock.
        time.onEnd { XCTAssertTrue(phone.isLockFree) }
        try await pair(mac, phone)
        try await mac.link.send("后台", to: phone.id())
        await phone.link.refresh()
        await mac.link.remove(try phone.id())
        XCTAssertGreaterThan(time.count, 5)
        XCTAssertFalse(time.isRunning, "all of it was given back")

        // There is none to have: nothing is changed, and nothing stays locked.
        time.isOver = true
        let before = try secrets.read()
        await phone.link.rename("新名字")
        await phone.link.signedOut()
        XCTAssertEqual(try secrets.read(), before)
        XCTAssertTrue(phone.isLockFree)
        XCTAssertFalse(time.isRunning)
        time.isOver = false
        await phone.link.signedOut()
        XCTAssertNil(try secrets.read())
    }

    /// What the app and the keyboard change at the same moment is all kept.
    func testTwoProcessesDoNotOverwriteEachOther() async throws {
        let (_, mac, phone) = try await pairedDevices()
        // Another process has read what is stored and is about to change it.
        let lock = try await phone.storage.lock()
        var theirs = try phone.vault()
        let renaming = Task { await phone.link.rename("这边改的名字") }
        try await Task.sleep(nanoseconds: 300_000_000)
        theirs.remove(try mac.id(), replacingKeyFrom: nil)
        try phone.storage.save(theirs)
        lock.release()
        await renaming.value
        let stored = try phone.vault()
        XCTAssertEqual(stored.name, "这边改的名字")
        XCTAssertEqual(stored.removed, [try mac.id()])
        XCTAssertEqual(stored.peers, [])
    }

    // MARK: Registering

    func testManyWhoAskAtOnceRegisterOnce() async throws {
        let cloud = MemoryDeviceCloud(), phone = TestDevice(cloud, .ios, "手机")
        // Long enough for all the others to have asked as well.
        phone.connection.onNextRegistration { try await Task.sleep(nanoseconds: 500_000_000) }
        await withTaskGroup(of: Void.self) { group in
            for _ in 0..<6 {
                group.addTask { await phone.link.loadDevices() }
                group.addTask { await phone.link.showCode() }
            }
        }
        XCTAssertEqual(phone.connection.registrationCount, 1)
        let problem = await phone.link.currentState.problem
        XCTAssertNil(problem)
        await phone.link.closePairing()
    }

    /// As when the app comes to the front right after the user has signed in: the connection and
    /// the app both register. The first to hear that the device was removed makes new keys, and
    /// the other must not throw those away again.
    func testARemovedPhoneThatSignsInAgainIsOneNewDevice() async throws {
        let (cloud, mac, phone) = try await pairedDevices(), gone = try phone.id()
        await mac.link.remove(gone)
        let back = phone.signedInAgain(cloud)
        XCTAssertFalse(try back.vault().peers.isEmpty, "it does not know yet, and opens a connection")
        // Slow enough for both to be under way.
        back.connection.onNextRegistration { try await Task.sleep(nanoseconds: 500_000_000) }
        await back.link.start()
        try await eventually { back.connection.registrationCount == 1 }
        await back.link.accountChanged()

        let problem = await back.link.currentState.problem, own = try back.id()
        let phones = await cloud.devices.values.map(\.record).filter { $0.platform == .ios }.map(\.id)
        XCTAssertNil(problem)
        XCTAssertEqual(phones, [own])
        XCTAssertNotEqual(own, gone)
        XCTAssertEqual(back.connection.registrationCount, 2, "once with the keys that were removed, once with the new ones")
        await back.link.stop()
        try await pair(mac, back)
    }

    func testANumberFarAheadIsNotFollowed() async throws {
        let cloud = MemoryDeviceCloud(), phone = TestDevice(cloud, .ios, "手机")
        for claimed in [UInt64.max, UInt64(Int64.max), 1_000_010] {
            phone.connection.claimRecord(claimed)
            await phone.link.loadDevices()
            let problem = await phone.link.currentState.problem
            XCTAssertEqual(problem, .service(.staleRecord(claimed)))
            XCTAssertLessThan(try phone.vault().sequence, 10)
        }
        // A count that was really lost, as with a backup.
        phone.connection.claimRecord(900_000)
        await phone.link.loadDevices()
        let problem = await phone.link.currentState.problem
        XCTAssertNil(problem)
        XCTAssertEqual(try phone.vault().sequence, 900_001)
    }
}

/// Time to finish something, as iOS gives it to an app that goes to the background.
final class TestTime: @unchecked Sendable {
    private let lock = NSLock()
    private var running = 0, begun = 0, over = false
    private var ended: (@Sendable () -> Void)?

    private func with<T>(_ work: () -> T) -> T { lock.lock(); defer { lock.unlock() }; return work() }

    var isRunning: Bool { with { running > 0 } }
    var count: Int { with { begun } }
    /// Whether the system has any left.
    var isOver: Bool {
        get { with { over } }
        set { with { over = newValue } }
    }
    func onEnd(_ hook: @escaping @Sendable () -> Void) { with { ended = hook } }

    var value: BackgroundTime {
        BackgroundTime { [self] _, expire in
            let isOver = with { () -> Bool in
                begun += 1
                running += 1
                return over
            }
            if isOver { expire() }
            return { [self] in
                let hook = with { () -> (@Sendable () -> Void)? in
                    running -= 1
                    return running == 0 ? ended : nil
                }
                hook?()
            }
        }
    }
}

/// Tells when the keys are changed, and can be locked.
final class WatchedStore: DeviceSecretStore, @unchecked Sendable {
    private let base = MemoryDeviceSecretStore(), changes: @Sendable () -> Void, lock = NSLock()
    private var locked = false
    init(_ changes: @escaping @Sendable () -> Void = {}) { self.changes = changes }
    var isLocked: Bool {
        get { lock.lock(); defer { lock.unlock() }; return locked }
        set { lock.lock(); defer { lock.unlock() }; locked = newValue }
    }
    private func opened() throws -> MemoryDeviceSecretStore {
        if isLocked { throw CocoaError(.fileReadNoPermission) }
        return base
    }
    func read() throws -> Data? { try opened().read() }
    func write(_ data: Data) throws { changes(); try opened().write(data) }
    func delete() throws { changes(); try opened().delete() }
}

extension TestDevice {
    /// As another process would find it.
    var isLockFree: Bool {
        let descriptor = open(storage.directory.appendingPathComponent("lock").path, O_RDWR)
        guard descriptor >= 0 else { return true }
        defer { close(descriptor) }
        return flock(descriptor, LOCK_EX | LOCK_NB) == 0
    }
}
