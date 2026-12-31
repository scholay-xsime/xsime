import XCTest
#if canImport(FoundationNetworking)
import FoundationNetworking
#endif
@testable import RimesCore

/// What the user does on the site's pages, and what its owner does at the Center.
private final class CenterPages: @unchecked Sendable {
    let address: String
    let email = "swift-\(UUID().uuidString.prefix(8).lowercased())@example.test"
    private let password = "stand-in-only-\(UUID().uuidString)"
    private let browser = URLSession(configuration: .ephemeral)
    private var csrf: String?
    private var isRegistered = false

    init(address: String) { self.address = address }

    @discardableResult
    func call(_ path: String, _ body: [String: Any]? = nil) async throws -> [String: Any] {
        var call = URLRequest(url: URL(string: address + path)!)
        if let body {
            call.httpMethod = "POST"
            call.httpBody = try JSONSerialization.data(withJSONObject: body)
            call.setValue("application/json", forHTTPHeaderField: "Content-Type")
            call.setValue(address, forHTTPHeaderField: "Origin")
        }
        if let csrf { call.setValue(csrf, forHTTPHeaderField: "X-RSSD-CSRF") }
        let (data, response) = try await browser.data(for: call)
        let status = (response as? HTTPURLResponse)?.statusCode ?? 0
        guard (200..<300).contains(status), let json = try JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            throw ServiceError(status: status, code: path, message: String(decoding: data, as: UTF8.self))
        }
        return json
    }

    /// Registers the first time, and agrees to the sign-in that `page` asks for.
    func agree(to page: URL) async throws -> URL {
        let session = try await call("/api/account/session")
        csrf = session["csrf"] as? String
        if !(session["account"] is [String: Any]) {
            // Few may register from one address in an hour.
            try await forgetCounts()
            try await call(isRegistered ? "/api/account/sign-in" : "/api/account/register", ["email": email, "password": password])
            isRegistered = true
        }
        let asked = try Dictionary(uniqueKeysWithValues: [("clientId", "client_id"), ("redirectUri", "redirect_uri"), ("codeChallenge", "code_challenge"),
                                                          ("codeChallengeMethod", "code_challenge_method"), ("state", "state")].map { field, name in
            (field, try XCTUnwrap(URLComponents(url: page, resolvingAgainstBaseURL: false)?.queryItems?.first { $0.name == name }?.value))
        })
        try await call("/api/account/authorize/check", asked)
        let agreed = try await call("/api/account/authorize", asked)
        return try XCTUnwrap((agreed["callback"] as? String).flatMap(URL.init(string:)))
    }

    func setMember(_ isMember: Bool) async throws {
        try await call("/local/membership", ["email": email, "until": isMember ? ISO8601DateFormatter().string(from: Date() + 90 * 86_400) : NSNull()])
    }
    func endSignIns() async throws { try await call("/local/sign-out", ["email": email]) }
    func forgetCounts() async throws { try await call("/local/counts/clear", [:]) }
}

/// The devices and the Center's own code: rssd-center's `rssd/local-site/serve.cjs --client
/// xsime=xsime://sign-in`, whose address is XSIME_E2E_URL. Without an address only the stand-in
/// is held to the rules. Run these one after the other: they share the service's counts.
final class DeviceCenterTests: XCTestCase {
    private func pages() throws -> CenterPages {
        guard let address = ProcessInfo.processInfo.environment["XSIME_E2E_URL"], !address.isEmpty else { throw XCTSkip("XSIME_E2E_URL is not set") }
        return CenterPages(address: address)
    }

    // MARK: Rules

