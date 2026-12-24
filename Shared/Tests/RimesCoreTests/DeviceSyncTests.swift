import CryptoKit
import XCTest
@testable import RimesCore

/// Settings sync between devices of one account over a service in memory.
final class DeviceSyncTests: XCTestCase {
    private let commit = SyncedSettings.habit(scheme: "wubi86", option: "rimes_wubi_manual_commit")
    private let width = SyncedSettings.habit(scheme: "wubi86", option: "full_shape")
    private let punctuation = SyncedSettings.habit(scheme: "lingxi_wubi", option: "ascii_punct")
    private let languages = SyncedSettings.translationLanguages
    private let objectName = SettingsSyncObject.settingsClass + "/" + SettingsSyncObject.settingsObject

    private func value(_ device: TestDevice, _ name: String) async -> SyncedSettingValue? { await device.settings.current[name] }
    private func isUpToDate(_ device: TestDevice) async -> Bool {
        if case .upToDate = await device.link.currentState.sync { return true }
        return false
    }

    /// Lets the devices talk until nothing is left to say.
    private func settle(_ devices: TestDevice...) async {
        for _ in 0..<4 { for device in devices { await device.link.refresh() } }
    }

    private func object(_ cloud: MemoryDeviceCloud) async throws -> (version: UInt64, bytes: Data) { try await XCTUnwrapAsync(await cloud.objects[objectName]) }

    /// What is really stored, opened with the key of one of the devices.
    private func stored(_ cloud: MemoryDeviceCloud, _ device: TestDevice) async throws -> SettingsSyncDocument {
        let object = try await object(cloud), key = try XCTUnwrap(device.vault().sync?.key)
        return try SettingsSyncDocument(decoding: SettingsSyncObject.open(object.bytes, key: key, version: object.version))
    }

    private func syncedDevices(mac: [String: SyncedSettingValue] = [:], phone: [String: SyncedSettingValue] = [:]) async throws -> (MemoryDeviceCloud, TestDevice, TestDevice) {
        let (cloud, first, second) = try await pairedDevices(macSettings: mac, phoneSettings: phone)
        await first.link.setSync(true)
        await second.link.setSync(true)
        await settle(first, second)
        let states = await [isUpToDate(first), isUpToDate(second)]
        XCTAssertEqual(states, [true, true])
        return (cloud, first, second)
    }

    // MARK: Joining

    func testTheSecondDeviceTakesOverWhatIsThereAndAddsTheRest() async throws {
        let (cloud, mac, phone) = try await pairedDevices(macSettings: [commit: .flag(true), languages: .text("ja>en")],
                                                          phoneSettings: [commit: .flag(false), width: .flag(true)])
        await mac.link.setSync(true)
        let first = await isUpToDate(mac)
        XCTAssertTrue(first)
        await phone.link.setSync(true)
        var state = await phone.link.currentState.sync
        XCTAssertEqual(state, .waitingForKey)
        var mine = await value(phone, commit)
        XCTAssertEqual(mine, .flag(false), "nothing changes before the key is here")
        await settle(mac, phone)
        state = await phone.link.currentState.sync
        mine = await value(phone, commit)
        let theirs = await [value(phone, languages), value(phone, width), value(mac, width), value(mac, commit)]
        XCTAssertEqual(mine, .flag(true))
        XCTAssertEqual(theirs, [.text("ja>en"), .flag(true), .flag(true), .flag(true)])
        let done = await isUpToDate(phone)
        XCTAssertTrue(done)

        // One key, the same on both, and the service saw neither it nor a setting.
        XCTAssertEqual(try mac.vault().sync?.key, try phone.vault().sync?.key)
        let secret = try XCTUnwrap(mac.vault().sync?.key?.secret)
        for bytes in await cloud.written + cloud.sent {
            XCTAssertNil(bytes.range(of: secret))
            XCTAssertNil(bytes.range(of: Data("habit".utf8)))
        }
    }

    func testDefaultsAreNotChoices() async throws {
        let (cloud, mac, phone) = try await syncedDevices(phone: [languages: .text("en>ja"), SyncedSettings.speakTranslation: .flag(true)])
        let names = try await stored(cloud, mac).items.map(\.name)
        XCTAssertEqual(names, [languages, SyncedSettings.speakTranslation], "the first device had chosen nothing")
        let values = await [value(mac, languages), value(mac, SyncedSettings.speakTranslation)]
        XCTAssertEqual(values, [.text("en>ja"), .flag(true)])
        // Going back to the default is a choice like any other, and arrives as the default itself.
        await phone.settings.set(languages, .text("zh-Hans>en"))
        await settle(phone, mac)
        let back = await value(mac, languages)
        XCTAssertEqual(back, .text("zh-Hans>en"))
        let kept = try await stored(cloud, mac)[languages]?.setting
        XCTAssertEqual(kept, .standard)
    }

    func testTwoDevicesTurningItOnAtOnceEndUpWithOneKey() async throws {
        let (cloud, mac, phone) = try await pairedDevices(macSettings: [commit: .flag(true)], phoneSettings: [width: .flag(true)])
        mac.connection.onNextWrite { await phone.link.setSync(true) }
        await mac.link.setSync(true)
        let state = await mac.link.currentState.sync
        XCTAssertEqual(state, .waitingForKey)
        XCTAssertNil(try mac.vault().sync?.pending, "the key that lost is gone")
        await settle(phone, mac)
        XCTAssertEqual(try mac.vault().sync?.key, try phone.vault().sync?.key)
        for device in [mac, phone] {
            let values = await [value(device, commit), value(device, width)], done = await isUpToDate(device)
            XCTAssertEqual(values, [.flag(true), .flag(true)])
            XCTAssertTrue(done)
        }
        let object = try await object(cloud)
        XCTAssertEqual(object.version, 2)
    }

    func testTurningItOffAndOnAgainJoinsAnew() async throws {
        let (_, mac, phone) = try await syncedDevices(mac: [commit: .flag(true)])
        await phone.link.setSync(false)
        await phone.settings.set(commit, .flag(false))
        await phone.settings.set(width, .flag(true))
        await mac.settings.set(punctuation, .flag(true))
        await settle(mac, phone)
        var mine = await [value(phone, commit), value(phone, punctuation)], state = await phone.link.currentState.sync
        XCTAssertEqual(mine, [.flag(false), .standard])
        XCTAssertEqual(state, .off)
        await phone.link.setSync(true)
        state = await phone.link.currentState.sync
        let isDone = await isUpToDate(phone)
        XCTAssertTrue(isDone, "it still has the key: \(state)")
        mine = await [value(phone, commit), value(phone, punctuation), value(phone, width)]
        XCTAssertEqual(mine, [.flag(true), .flag(true), .flag(true)])
    }

    func testASettingThatIsNewToThisVersionIsNotAChange() async throws {
        let (_, mac, phone) = try await syncedDevices(mac: [commit: .flag(true)])
        // The phone's version did not know `width` yet when it last synced.
        var base = try XCTUnwrap(phone.storage.syncBase())
        base.values[width] = nil
        try phone.storage.save(base: base, device: phone.id())
        await mac.settings.set(width, .flag(true))
        await mac.link.refresh()
        await phone.settings.set(width, .flag(false))
        await settle(phone, mac)
        let values = await [value(phone, width), value(mac, width)]
        XCTAssertEqual(values, [.flag(true), .flag(true)])
    }

    // MARK: Changes

    func testChangesOnBothSidesAreKept() async throws {
        let (cloud, mac, phone) = try await syncedDevices()
        await mac.settings.set(commit, .flag(true))
        await phone.settings.set(width, .flag(true))
        // The phone writes between the Mac's reading and writing.
        mac.connection.onNextWrite { await phone.link.refresh() }
        await settle(mac, phone)
        for device in [mac, phone] {
            let values = await [value(device, commit), value(device, width)]
            XCTAssertEqual(values, [.flag(true), .flag(true)])
        }
        // The later change of one setting wins on both.
        await mac.settings.set(punctuation, .flag(true))
        await mac.link.refresh()
        phone.clock.offset = 5
        await phone.settings.set(punctuation, .flag(false))
        await settle(phone, mac)
        let values = await [value(mac, punctuation), value(phone, punctuation)]
        XCTAssertEqual(values, [.flag(false), .flag(false)])

        // Nothing is written when there is nothing to say.
        let before = await cloud.written.count
        await settle(mac, phone)
        let after = await cloud.written.count
        XCTAssertEqual(before, after)
    }

    func testAChangeArrivesByItself() async throws {
        let (cloud, mac, phone) = try await syncedDevices()
        await mac.link.start()
        try await eventually { await cloud.listenerCount == 1 }
        await phone.settings.set(commit, .flag(true))
        await phone.link.settingsChanged()
        await phone.link.settingsChanged()
        try await eventually { await self.value(mac, self.commit) == .flag(true) }
        await mac.link.stop()
    }

    func testALostAnswerIsNotASecondWrite() async throws {
        let (cloud, mac, _) = try await pairedDevices(macSettings: [commit: .flag(true)])
        await cloud.loseNextWriteAnswer()
        await mac.link.setSync(true)
        let state = await mac.link.currentState.sync
        XCTAssertEqual(state, .failed(.service(.offline)))
        let restarted = mac.restarted()
        await restarted.link.refresh()
        let done = await isUpToDate(restarted), version = try await object(cloud).version
        XCTAssertTrue(done)
        XCTAssertEqual(version, 1)
        XCTAssertNil(try mac.vault().sync?.pending)
        XCTAssertNotNil(try mac.vault().sync?.key)
    }