    /// What all the other tests take for granted about the service. `signIn` starts one more
    /// sign-in to the same account.
    private func checkRules(signIn: () async throws -> DeviceCloud, setMember: (Bool) async throws -> Void, endSignIns: () async throws -> Void,
                            forgetCounts: () async throws -> Void) async throws {
        func expect(_ expected: DeviceCloudError?, _ what: String, line: UInt = #line, _ work: () async throws -> Void) async {
            var found: DeviceCloudError?
            do { try await work() } catch { found = error as? DeviceCloudError ?? .other("\(error)") }
            XCTAssertEqual(found, expected, what, line: line)
        }
        func record(_ identity: DeviceIdentity, _ sequence: UInt64 = 1, name: String = "测试") throws -> Data {
            try DeviceRecord(identity: identity, platform: .macos, name: name, sequence: sequence).signed
        }
        let one = try await signIn(), two = try await signIn(), a = DeviceIdentity(), b = DeviceIdentity(), week = Date() + 7 * 86_400
        try await setMember(true)

        // Devices.
        await expect(.notRegistered, "nobody knows whose inbox it is") { _ = try await one.inbox(after: nil) }
        await expect(.notRegistered, "nor who sends") { try await one.send(Data([1]), id: DeviceRandom.bytes(16), to: b.id, expiresAt: week) }
        await expect(.other("account_device_invalid"), "no record") { try await one.register(record: Data([1])) }
        let first = try record(a)
        try await one.register(record: first)
        try await one.register(record: first)
        await expect(.staleRecord(1), "changed under the same number") { try await one.register(record: record(a, name: "改过")) }
        let renewed = try record(a, 2, name: "改过"), other = try record(b)
        try await one.register(record: renewed)
        await expect(.deviceBound, "a second device on one sign-in") { try await one.register(record: other) }
        try await two.register(record: other)
        let list = try await one.devices()
        XCTAssertFalse(list.account.isEmpty)
        XCTAssertTrue([renewed, other].allSatisfy(list.devices.map(\.record).contains), "each record as it was signed")
        XCTAssertEqual(list.devices.filter(\.isCurrent).map(\.record), [renewed])

        // The relay.
        let id = DeviceRandom.bytes(16)
        await expect(.unknownRecipient, "a stranger") { try await one.send(Data([1]), id: id, to: DeviceIdentity().id, expiresAt: week) }
        await expect(.expired, "over before it is sent") { try await one.send(Data([1]), id: id, to: b.id, expiresAt: Date() - 60) }
        try await one.send(Data([1]), id: id, to: b.id, expiresAt: week)
        try await one.send(Data([2]), id: id, to: b.id, expiresAt: week)
        try await one.send(Data([3]), id: DeviceRandom.bytes(16), to: b.id, expiresAt: nil)
        try await one.send(Data([4]), id: DeviceRandom.bytes(16), to: b.id, expiresAt: week + 30 * 86_400)
        var page = try await two.inbox(after: nil)
        XCTAssertEqual(page.items.map(\.bytes), [Data([1]), Data([3]), Data([4])], "one number is one envelope, in the order they came")
        XCTAssertFalse(page.more)
        let receipts = page.items.map(\.receipt)
        page = try await two.inbox(after: receipts[1])
        XCTAssertEqual(page.items.map(\.receipt), [receipts[2]])
        await expect(nil, "somebody else's receipts") { try await one.acknowledge(receipts) }
        try await two.acknowledge(receipts)
        await expect(nil, "acknowledged twice") { try await two.acknowledge(receipts) }
        page = try await two.inbox(after: nil)
        XCTAssertEqual(page.items.count, 0)
        try await one.send(Data([5]), id: id, to: b.id, expiresAt: week)
        page = try await two.inbox(after: nil)
        XCTAssertEqual(page.items.map(\.bytes), [Data([5])], "a number is free again once its envelope was fetched")
        try await two.acknowledge(page.items.map(\.receipt))

        await expect(nil, "the largest") { try await one.send(Data(repeating: 1, count: 98_304), id: DeviceRandom.bytes(16), to: b.id, expiresAt: week) }
        await expect(.tooLarge, "one byte more") { try await one.send(Data(repeating: 1, count: 98_305), id: DeviceRandom.bytes(16), to: b.id, expiresAt: week) }
        try await setMember(false)
        await expect(.membership, "sending is for members") { try await one.send(Data([1]), id: DeviceRandom.bytes(16), to: b.id, expiresAt: week) }
        page = try await two.inbox(after: nil)
        XCTAssertEqual(page.items.map(\.bytes.count), [98_304], "receiving is not")
        try await two.acknowledge(page.items.map(\.receipt))
        try await setMember(true)

        for number in 0..<200 {
            if number % 50 == 0 { try await forgetCounts() }
            try await one.send(Data([UInt8(number)]), id: DeviceRandom.bytes(16), to: b.id, expiresAt: week)
        }
        await expect(.recipientFull, "two hundred are waiting") { try await one.send(Data([1]), id: DeviceRandom.bytes(16), to: b.id, expiresAt: week) }
        var numbers: [UInt8] = [], last: String?
        repeat {
            page = try await two.inbox(after: last)
            XCTAssertLessThanOrEqual(page.items.count, 50)
            numbers += page.items.compactMap(\.bytes.first)
            last = page.items.last?.receipt
        } while page.more && last != nil
        XCTAssertEqual(numbers, (0..<200).map { UInt8($0) }, "page after page, every one once")

        // Storage.
        let settings = SettingsSyncObject.settingsClass, name = SettingsSyncObject.settingsObject
        var object = try await one.object(className: settings, object: name)
        XCTAssertEqual(object, CloudObject(epoch: object.epoch, version: 0, bytes: nil))
        let empty = object
        var written = try await one.write(Data([1]), className: settings, object: name, over: empty)
        XCTAssertEqual(written, .written(version: 1))
        written = try await two.write(Data([2]), className: settings, object: name, over: empty)
        XCTAssertEqual(written, .conflict(CloudObject(epoch: empty.epoch, version: 1, bytes: Data([1]))))
        object = try await two.object(className: settings, object: name)
        written = try await two.write(Data([2]), className: settings, object: name, over: object)
        XCTAssertEqual(written, .written(version: 2))
        try await setMember(false)
        object = try await one.object(className: settings, object: name)
        XCTAssertEqual(object, CloudObject(epoch: empty.epoch, version: 2, bytes: Data([2])), "reading is for everybody")
        await expect(.membership, "writing is for members") { [object] in _ = try await one.write(Data([3]), className: settings, object: name, over: object) }
        try await one.clear(epoch: empty.epoch)
        try await setMember(true)
        await expect(.epochChanged, "emptied since") { [object] in _ = try await two.write(Data([3]), className: settings, object: name, over: object) }
        await expect(.epochChanged, "emptied twice by mistake") { try await two.clear(epoch: empty.epoch) }
        object = try await two.object(className: settings, object: name)
        XCTAssertEqual(object, CloudObject(epoch: empty.epoch + 1, version: 0, bytes: nil))

        // The stream. One for a sign-in: the second ends the first.
        let events = Events(try await two.events())
        try await eventually("ready") { events.all.first == .ready }
        try await forgetCounts()
        written = try await one.write(Data([4]), className: settings, object: name, over: object)
        try await eventually("storage") { events.all.contains(.storage) }
        try await one.register(record: record(a, 3))
        try await eventually("devices") { events.all.contains(.devices) }
        while case let some = try await two.inbox(after: nil), !some.items.isEmpty { try await two.acknowledge(some.items.map(\.receipt)) }
        try await one.send(Data([6]), id: DeviceRandom.bytes(16), to: b.id, expiresAt: week)
        try await eventually("relay") { events.all.contains(.relay) }
        let second = Events(try await two.events())
        try await eventually("replaced") { events.isOver && events.all.last == .replaced }
        XCTAssertNil(events.error)

        // Removing ends the sign-in, for good as far as these keys go.
        try await one.remove(b.id)
        try await eventually("the removed one hears of it") { second.error == .signedOut }
        await expect(.signedOut, "its sign-in is over") { _ = try await two.inbox(after: nil) }
        await expect(nil, "removed twice") { try await one.remove(b.id) }
        let again = try await signIn()
        await expect(.deviceRemoved, "the same keys") { try await again.register(record: record(b, 2)) }
        await expect(nil, "new ones") { try await again.register(record: record(DeviceIdentity())) }

        // So does the service, for everybody.
        let third = Events(try await again.events())
        try await eventually("a stream") { !third.all.isEmpty }
        try await endSignIns()
        try await eventually("the stream says so") { third.error == .signedOut }
        await expect(.signedOut, "all sign-ins are over") { _ = try await one.inbox(after: nil) }
    }