    func testWhatThisVersionDoesNotKnowIsKept() async throws {
        let (cloud, mac, phone) = try await syncedDevices(mac: [commit: .flag(true)])
        let key = try XCTUnwrap(mac.vault().sync?.key), object = try await object(cloud), device = try phone.id()
        var document = try await stored(cloud, mac)
        document.set(try SettingsSyncItem(name: "zz/later", modifiedAt: 5, device: device, type: 9, value: Data([1, 2, 3])))
        document.set(try SettingsSyncItem(name: "zz/text", modifiedAt: 5, device: device, type: 2, value: Data("新的".utf8)))
        // A known setting with a value that makes no sense here.
        document.set(try SettingsSyncItem(name: languages, value: .text("en>en"), modifiedAt: 9_999_999_999_999, device: device))
        await cloud.replaceObject(objectName, version: object.version + 1, bytes: try SettingsSyncObject.seal(document.encoded(), key: key, version: object.version + 1))
        await mac.settings.set(width, .flag(true))
        await mac.link.refresh()
        let after = try await stored(cloud, mac), mine = await value(mac, languages)
        XCTAssertEqual(after["zz/later"]?.value, Data([1, 2, 3]))
        XCTAssertEqual(after["zz/text"]?.setting, .text("新的"))
        XCTAssertEqual(after[languages]?.setting, .text("en>en"), "not applied, and not overwritten either")
        XCTAssertEqual(after[width]?.setting, .flag(true))
        XCTAssertEqual(mine, .standard)
    }

    func testSettingsThatCannotBeAppliedAreLeftAlone() async throws {
        let (cloud, mac, phone) = try await syncedDevices()
        await mac.settings.set(commit, .flag(true))
        await mac.link.refresh()
        await phone.settings.set(refuses: true)
        await phone.link.refresh()
        var state = await phone.link.currentState.sync, mine = await value(phone, commit)
        XCTAssertEqual(state, .failed(.couldNotApply))
        XCTAssertEqual(mine, .standard)
        let version = try await object(cloud).version
        await phone.settings.set(refuses: false)
        await phone.link.refresh()
        mine = await value(phone, commit)
        state = await phone.link.currentState.sync
        let after = try await object(cloud).version
        XCTAssertEqual(mine, .flag(true))
        XCTAssertEqual(version, after, "the phone had nothing to add")
    }

    func testReadingNeedsNoMembership() async throws {
        let (cloud, mac, phone) = try await syncedDevices()
        await mac.settings.set(commit, .flag(true))
        await mac.link.refresh()
        await cloud.setMember(false)
        await phone.link.refresh()
        let mine = await value(phone, commit), done = await isUpToDate(phone)
        XCTAssertEqual(mine, .flag(true))
        XCTAssertTrue(done)
        await phone.settings.set(width, .flag(true))
        await phone.link.refresh()
        let state = await phone.link.currentState.sync
        XCTAssertEqual(state, .failed(.membership))
        await cloud.setMember(true)
        await settle(phone, mac)
        let theirs = await value(mac, width)
        XCTAssertEqual(theirs, .flag(true), "the change was not forgotten")
    }

    // MARK: A service that cannot be trusted

    func testAnOldObjectIsRefused() async throws {
        let (cloud, mac, phone) = try await syncedDevices(mac: [commit: .flag(true)])
        let old = try await object(cloud)
        await mac.settings.set(commit, .flag(false))
        await settle(mac, phone)
        let current = try await object(cloud)
        XCTAssertGreaterThan(current.version, old.version)

        await cloud.replaceObject(objectName, version: old.version, bytes: old.bytes)
        await mac.link.refresh()
        var state = await mac.link.currentState.sync, mine = await value(mac, commit)
        XCTAssertEqual(state, .failed(.rolledBack))
        XCTAssertEqual(mine, .flag(false))

        // Old content under the number of the current one, and another content under the same number.
        await cloud.replaceObject(objectName, version: current.version, bytes: old.bytes)
        await mac.link.refresh()
        state = await mac.link.currentState.sync
        XCTAssertEqual(state, .failed(.unreadable))
        let key = try XCTUnwrap(mac.vault().sync?.key)
        await cloud.replaceObject(objectName, version: current.version, bytes: try SettingsSyncObject.seal(SettingsSyncDocument().encoded(), key: key, version: current.version))
        await mac.link.refresh()
        state = await mac.link.currentState.sync
        mine = await value(mac, commit)
        XCTAssertEqual(state, .failed(.rolledBack))
        XCTAssertEqual(mine, .flag(false))

        // Also after a restart, and nothing was written over it.
        let writes = await cloud.written.count, restarted = mac.restarted()
        await cloud.replaceObject(objectName, version: old.version, bytes: old.bytes)
        await restarted.link.refresh()
        state = await restarted.link.currentState.sync
        let after = await cloud.written.count
        XCTAssertEqual(state, .failed(.rolledBack))
        XCTAssertEqual(writes, after)
    }