    /// What a stream says, and how it ends.
    private final class Events: @unchecked Sendable {
        private let lock = NSLock()
        private var said: [DeviceCloudEvent] = [], ended = false, failure: DeviceCloudError?
        var all: [DeviceCloudEvent] { lock.withLock { said } }
        var isOver: Bool { lock.withLock { ended } }
        var error: DeviceCloudError? { lock.withLock { failure } }

        init(_ stream: AsyncThrowingStream<DeviceCloudEvent, Error>) {
            Task {
                var failure: DeviceCloudError?
                do {
                    for try await event in stream { lock.withLock { said.append(event) } }
                } catch { failure = error as? DeviceCloudError ?? .other("\(error)") }
                lock.withLock { [failure] in (ended, self.failure) = (true, failure) }
            }
        }
    }

    func testTheRulesOfTheStandIn() async throws {
        let cloud = MemoryDeviceCloud()
        try await checkRules(signIn: { cloud.signIn() }, setMember: { await cloud.setMember($0) }, endSignIns: { await cloud.endSignIns() }, forgetCounts: {})

        // Nothing waits for longer than a week, whatever its sender says.
        let one = cloud.signIn(), me = DeviceIdentity(), now = Date()
        try await one.register(record: DeviceRecord(identity: me, platform: .macos, name: "测试", sequence: 1).signed)
        for end in [nil, now + 30 * 86_400, now + 86_400] { try await one.send(Data([1]), id: DeviceRandom.bytes(16), to: me.id, expiresAt: end) }
        for (days, left) in [(0, 3), (2, 2), (8, 0)] {
            await cloud.setClock(ahead: TimeInterval(days) * 86_400)
            let waiting = try await one.inbox(after: nil).items.count
            XCTAssertEqual(waiting, left, "after \(days) days")
        }
    }