    func testANewDeviceKnowsHowFarTheOthersAre() async throws {
        let (cloud, mac, phone) = try await pairedDevices(macSettings: [commit: .flag(true)])
        await mac.link.setSync(true)
        let old = try await object(cloud)
        await mac.settings.set(commit, .flag(false))
        await mac.link.refresh()
        phone.connection.show(CloudObject(epoch: 1, version: old.version, bytes: old.bytes))
        await phone.link.setSync(true)
        await settle(mac, phone)
        let state = await phone.link.currentState.sync, mine = await value(phone, commit)
        XCTAssertEqual(state, .failed(.rolledBack))
        XCTAssertEqual(mine, .standard)
        phone.connection.show(nil)
        await settle(phone)
        let after = await value(phone, commit)
        XCTAssertEqual(after, .flag(false))
    }

    func testAChangedByteIsRefused() async throws {
        let (cloud, mac, phone) = try await syncedDevices(mac: [commit: .flag(true)])
        let object = try await object(cloud)
        for offset in [4, 9, 30, object.bytes.count - 1] {
            var bytes = object.bytes
            bytes[bytes.startIndex + offset] ^= 1
            await cloud.replaceObject(objectName, version: object.version + 1, bytes: bytes)
            await phone.link.refresh()
            let done = await isUpToDate(phone), mine = await value(phone, commit)
            XCTAssertFalse(done, "byte \(offset)")
            XCTAssertEqual(mine, .flag(true))
        }
        let newer = Data("XSS".utf8) + Data([2]) + object.bytes.dropFirst(4)
        await cloud.replaceObject(objectName, version: object.version + 1, bytes: newer)
        await phone.link.refresh()
        let state = await phone.link.currentState.sync
        XCTAssertEqual(state, .failed(.needsUpdate))
        _ = mac
    }

    func testEmptiedStorageStopsUntilTheUserResets() async throws {
        let (cloud, mac, phone) = try await syncedDevices(mac: [commit: .flag(true)])
        await cloud.emptyStorage()
        await settle(mac, phone)
        var states = await [mac.link.currentState.sync, phone.link.currentState.sync]
        XCTAssertEqual(states, [.failed(.rolledBack), .failed(.rolledBack)])
        let objects = await cloud.objects.count
        XCTAssertEqual(objects, 0)

        await phone.settings.set(width, .flag(true))
        await phone.link.resetSync()
        let done = await isUpToDate(phone), object = try await object(cloud)
        XCTAssertTrue(done)
        XCTAssertEqual(object.version, 1)
        XCTAssertEqual(try SettingsSyncObject.head(of: object.bytes).generation, 2)
        await settle(mac, phone)
        states = await [mac.link.currentState.sync]
        let isDone = await isUpToDate(mac), mine = await value(mac, width)
        XCTAssertTrue(isDone, "\(states)")
        XCTAssertEqual(mine, .flag(true))
    }

    func testClearingWhatTheServiceHolds() async throws {
        let (cloud, mac, phone) = try await syncedDevices(mac: [commit: .flag(true)])
        try await mac.link.clearSync()
        await settle(mac, phone)
        let states = await [mac.link.currentState.sync, phone.link.currentState.sync], kept = await [value(mac, commit), value(phone, commit)]
        var count = await cloud.objects.count
        XCTAssertEqual(states, [.off, .failed(.rolledBack)])
        XCTAssertEqual(kept, [.flag(true), .flag(true)])
        XCTAssertEqual(count, 0)
        // Turned on again, the others follow by themselves.
        await mac.settings.set(width, .flag(true))
        await mac.link.setSync(true)
        await settle(mac, phone)
        var done = await [isUpToDate(mac), isUpToDate(phone)], theirs = await value(phone, width)
        XCTAssertEqual(done, [true, true])
        XCTAssertEqual(theirs, .flag(true))
        XCTAssertEqual(try mac.vault().sync?.key?.generation, 2)

        // Also when it was a device that never had sync on.
        let other = TestDevice(cloud, .ios, "另一部手机")
        try await pair(mac, other)
        try await other.link.clearSync()
        await other.link.setSync(true)
        await settle(mac, phone, other, mac)
        done = await [isUpToDate(mac), isUpToDate(other)]
        XCTAssertEqual(done, [true, true])
        XCTAssertEqual(try mac.vault().sync?.key?.generation, 3)

        // Without a connection nothing is cleared, and the user is told so.
        await cloud.setOffline(true)
        do {
            try await other.link.clearSync()
            XCTFail("cleared without a connection")
        } catch {
            XCTAssertEqual(error as? DeviceCloudError, .offline)
        }
        count = await cloud.objects.count
        XCTAssertEqual(count, 1)
        theirs = await value(other, width)
        XCTAssertEqual(theirs, .flag(true))
    }

    func testTurningItOffWhileItRuns() async throws {
        let (_, mac, _) = try await syncedDevices()
        mac.connection.onNextWrite { await mac.link.setSync(false) }
        await mac.settings.set(commit, .flag(true))
        await mac.link.refresh()
        let state = await mac.link.currentState.sync
        XCTAssertEqual(state, .off)
        XCTAssertEqual(try mac.vault().sync?.enabled, false)
    }

    func testResettingWhenNobodyHasTheKey() async throws {
        let (cloud, mac, phone) = try await pairedDevices(macSettings: [commit: .flag(true)], phoneSettings: [width: .flag(true)])
        await mac.link.setSync(true)
        await mac.link.signedOut()
        await phone.link.setSync(true)
        await settle(phone)
        var state = await phone.link.currentState.sync
        XCTAssertEqual(state, .waitingForKey)
        // Pressed while something else is under way, it still happens.
        async let other: Void = phone.link.refresh()
        async let reset: Void = phone.link.resetSync()
        _ = await (other, reset)
        try await eventually { await self.isUpToDate(phone) }
        state = await phone.link.currentState.sync
        let object = try await object(cloud), document = try await stored(cloud, phone)
        XCTAssertEqual(object.version, 2, "\(state)")
        XCTAssertEqual(document.items.map(\.name), [width])
    }

    // MARK: Removing a device

    private func threeDevices() async throws -> (MemoryDeviceCloud, TestDevice, TestDevice, TestDevice) {
        let (cloud, mac, phone) = try await syncedDevices(mac: [commit: .flag(true)])
        let lost = TestDevice(cloud, .ios, "丢了的手机")
        try await pair(mac, lost)
        await lost.link.setSync(true)
        await settle(mac, lost, phone)
        let done = await isUpToDate(lost)
        XCTAssertTrue(done)
        XCTAssertEqual(try lost.vault().sync?.key, try mac.vault().sync?.key)
        return (cloud, mac, phone, lost)
    }

    private func assertLockedOut(_ lost: TestDevice, _ cloud: MemoryDeviceCloud, generation: UInt32, file: StaticString = #filePath, line: UInt = #line) async throws {
        let object = try await object(cloud), vault = try lost.vault()
        XCTAssertGreaterThanOrEqual(try SettingsSyncObject.head(of: object.bytes).generation, generation, file: file, line: line)
        for key in [vault.sync?.key, vault.sync?.pending].compactMap({ $0 }) + (vault.sync?.offered ?? []) {
            XCTAssertThrowsError(try SettingsSyncObject.open(object.bytes, key: key, version: object.version), file: file, line: line)
        }
    }

    func testRemovingADeviceReplacesTheKey() async throws {
        let (cloud, mac, phone, lost) = try await threeDevices()
        // The last answer is lost, so the key has to be found again.
        await cloud.loseNextWriteAnswer()
        await mac.link.remove(try lost.id())
        XCTAssertEqual(try mac.vault().sync?.isReplacingKey, true)
        await settle(mac, phone)
        XCTAssertEqual(try mac.vault().sync?.isReplacingKey, false)
        XCTAssertEqual(try mac.vault().sync?.key?.generation, 2)
        XCTAssertEqual(try mac.vault().sync?.key, try phone.vault().sync?.key)
        XCTAssertEqual(try phone.vault().removed, [try lost.id()], "whoever has the new key knows whom not to give it")
        try await assertLockedOut(lost, cloud, generation: 2)
        await phone.settings.set(width, .flag(true))
        await settle(phone, mac)
        let mine = await value(mac, width)
        XCTAssertEqual(mine, .flag(true))
    }

    func testAnotherDeviceReplacesTheKeyWhenTheOneRemovingCannot() async throws {
        // Off, and on but without the key.
        for waits in [false, true] {
            let (cloud, mac, phone, lost) = try await threeDevices()
            await mac.link.setSync(false)
            if waits {
                var vault = try mac.vault()
                vault.sync = .init(enabled: true)
                try mac.storage.save(vault)
                await mac.link.look()
            }
            await mac.link.remove(try lost.id())
            await settle(phone, mac)
            XCTAssertEqual(try phone.vault().sync?.key?.generation, 2)
            XCTAssertEqual(try phone.vault().sync?.isReplacingKey, false)
            try await assertLockedOut(lost, cloud, generation: 2)
        }
    }