    func testTheRulesOfTheCenter() async throws {
        let pages = try pages()
        func signIn() async throws -> SiteDeviceCloud {
            let account = ServiceAccount(store: SessionStore()), request = try await account.beginSignIn(address: pages.address)
            _ = try await account.completeSignIn(request, callback: try await pages.agree(to: request.url), deviceName: "Swift test")
            return SiteDeviceCloud(account: account)
        }
        // The stand-in has no such limit: too many questions are something to wait for.
        let one = try await signIn()
        try await one.register(record: DeviceRecord(identity: DeviceIdentity(), platform: .ios, name: "测试", sequence: 1).signed)
        var refusal: DeviceCloudError?
        for _ in 0..<130 where refusal == nil {
            do { _ = try await one.inbox(after: nil) } catch { refusal = error as? DeviceCloudError }
        }
        XCTAssertEqual(refusal, .busy)
        try await pages.forgetCounts()
        try await checkRules(signIn: signIn, setMember: pages.setMember, endSignIns: pages.endSignIns, forgetCounts: pages.forgetCounts)
    }

    // MARK: Two devices

    /// A device signed in as the app does it. Its account and its keys go by one clock.
    private func device(_ platform: DevicePlatform, _ name: String, _ pages: CenterPages, settings: [String: SyncedSettingValue] = [:]) async throws -> TestDevice {
        let clock = TestClock(), cloud = SiteDeviceCloud(account: ServiceAccount(store: SessionStore(), now: { clock.now }))
        let device = TestDevice(TestConnection(cloud, session: UUID()), platform, name, settings: settings, clock: clock, pace: 0.5)
        addTeardownBlock { await device.link.stop() }
        try await signIn(device, pages)
        return device
    }

    private func account(_ device: TestDevice) throws -> ServiceAccount { try XCTUnwrap(device.connection.base as? SiteDeviceCloud).account }

    private func signIn(_ device: TestDevice, _ pages: CenterPages) async throws {
        let account = try account(device), request = try await account.beginSignIn(address: pages.address)
        _ = try await account.completeSignIn(request, callback: try await pages.agree(to: request.url), deviceName: device.name)
        await device.link.accountChanged()
        await device.link.loadDevices()
    }

    private func setMember(_ isMember: Bool, _ pages: CenterPages, _ devices: TestDevice...) async throws {
        try await pages.setMember(isMember)
        for device in devices {
            _ = try await account(device).refreshAccount()
            await device.link.refresh()
            let state = await device.link.currentState
            XCTAssertEqual([state.canSend, state.canSync], [isMember, isMember])
        }
    }

    private func pairedMembers(_ pages: CenterPages, macSettings: [String: SyncedSettingValue] = [:], phoneSettings: [String: SyncedSettingValue] = [:]) async throws -> (mac: TestDevice, phone: TestDevice) {
        let mac = try await device(.macos, "测试 Mac", pages, settings: macSettings), phone = try await device(.ios, "测试 iPhone", pages, settings: phoneSettings)
        await mac.link.loadDevices()
        let seen = await mac.link.currentState.unpaired.map(\.name)
        XCTAssertEqual(seen, ["测试 iPhone"], "in the list, and not trusted")
        try await setMember(true, pages, mac, phone)
        try await pair(mac, phone)
        return (mac, phone)
    }