    func testAComputerNobodyToldLearnsOfTheRemovalWithTheKey() async throws {
        let (cloud, mac, phone, lost) = try await threeDevices()
        // Computers are not paired with each other: this one hears of the removal only from the phone.
        let other = TestDevice(cloud, .macos, "另一台 Mac")
        try await pair(other, phone)
        try await pair(other, lost)
        await other.link.setSync(true)
        await settle(other, phone, lost, mac)
        let ready = await isUpToDate(other)
        XCTAssertTrue(ready)
        await mac.link.remove(try lost.id())
        await settle(mac, phone, other)
        XCTAssertEqual(try other.vault().sync?.key, try mac.vault().sync?.key)
        XCTAssertEqual(try other.vault().sync?.key?.generation, 2, "the lost phone cannot know it, so it is not replaced once more")
        XCTAssertEqual(try other.vault().removed, [try lost.id()], "or it would hand the new key to the lost phone")
        let phones = await other.link.currentState.phones.map(\.id)
        XCTAssertEqual(phones, [try phone.id()])
        try await assertLockedOut(lost, cloud, generation: 2)
    }

    func testTwoDevicesReplacingTheKeyAtOnceAgreeInTheEnd() async throws {
        let (cloud, mac, phone, lost) = try await threeDevices()
        let gone = try lost.id()
        mac.connection.onNextWrite { await phone.link.remove(gone) }
        await mac.link.remove(gone)
        await settle(mac, phone)
        XCTAssertEqual(try mac.vault().sync?.key, try phone.vault().sync?.key)
        XCTAssertEqual(try mac.vault().sync?.isReplacingKey, false)
        XCTAssertEqual(try phone.vault().sync?.isReplacingKey, false)
        let done = await [isUpToDate(mac), isUpToDate(phone)]
        XCTAssertEqual(done, [true, true])
        try await assertLockedOut(lost, cloud, generation: 2)
    }

    func testAnOldKeyIsNotGivenAwayAfterARemoval() async throws {
        let (cloud, mac, phone, lost) = try await threeDevices()
        let old = try XCTUnwrap(mac.vault().sync?.key)
        func answers() async throws -> Int {
            let request = try DeviceEnvelope.seal(.syncKeyRequest(keyID: old.id), from: phone.identity(), to: mac.ownRecord(), now: Date())
            func answers() throws -> Int { try mac.storage.outbox().entries.filter { if case .answer = $0.kind { return true } else { return false } }.count }
            let before = try answers()
            await cloud.inject(request.bytes, to: try mac.id(), from: try phone.id())
            await mac.link.refresh()
            return try answers() - before
        }
        // Without a membership nothing is sent or written, so what the Mac wants to say stays in its outbox.
        await cloud.setMember(false)
        var count = try await answers()
        XCTAssertEqual(count, 1)
        await mac.link.remove(try lost.id())
        XCTAssertEqual(try mac.vault().sync?.isReplacingKey, true)
        count = try await answers()
        XCTAssertEqual(count, 0)
        let state = await mac.link.currentState.sync
        XCTAssertEqual(state, .failed(.membership))
        await cloud.setMember(true)
        await settle(mac, phone)
        try await assertLockedOut(lost, cloud, generation: 2)
        XCTAssertEqual(try mac.vault().sync?.key, try phone.vault().sync?.key)
    }

    /// The one that removed a device says that it replaces the key, and is not seen again.
    func testTheOthersReplaceTheKeyAfterADay() async throws {
        let (cloud, mac, phone, lost) = try await threeDevices()
        mac.connection.onNextWrite { throw DeviceCloudError.offline }
        await mac.link.remove(try lost.id())
        XCTAssertEqual(try mac.vault().sync?.key?.generation, 1)
        for hours in [0, 23] {
            phone.clock.offset = TimeInterval(hours) * 3_600
            await phone.link.refresh()
            XCTAssertEqual(try phone.vault().removed, [try lost.id()])
            XCTAssertEqual(try phone.vault().sync?.key?.generation, 1, "somebody else does it")
            XCTAssertEqual(try phone.vault().sync?.isReplacingKey, true)
        }
        phone.clock.offset = 25 * 3_600
        await phone.restarted().link.refresh()
        XCTAssertEqual(try phone.vault().sync?.key?.generation, 2)
        XCTAssertEqual(try phone.vault().sync?.isReplacingKey, false)
        try await assertLockedOut(lost, cloud, generation: 2)
        mac.clock.offset = 25 * 3_600
        await settle(mac, phone)
        XCTAssertEqual(try mac.vault().sync?.key, try phone.vault().sync?.key)
        XCTAssertEqual(try mac.vault().sync?.key?.generation, 2, "once is enough")
    }