    /// One more phone, paired with the Mac.
    private func another(_ name: String, with mac: TestDevice, _ pages: CenterPages) async throws -> TestDevice {
        let phone = try await device(.ios, name, pages)
        _ = try await account(phone).refreshAccount()
        await phone.link.refresh()
        try await pair(mac, phone)
        return phone
    }

    private func pass(_ seconds: TimeInterval, _ devices: TestDevice...) { devices.forEach { $0.clock.offset += seconds } }

    /// Every day: each hears from the service at once, and nobody has to ask for anything.
    func testTextsArriveByThemselves() async throws {
        let pages = try pages(), (mac, phone) = try await pairedMembers(pages)
        for device in [mac, phone] {
            await device.link.start()
            try await eventually("a stream") { device.connection.streamCount == 1 }
        }
        // As long as a text and its title may be.
        let long = String(repeating: "🙂", count: DeviceMessage.maximumTextBytes / 4)
        try await phone.link.send(long, title: String(repeating: "题", count: DeviceMessage.maximumTitleBytes / 3), to: mac.id())
        try await eventually("the longest text") { await mac.inbox.texts.map(\.text) == [long] }
        try await eventually("its receipt") { await phone.link.currentState.transfers.map(\.state) == [.delivered] }

        // An hour later the token has to be replaced. The stream stays.
        let before = try await XCTUnwrapAsync(await account(phone).credentials()).accessToken
        pass(3_590, mac, phone)
        try await mac.link.send("一小时以后", to: phone.id())
        try await eventually("the answer") { await phone.inbox.texts.map(\.text) == ["一小时以后"] }
        try await phone.link.send("换过令牌", to: mac.id())
        try await eventually("with a new token") { await mac.inbox.texts.last?.text == "换过令牌" }
        let after = try await XCTUnwrapAsync(await account(phone).credentials()).accessToken
        XCTAssertNotEqual(before, after)
        XCTAssertEqual([mac, phone].map(\.connection.streamCount), [1, 1])

        // What was sent while the computer was off, in order, over more than one page.
        await mac.link.stop()
        try await pages.forgetCounts()
        let texts = (1...55).map { "第 \($0) 条" }, had = await mac.inbox.texts.count
        for text in texts { try await phone.link.send(text, to: mac.id()) }
        try await pages.forgetCounts()
        await mac.link.start()
        try await eventually("all of them", timeout: 20) { await mac.inbox.texts.dropFirst(had).map(\.text) == texts }
        try await eventually("and their receipts", timeout: 20) { await phone.link.currentState.transfers.allSatisfy { $0.state == .delivered } }
        let problems = await [mac.link.currentState.problem, phone.link.currentState.problem]
        XCTAssertEqual(problems, [nil, nil])
    }

    /// More than the service takes in a minute, while the computer is off. The rest waits, and goes
    /// out by itself.
    func testMoreThanTheServiceTakesAtOnce() async throws {
        let pages = try pages(), (mac, phone) = try await pairedMembers(pages)
        await phone.link.start()
        let texts = (1...70).map { "第 \($0) 条" }
        for text in texts { try await phone.link.send(text, to: mac.id()) }
        let states = await phone.link.currentState.transfers.map(\.state)
        XCTAssertTrue(states.contains(.waiting), "nothing had to wait")
        XCTAssertFalse(states.contains { if case .failed = $0 { return true } else { return false } })
        func eventuallyAll(_ state: DeviceTransfer.State) async throws {
            try await eventually("all \(state)", timeout: 60) {
                try await pages.forgetCounts()
                try await Task.sleep(nanoseconds: 1_000_000_000)
                return await phone.link.currentState.transfers.allSatisfy { $0.state == state }
            }
        }
        try await eventuallyAll(.sent)
        await mac.link.start()
        try await eventuallyAll(.delivered)
        let received = await mac.inbox.texts.map(\.text)
        XCTAssertEqual(received.sorted(), texts.sorted(), "each of them once")
    }

    /// The service loses the receipt. The phone asks again, the Mac says it again, and has the text once.
    func testALostReceipt() async throws {
        let pages = try pages(), (mac, phone) = try await pairedMembers(pages)
        try await phone.link.send("只收一次", to: mac.id())
        await mac.link.refresh()
        let lost = try await phone.connection.base.inbox(after: nil)
        XCTAssertEqual(lost.items.count, 1)
        try await phone.connection.base.acknowledge(lost.items.map(\.receipt))
        await phone.link.refresh()
        var state = await phone.link.currentState.transfers.map(\.state)
        XCTAssertEqual(state, [.sent])
        // The Mac answers for the same text once an hour.
        pass(3_700, mac, phone)
        await phone.link.refresh()
        await mac.link.refresh()
        await phone.link.refresh()
        state = await phone.link.currentState.transfers.map(\.state)
        XCTAssertEqual(state, [.delivered])
        let texts = await mac.inbox.texts.map(\.text)
        XCTAssertEqual(texts, ["只收一次"])
    }

    /// What does not fit the Mac's clock stays at the service and hides nothing behind it, not even
    /// on the next page. Once the clock is right it is taken in.
    func testATimeThatDoesNotFit() async throws {
        let pages = try pages(), (mac, phone) = try await pairedMembers(pages), texts = (1...55).map { "第 \($0) 条" }
        let other = try await another("时间也不对的手机", with: mac, pages)
        for offset in [-3_600, 30 * 86_400] as [TimeInterval] {
            let had = await mac.inbox.texts.count
            try await pages.forgetCounts()
            // A clock that ran days ahead clears what the computer remembers of earlier envelopes,
            // and it then cannot tell whether it has seen one that ends no later than the last of
            // those (the `floor` of docs/protocols/envelope.md). Times are whole seconds, so texts
            // written in the very second of the round before would be turned down as uncertain. A
            // quick service gets here within that second.
            try await Task.sleep(nanoseconds: 1_100_000_000)
            for text in texts { try await phone.link.send(text, to: mac.id()) }
            try await pages.forgetCounts()
            // One that fits: its writer's clock is as wrong.
            mac.clock.offset = offset
            other.clock.offset = offset
            try await other.link.send("排在后面", to: mac.id())
            await mac.link.refresh()
            var received = await mac.inbox.texts.dropFirst(had).map(\.text)
            var problem = await mac.link.currentState.problem
            XCTAssertEqual(received, ["排在后面"], "\(offset)")
            XCTAssertEqual(problem, .clock)
            mac.clock.offset = 0
            other.clock.offset = 0
            await mac.link.refresh()
            received = await mac.inbox.texts.dropFirst(had + 1).map(\.text)
            problem = await mac.link.currentState.problem
            XCTAssertEqual(received, texts, "\(offset)")
            XCTAssertNil(problem)
            await phone.link.refresh()
            let open = await phone.link.currentState.transfers.filter { $0.state != .delivered }
            XCTAssertEqual(open, [], "\(offset)")
        }
    }

    /// The other way round: the clock of the one that sends is days behind.
    func testAClockThatIsDaysBehind() async throws {
        let pages = try pages(), (mac, phone) = try await pairedMembers(pages), gone = DeviceIdentity().id
        phone.clock.offset = -8 * 86_400
        let refused = try await phone.link.send("时间慢了八天", to: mac.id())
        XCTAssertEqual(refused.state, .failed(.clockBehind))
        await phone.link.remove(gone)
        var problem = await phone.link.currentState.problem
        XCTAssertEqual(problem, .clockBehind)
        phone.clock.offset = 0
        try await phone.link.send("时间对了", to: mac.id())
        await phone.link.refresh()
        problem = await phone.link.currentState.problem
        XCTAssertNil(problem)
        await mac.link.refresh()
        let texts = await mac.inbox.texts.map(\.text)
        XCTAssertEqual(texts, ["时间对了"])
        XCTAssertEqual(try mac.vault().removed, [gone])

        // Pairing says so on both, however far the clocks are apart.
        let other = try await device(.ios, "时间不对的手机", pages)
        _ = try await account(other).refreshAccount()
        for offset in [-30 * 86_400, 30 * 86_400] as [TimeInterval] {
            other.clock.offset = offset
            await other.link.scan(try await mac.showCode())
            for one in [mac, other] { try await eventually("\(offset)") { await one.link.currentState.pairing == .failed(.clocksDiffer) } }
        }
    }