    /// While the app runs nobody has to open anything for that.
    func testTheDayIsNotForgotten() async throws {
        let (_, mac, phone, lost) = try await threeDevices()
        mac.connection.onNextWrite { throw DeviceCloudError.offline }
        await mac.link.remove(try lost.id())
        await phone.link.refresh()
        phone.clock.offset = DeviceLink.replacementTime - 2
        phone.clock.start()
        await phone.link.start()
        XCTAssertEqual(try phone.vault().sync?.key?.generation, 1)
        try await eventually { try phone.vault().sync?.key?.generation == 2 }
        await phone.link.stop()
    }

    /// Somebody else read the code from the screen as well. By the time that shows, the phone that
    /// was allowed may have been given the key.
    func testAPairingThatIsUndoneTakesTheKeyWithIt() async throws {
        let cloud = MemoryDeviceCloud(), mac = TestDevice(cloud, .macos, "Mac", settings: [commit: .flag(true)])
        let phone = TestDevice(cloud, .ios, "手机"), other = TestDevice(cloud, .ios, "别人的")
        await mac.link.setSync(true)
        let code = try await mac.showCode()
        await phone.link.scan(code)
        try await eventually { await mac.link.currentState.pairing == .asking(name: "手机", platform: .ios) }
        await mac.link.allowPairing()
        try await eventually { await mac.link.currentState.pairing == .paired(name: "手机") }
        await phone.link.setSync(true)
        await settle(mac, phone)
        XCTAssertEqual(try phone.vault().sync?.key, try mac.vault().sync?.key)
        let known = try phone.vault().sync?.key
        await other.link.scan(code)
        await mac.link.refresh()
        try await eventually { await mac.link.currentState.pairing == .failed(.codeSeenElsewhere) }
        try await eventually { try mac.vault().sync?.key?.generation == 2 }
        let object = try await object(cloud)
        XCTAssertThrowsError(try SettingsSyncObject.open(object.bytes, key: XCTUnwrap(known), version: object.version))
        XCTAssertEqual(try mac.vault().removed, [])
    }

    // MARK: Limits

    /// An object nobody can read. What it says about its key is not vouched for by anybody.
    private func unreadable(generation: UInt32) -> Data {
        var writer = ByteWriter(Data("XSS".utf8))
        writer.integer(UInt8(1))
        writer.integer(generation)
        writer.raw(Data(count: 16 + 12 + 16 + 3))
        return writer.data
    }

    func testStartingAnewOverWhateverTheServiceShows() async throws {
        let last = UInt32(Int32.max)
        // Followed as far as it can be true, and not beyond: one large number would otherwise use up all there are.
        for (shown, expected) in [(0, 2), (1, 2), (7, 8), (1_001_000, 1_001_001), (1_001_001, 2), (last - 1, 2), (last, 2), (last + 1, 2), (.max, 2)] as [(UInt32, UInt32)] {
            for clears in [false, true] {
                let (cloud, mac, _) = try await pairedDevices()
                await mac.link.setSync(true)
                await cloud.replaceObject(objectName, version: 5, bytes: unreadable(generation: shown))
                if clears {
                    try await mac.link.clearSync()
                    await mac.link.setSync(true)
                } else {
                    await mac.link.resetSync()
                }
                let done = await isUpToDate(mac)
                XCTAssertTrue(done, "\(shown)")
                XCTAssertEqual(try mac.vault().sync?.key?.generation, expected, "\(shown)")
            }
        }
    }

    func testAVersionNobodyCanHaveCountedToIsNotUsed() async throws {
        let wrong = SettingsSyncState.failed(.service(.other("bad_response")))
        for version in [UInt64(Int64.max) + 1, .max] {
            let (cloud, mac, _) = try await pairedDevices()
            await mac.link.setSync(true)
            let good = try await object(cloud)
            await cloud.replaceObject(objectName, version: version, bytes: unreadable(generation: 1))
            await mac.link.refresh()
            var state = await mac.link.currentState.sync
            XCTAssertEqual(state, wrong)
            await mac.link.resetSync()
            state = await mac.link.currentState.sync
            XCTAssertEqual(state, wrong)
            // The same in the answer to a write.
            mac.connection.show(CloudObject(epoch: 1, version: good.version, bytes: good.bytes))
            await mac.link.resetSync()
            state = await mac.link.currentState.sync
            XCTAssertEqual(state, wrong)
        }
    }