    /// Turned on in both, a change on each side at once, emptied, and turned on again.
    func testSettingsSync() async throws {
        let width = SyncedSettings.habit(scheme: "wubi86", option: "full_shape"), punctuation = SyncedSettings.habit(scheme: "wubi86", option: "ascii_punct")
        let pages = try pages(), (mac, phone) = try await pairedMembers(pages, macSettings: [width: .flag(true)])
        for device in [mac, phone] { await device.link.start() }
        await mac.link.setSync(true)
        await phone.link.setSync(true)
        try await eventually("the Mac's setting on the phone") { await phone.settings.current[width] == .flag(true) }

        // The Mac writes between the phone's reading and writing.
        phone.connection.onNextWrite {
            await mac.settings.set(SyncedSettings.speakTranslation, .flag(true))
            await mac.link.settingsChanged()
            try await Task.sleep(nanoseconds: 1_500_000_000)
        }
        await phone.settings.set(punctuation, .flag(true))
        await phone.link.settingsChanged()
        for device in [mac, phone] {
            try await eventually("both changes on \(device.name)", timeout: 15) {
                let current = await device.settings.current
                return current[punctuation] == .flag(true) && current[SyncedSettings.speakTranslation] == .flag(true) && current[width] == .flag(true)
            }
        }

        try await mac.link.clearSync()
        let left = try await mac.connection.base.object(className: SettingsSyncObject.settingsClass, object: SettingsSyncObject.settingsObject)
        XCTAssertNil(left.bytes)
        // The phone does not take an empty server for an order to forget.
        try await eventually("the phone notices") { if case .failed(.rolledBack) = await phone.link.currentState.sync { return true } else { return false } }
        let kept = await phone.settings.current[width]
        XCTAssertEqual(kept, .flag(true))
        await phone.link.resetSync()
        await mac.link.setSync(true)
        for device in [mac, phone] {
            try await eventually("again on \(device.name)", timeout: 15) { if case .upToDate = await device.link.currentState.sync { return true } else { return false } }
        }
        await phone.settings.set(width, .flag(false))
        await phone.link.settingsChanged()
        try await eventually("a change after it", timeout: 15) { await mac.settings.current[width] == .flag(false) }
    }

    /// A removed phone is out: of the account, of the other devices' trust and of the settings. It
    /// comes back as a new device, which has to be paired.
    func testARemovedPhone() async throws {
        let width = SyncedSettings.habit(scheme: "wubi86", option: "full_shape")
        let pages = try pages(), (mac, phone) = try await pairedMembers(pages), other = try await another("第二台手机", with: mac, pages)
        for device in [mac, phone, other] { await device.link.start() }
        for device in [mac, phone, other] { await device.link.setSync(true) }
        for device in [mac, phone, other] {
            try await eventually("\(device.name) syncs", timeout: 15) { if case .upToDate = await device.link.currentState.sync { return true } else { return false } }
        }
        let was = try phone.id(), key = try XCTUnwrap(phone.vault().sync?.key)

        await mac.link.remove(was)
        try await eventually("the phone is signed out") { await !phone.link.currentState.isSignedIn }
        try await eventually("a new key", timeout: 15) { try mac.vault().sync?.key?.generation == 2 && mac.vault().sync?.key == other.vault().sync?.key }
        XCTAssertEqual(try other.vault().removed, [was])
        await mac.settings.set(width, .flag(true))
        await mac.link.settingsChanged()
        try await eventually("the other phone still syncs", timeout: 15) { await other.settings.current[width] == .flag(true) }
        let object = try await mac.connection.base.object(className: SettingsSyncObject.settingsClass, object: SettingsSyncObject.settingsObject)
        XCTAssertThrowsError(try SettingsSyncObject.open(XCTUnwrap(object.bytes), key: key, version: object.version), "the removed phone's key opens nothing new")

        try await signIn(phone, pages)
        XCTAssertNotEqual(try phone.id(), was)
        XCTAssertEqual(try phone.vault().peers.count, 0)
        await mac.link.loadDevices()
        let state = await mac.link.currentState
        XCTAssertEqual(state.unpaired.map(\.id), [try phone.id()])
        _ = try await account(phone).refreshAccount()
        try await pair(mac, phone)
        try await phone.link.send("重新配对以后", to: mac.id())
        try await eventually("a text of the new one") { await mac.inbox.texts.last?.text == "重新配对以后" }
        await phone.link.setSync(true)
        try await eventually("its settings", timeout: 15) { await phone.settings.current[width] == .flag(true) }
    }

    /// What was sent before still arrives. Nothing new goes out, and it goes on once it is back.
    func testAfterTheMembership() async throws {
        let width = SyncedSettings.habit(scheme: "wubi86", option: "full_shape")
        let pages = try pages(), (mac, phone) = try await pairedMembers(pages)
        for device in [mac, phone] {
            await device.link.setSync(true)
            for each in [mac, phone] { await each.link.refresh() }
        }
        try await phone.link.send("还能收", to: mac.id())
        try await pages.setMember(false)

        // The Mac has not heard of it yet: the service says no.
        let refused = try await mac.link.send("发不出去", to: phone.id())
        XCTAssertEqual(refused.state, .failed(.membership))
        await mac.link.refresh()
        let texts = await mac.inbox.texts.map(\.text)
        XCTAssertEqual(texts, ["还能收"])
        await mac.settings.set(width, .flag(true))
        await mac.link.syncNow()
        let sync = await mac.link.currentState.sync
        XCTAssertEqual(sync, .failed(.membership))
        try await setMember(false, pages, mac, phone)
        do {
            try await phone.link.send("也发不出去", to: mac.id())
            XCTFail("sent without a membership")
        } catch { XCTAssertEqual(error as? DeviceSendError, .membership) }

        try await setMember(true, pages, mac, phone)
        await mac.link.refresh()
        await phone.link.refresh()
        let states = await phone.link.currentState.transfers.map(\.state), value = await phone.settings.current[width]
        XCTAssertEqual(states, [.delivered], "the receipt had to wait")
        XCTAssertEqual(value, .flag(true))
    }

    /// The service ends the sign-in. In the same account everything goes on. In another one nobody
    /// is trusted any more.
    func testAnotherAccount() async throws {
        let pages = try pages(), (mac, phone) = try await pairedMembers(pages), was = try phone.id()
        await phone.link.start()
        try await eventually("a stream") { phone.connection.streamCount == 1 }
        try await pages.endSignIns()
        try await eventually("signed out") { await !phone.link.currentState.isSignedIn }
        for device in [phone, mac] { try await signIn(device, pages) }
        XCTAssertEqual(try phone.id(), was)
        try await phone.link.send("还是那台", to: mac.id())
        await mac.link.refresh()
        var texts = await mac.inbox.texts.map(\.text)
        XCTAssertEqual(texts, ["还是那台"])

        try await pages.endSignIns()
        try await eventually("signed out again") { await !phone.link.currentState.isSignedIn }
        let others = CenterPages(address: pages.address)
        try await signIn(phone, others)
        XCTAssertNotEqual(try phone.id(), was)
        XCTAssertEqual(try phone.vault().peers.count, 0)
        try await setMember(true, others, phone)
        do {
            try await phone.link.send("给以前的电脑", to: mac.id())
            XCTFail("sent to a device of another account")
        } catch { XCTAssertEqual(error as? DeviceSendError, .notPaired) }
        try await signIn(mac, pages)
        await mac.link.refresh()
        texts = await mac.inbox.texts.map(\.text)
        XCTAssertEqual(texts, ["还是那台"])
        let state = await mac.link.currentState
        XCTAssertEqual(state.devices.map(\.status), [.away])
    }

    /// The app and its keyboard are one sign-in and one stream. Whoever loses it leaves it alone,
    /// and texts come in all the same.
    func testTheAppAndItsKeyboard() async throws {
        let pages = try pages(), (mac, phone) = try await pairedMembers(pages), keyboard = phone.sameDevice()
        addTeardownBlock { await keyboard.link.stop() }
        await phone.link.start()
        try await eventually("the app's stream") { phone.connection.streamCount == 1 }
        await keyboard.link.start()
        // They share one connection object here, so it counts for both.
        try await eventually("the keyboard's stream") { phone.connection.streamCount == 2 }
        try await Task.sleep(nanoseconds: 3_000_000_000)
        XCTAssertEqual(phone.connection.streamCount, 2, "they take it from each other")
        try await mac.link.send("谁都收得到", to: phone.id())
        try await eventually("a text") { await phone.inbox.texts.map(\.text) == ["谁都收得到"] }
    }
}