    func testAKeyFromFarAheadIsNotTaken() async throws {
        let (cloud, mac, phone) = try await syncedDevices(), before = try mac.vault()
        for generation in [1_001_001, UInt32(Int32.max)] {
            let grant = DeviceSyncKeyGrant(key: try .init(generation: generation), versions: [.init(className: "settings", object: "shared", version: 99)], removed: [DeviceIdentity().id])
            let sealed = try DeviceEnvelope.seal(.syncKey(grant), from: phone.identity(), to: mac.ownRecord(), now: Date())
            await cloud.inject(sealed.bytes, to: try mac.id(), from: try phone.id())
            await mac.link.refresh()
            XCTAssertEqual(try mac.vault(), before, "nothing of it is used")
        }
        let done = await isUpToDate(mac)
        XCTAssertTrue(done)
    }

    /// Where the versions begin again at 1, an object from the first time fits in the place of the
    /// new one in everything but the key.
    func testEveryNewStartHasANewKey() async throws {
        let (cloud, mac, _) = try await pairedDevices()
        await mac.link.setSync(true)
        var keys = [try XCTUnwrap(mac.vault().sync?.key)], old: [Data] = []
        for round in 0..<4 {
            let bytes = try await object(cloud).bytes
            old.append(bytes)
            switch round {
            case 0:
                await cloud.emptyStorage()
                await mac.link.refresh()
                let state = await mac.link.currentState.sync
                XCTAssertEqual(state, .failed(.rolledBack), "that is for the user to decide")
                await mac.link.resetSync()
            case 1:
                try await mac.link.clearSync()
                await mac.link.setSync(true)
            case 2:
                // The first write is lost on its way, and the second is another start.
                await cloud.emptyStorage()
                mac.connection.onNextWrite { throw DeviceCloudError.offline }
                await mac.link.resetSync()
                // It may have arrived all the same, so its key is used up as well.
                keys.append(try XCTUnwrap(mac.vault().sync?.pending))
                await mac.link.resetSync()
            default:
                await mac.link.resetSync()
            }
            let done = await isUpToDate(mac)
            XCTAssertTrue(done, "round \(round)")
            let key = try XCTUnwrap(mac.vault().sync?.key), object = try await object(cloud)
            XCTAssertGreaterThan(key.generation, keys[keys.count - 1].generation)
            XCTAssertFalse(keys.contains { $0.secret == key.secret })
            for bytes in old { XCTAssertThrowsError(try SettingsSyncObject.open(bytes, key: key, version: object.version)) }
            keys.append(key)
        }
    }

    func testDocumentLimits() throws {
        let device = DeviceIdentity().id
        func items(_ count: Int, bytes: Int = 1) throws -> [SettingsSyncItem] {
            try (0..<count).map { try SettingsSyncItem(name: "x/\($0)", modifiedAt: 1, device: device, type: 2, value: Data(repeating: 97, count: bytes)) }
        }
        XCTAssertNoThrow(try SettingsSyncDocument(items(1_000)).encoded())
        XCTAssertThrowsError(try SettingsSyncDocument(items(1_001)).encoded())
        XCTAssertThrowsError(try SettingsSyncDocument(items(100, bytes: 4_096)).encoded())
        XCTAssertThrowsError(try SettingsSyncDocument(items(2) + items(1)), "a name twice")
        XCTAssertThrowsError(try SettingsSyncItem(name: "x", modifiedAt: 1, device: device, type: 2, value: Data(repeating: 97, count: 4_097)))
        XCTAssertThrowsError(try SettingsSyncKey(generation: 0))
        XCTAssertThrowsError(try SettingsSyncKey(generation: UInt32(Int32.max) + 1))
    }

    func testAClockThatRanAheadDoesNotKeepItsChoice() async throws {
        let (_, mac, phone) = try await syncedDevices()
        phone.clock.offset = 86_400 * 365
        await phone.settings.set(commit, .flag(true))
        await phone.link.syncNow()
        await mac.link.syncNow()
        await mac.settings.set(commit, .flag(false))
        await mac.link.syncNow()
        await phone.link.syncNow()
        let values = await [value(mac, commit), value(phone, commit)]
        XCTAssertEqual(values, [.flag(false), .flag(false)])
    }

    func testEveryNameHasAPlaceInTheListShownToTheUser() {
        XCTAssertEqual(SyncedSettings.names.count, 12)
        XCTAssertEqual(SyncedSettings.groups.flatMap(\.names).count, 12)
        for name in SyncedSettings.names { XCTAssertTrue(SyncedSettings.accepts(.standard, for: name)) }
        XCTAssertFalse(SyncedSettings.accepts(.flag(true), for: "ai/key"))
        XCTAssertFalse(SyncedSettings.accepts(.flag(true), for: languages))
        XCTAssertFalse(SyncedSettings.accepts(.text("x"), for: commit))
        for text in ["en>en", "en", "en>", ">en", "en>zh-Hans>ja", "e>zh", "en> zh", "en>中文"] { XCTAssertNil(SyncedSettings.languages(.text(text)), text) }
        XCTAssertNotNil(SyncedSettings.languages(.text("zh-Hans>en")))
    }
}
