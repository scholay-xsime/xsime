import AppKit
import RimesCore

/// What the site's sign-in page does for its visitor, for the checks that run against a
/// stand-in of the site. It keeps its cookies, so it can agree to more than one sign-in.
final class SitePageVisitor: @unchecked Sendable {
    let address: String
    let email = "mac-\(UUID().uuidString.prefix(8).lowercased())@example.test"
    let password = "stand-in-only-\(UUID().uuidString)"
    private let browser = URLSession(configuration: .ephemeral)
    private var csrf: String?
    private var isRegistered = false

    init(address: String) { self.address = address }

    @discardableResult
    func call(_ path: String, body: [String: Any]? = nil) async throws -> [String: Any] {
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
            throw ServiceError(status: status, code: "page_" + path, message: String(decoding: data, as: UTF8.self))
        }
        return json
    }

    /// Registers the first time, signs in when it has to, and agrees to the sign-in `page` asks for.
    func agree(to page: URL) async throws -> URL {
        let session = try await call("/api/account/session")
        csrf = session["csrf"] as? String
        if session["account"] as? [String: Any] == nil {
            try await call(isRegistered ? "/api/account/sign-in" : "/api/account/register", body: ["email": email, "password": password])
            isRegistered = true
        }
        let query = URLComponents(url: page, resolvingAgainstBaseURL: false)?.queryItems ?? []
        let value = { (name: String) in query.first { $0.name == name }?.value ?? "" }
        let asked = ["clientId": value("client_id"), "redirectUri": value("redirect_uri"), "codeChallenge": value("code_challenge"),
                     "codeChallengeMethod": value("code_challenge_method"), "state": value("state")]
        try await call("/api/account/authorize/check", body: asked)
        guard let callback = (try await call("/api/account/authorize", body: asked)["callback"] as? String).flatMap(URL.init(string:)) else { throw ServiceError.badResponse }
        return callback
    }
}

/// Passes requests to a model on as they are, and keeps what they carried.
private final class SentAIRequests: URLProtocol, URLSessionDataDelegate {
    private static let lock = NSLock()
    private static var kept: [(source: String?, status: Int)] = []
    /// Where each request said its text came from, and what it was answered with.
    static var all: [(source: String?, status: Int)] { lock.withLock { kept } }

    static func configuration() -> URLSessionConfiguration {
        let configuration = URLSessionConfiguration.ephemeral
        configuration.protocolClasses = [SentAIRequests.self]
        return configuration
    }

    private var session: URLSession?
    private var source: String?
    override class func canInit(with request: URLRequest) -> Bool { true }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }
    override func stopLoading() { session?.invalidateAndCancel() }
    override func startLoading() {
        var onward = request
        onward.httpBody = request.sentBody
        source = (onward.httpBody.flatMap { try? JSONSerialization.jsonObject(with: $0) } as? [String: Any])?["request_source"] as? String
        let session = URLSession(configuration: .ephemeral, delegate: self, delegateQueue: nil)
        self.session = session
        session.dataTask(with: onward).resume()
    }

    func urlSession(_ session: URLSession, dataTask: URLSessionDataTask, didReceive response: URLResponse, completionHandler: @escaping (URLSession.ResponseDisposition) -> Void) {
        Self.lock.withLock { Self.kept.append((source, (response as? HTTPURLResponse)?.statusCode ?? 0)) }
        client?.urlProtocol(self, didReceive: response, cacheStoragePolicy: .notAllowed)
        completionHandler(.allow)
    }
    func urlSession(_ session: URLSession, dataTask: URLSessionDataTask, didReceive data: Data) { client?.urlProtocol(self, didLoad: data) }
    func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: Error?) {
        if let error { client?.urlProtocol(self, didFailWithError: error) } else { client?.urlProtocolDidFinishLoading(self) }
        session.finishTasksAndInvalidate()
    }
}

/// `account-e2e <folder>`: this Mac and a phone against a running stand-in of the site, whose
/// address is XSIME_E2E_URL: rssd-center's `rssd/local-site/serve.cjs --client
/// xsime=xsime://sign-in`, which answers with the Center's own code. The requests, the keys,
/// the encryption, the keychain and the pages are the real ones. Made up are the sign-in page's
/// part, played over HTTP with a throwaway account, the phone's screen, and the app that has the
/// cursor. Pictures of the pages go to the folder.
@MainActor
func runAccountEndToEnd(to directory: String) async -> Bool {
    let place = MacServicePlace.current
    guard let address = ProcessInfo.processInfo.environment["XSIME_E2E_URL"], place.accountItem != MacServicePlace.usualAccountItem else {
        print("set XSIME_E2E_URL, and RIMEBUFFER_USER_DIR and RIMEBUFFER_LOCAL_DATA_ROOT to folders made for this")
        return false
    }
    do {
        let run = try AccountEndToEnd(address: address, place: place, pictures: URL(fileURLWithPath: directory, isDirectory: true))
        defer { run.cleanUp() }
        try await run.everything()
        print("account e2e: OK")
        return true
    } catch {
        print("FAILED: account e2e: \(error)")
        return false
    }
}

@MainActor
private final class AccountEndToEnd {
    struct Failure: Error, CustomStringConvertible { let description: String }

    private let site: SitePageVisitor
    private let place: MacServicePlace
    private let pictures: URL
    private let files = FileManager.default.temporaryDirectory.appendingPathComponent("RIMES-account-e2e-\(UUID().uuidString)", isDirectory: true)
    private let suite = "account-e2e-\(UUID().uuidString)"
    private let defaults: UserDefaults
    private let mailbox: MailboxStore
    private let bus: InboundBus
    private let habits: InputHabitsStore
    private let catalog: AIProviderProfileCatalogStore
    private let selection: AITextConnectorSelectionStore
    private let mac: MacAccount

    private let phoneAccount: ServiceAccountModel
    private let phone: DeviceLinkModel
    private let phoneInbox = AccountPreviewInbox()
    private let phoneSettings = AccountPreviewSettings()

    /// The app in front of this Mac, and how far this Mac's clock is ahead when it looks how old a text is.
    private let field = FieldStandIn()
    private let clock = Clock()
    private final class Clock { var ahead: TimeInterval = 0 }

    init(address: String, place: MacServicePlace, pictures: URL) throws {
        let site = SitePageVisitor(address: address)
        self.site = site
        self.place = place
        self.pictures = pictures
        try FileManager.default.createDirectory(at: pictures, withIntermediateDirectories: true)
        defaults = UserDefaults(suiteName: suite)!
        mailbox = try MailboxStore(storageRoot: files.appendingPathComponent("mailbox"))
        let bus = InboundBus(mailboxStore: mailbox)
        self.bus = bus
        habits = InputHabitsStore(root: RimesPaths.userDirectory())
        catalog = AIProviderProfileCatalogStore(rootDirectory: files, legacyConfigurationStore: OpenAICompatibleConfigurationStore(rootDirectory: files))
        selection = AITextConnectorSelectionStore(defaults: defaults)
        let inbox = MacDeviceInbox(bus: { bus }, typing: DirectTyping(cursor: MacCursor(system: field.system), now: { [clock] in Date() + clock.ahead }))
        let link = DeviceLink(
            account: MacBuiltInAI.account,
            storage: DeviceLinkStorage(secrets: KeychainDeviceSecretStore(service: place.devicesItem), directory: place.devices, host: DeviceHost.digest()),
            platform: .macos, name: "测试 Mac", inbox: inbox, settings: MacSyncedSettings(habits: habits, defaults: defaults, notifications: NotificationCenter(), reloadHabits: {}))
        mac = MacAccount(account: ServiceAccountModel(account: MacBuiltInAI.account, address: address, deviceName: "测试 Mac", official: address, saveAddress: { _ in }), devices: DeviceLinkModel(link: link),
                         inbox: inbox, selection: selection, catalog: catalog, usesDefaultAI: { false }, browser: { page, _ in try await site.agree(to: page) })
        let account = ServiceAccount(store: AccountPreviewSite())
        phoneAccount = ServiceAccountModel(account: account, address: address, deviceName: "测试 iPhone", official: address, saveAddress: { _ in })
        phone = DeviceLinkModel(link: DeviceLink(account: account, storage: DeviceLinkStorage(secrets: MemoryDeviceSecretStore(), directory: files.appendingPathComponent("phone")),
                                                 platform: .ios, name: "测试 iPhone", inbox: phoneInbox, settings: phoneSettings))
    }

    /// Where the sign-in lies that was carried to another Mac.
    private var copiedItem: String { place.accountItem + ".copy" }

    func cleanUp() {
        for item in [place.accountItem, copiedItem] { try? MacServiceStore(KeychainServiceSecretStore(service: item)).delete("site-credentials") }
        try? KeychainDeviceSecretStore(service: place.devicesItem).delete()
        defaults.removePersistentDomain(forName: suite)
        try? FileManager.default.removeItem(at: files)
    }

    // MARK: Helpers

    private func check(_ isTrue: Bool, _ what: String) throws { if !isTrue { throw Failure(description: what) } }

    /// Waits for something, and says how long it took.
    private func wait(_ what: String, _ seconds: TimeInterval = 12, until isTrue: () async -> Bool) async throws {
        let start = Date()
        guard await AccountPreview.wait(seconds, until: isTrue) else {
            throw Failure(description: "\(what): not within \(Int(seconds)) s. Mac: \(mac.devices.state), phone: \(phone.state)")
        }
        print(String(format: "ok  %5.2f s  %@", Date().timeIntervalSince(start), what))
    }

    private var pictureNumber = 0
    private func picture(_ name: String, _ page: AccountPage) async throws {
        MacAccount.shared = mac
        // Let the last change arrive on screen.
        try await Task.sleep(nanoseconds: 300_000_000)
        pictureNumber += 1
        let file = pictures.appendingPathComponent(String(format: "%02d-%@.png", pictureNumber, name))
        try check(SettingsWindowController.shared.renderAccountPage(page, to: file.path), "no picture of \(name)")
    }

    private func signInPhone() async throws {
        await phoneAccount.signIn(browser: { page, _ in try await self.site.agree(to: page) })
        try check(phoneAccount.phase == .signedIn, "the phone is not signed in: \(String(describing: phoneAccount.error))")
        await phone.link.accountChanged()
        await phone.link.start()
        // It is one of the account's devices from the moment its page of devices is opened.
        await phone.link.loadDevices()
    }

    /// Both apps ask what the account may do, as they do when their pages are opened. The Mac's
    /// passes a change on by itself.
    private func askServiceAgain() async {
        await mac.account.refresh()
        await phoneAccount.refresh()
        await phone.link.refresh()
    }

    /// A text each way, as the user sends it. Neither is typed or put into the Buffer.
    private func exchange(_ text: String) async throws {
        guard let computer = phone.state.computers.first, let sending = PhoneSending(mac), let target = sending.phones.first else { throw Failure(description: "the devices do not see each other") }
        let before = bus.pendingCount
        let sent = try await phone.link.send(text, title: "来自手机", to: computer.id)
        try await wait("a text from the phone is in the Mailbox") { bus.pendingCount == before + 1 }
        guard let thread = mailbox.snapshot.threads.max(by: { $0.createdAt < $1.createdAt }) else { throw Failure(description: "no text in the Mailbox") }
        try check(thread.source.deviceID == target.id.text && thread.source.displayName == target.name, "the Mailbox does not say which device it is from")
        try check(BufferModel.shared.blocks.isEmpty, "a received text went into the Buffer")
        try await wait("the phone hears that it arrived") { phone.state.transfers.first { $0.id == sent.id }?.state == .delivered }

        let outcome = await sending.result(of: text + "（回）", subject: "", to: target)
        try check(!outcome.isProblem, "sending to the phone: \(outcome.text)")
        try await wait("a text from the Mac is on the phone") { phoneInbox.received.last?.text == text + "（回）" }
        try await wait("the Mac hears that it arrived") { mac.devices.state.transfers.first?.state == .delivered }
    }

    /// What became of a request, and what the blocks it had shown until then say at the end.
    private typealias Answer = (result: Result<[AITextProviderBlock], AITextProviderError>?, left: [String])

    /// As any function that asks the text AI in use.
    private func ask(_ text: String) async -> Answer {
        await answer { AITextConnectorRegistry(selectionStore: self.selection, providers: [self.provider]).generate(AITextProviderRequest(requestID: UUID(), sourceText: text), onEvent: $0, completion: $1) }
    }

    /// As 意识流输入 asks for a guess while the user writes.
    private func guess(_ letters: String) async -> Answer {
        let engine = AIStreamInputInferenceEngine(provider: StreamInputConfiguredAITextProvider(
            connectorRegistry: AITextConnectorRegistry(selectionStore: selection, providers: [provider]), defaults: defaults))
        let request = StreamInputInferenceRequest(requestID: UUID(), sourceText: letters, automaticSyllableSpaceOffsets: [],
                                                  settings: PluginConfigurationCatalog.streamInputSettings(defaults: defaults), enforcingMinimumAfterRetry: false, excludedGuesses: [])
        return await answer { engine.infer(request, onEvent: $0, completion: $1) }
    }

    private var provider: AIProviderProfileTextProvider {
        let account = MacBuiltInAI.account
        return AIProviderProfileTextProvider(selectionStore: selection, catalogStore: catalog, sessionConfigurationFactory: SentAIRequests.configuration, builtInAccount: { account })
    }

    private func answer(_ start: (@escaping (AITextProviderEvent) -> Void, @escaping (Result<[AITextProviderBlock], AITextProviderError>) -> Void) -> any AITextCancellable) async -> Answer {
        var result: Result<[AITextProviderBlock], AITextProviderError>?, left: [Int: String] = [:]
        _ = start({ if case .blockSnapshot(let block) = $0 { left[block.index] = block.text } }, { result = $0 })
        _ = await AccountPreview.wait(20) { result != nil }
        return (result, left.sorted { $0.key < $1.key }.map(\.value))
    }

    // MARK: The run

    func everything() async throws {
        BufferModel.shared.discardForPrivacy()
        try await signIn()
        try await pair()
        try await exchange("第一段文字，有换行\n和表情🙂。")
        try await typeHere()
        try await whileTheMacIsAway()
        try await syncSettings()
        try await afterAnHour()
        try await useAI()
        try await afterTheSignInWasEnded()
        try await afterTheMembership()
        try await onAnotherMac()
        try await removePhone()
        try await deleteAccount()
    }

    private func signIn() async throws {
        mac.show(.account)
        try await wait("the page has loaded") { mac.account.loaded }
        try await picture("signed-out", .account)
        await mac.signIn()
        try check(mac.account.phase == .signedIn && mac.account.credentials?.email == site.email, "the Mac is not signed in: \(String(describing: mac.account.error))")
        try check((try? KeychainServiceSecretStore(service: place.accountItem).read("site-credentials")) != nil, "the sign-in is not in the keychain")
        try await signInPhone()
        await mac.link.loadDevices()
        try await wait("the Mac sees the phone, not paired") { mac.devices.state.unpaired.map(\.name) == ["测试 iPhone"] && mac.devices.state.devices.isEmpty }
        try await picture("ordinary-account", .account)

        // An ordinary account hears only that this is for members.
        await mac.link.showCode()
        try check(mac.devices.state.pairing == .failed(.service(.membership)) || !mac.devices.state.canSend, "an ordinary account can pair: \(mac.devices.state.pairing)")
        try await picture("ordinary-devices", .devices)
        await mac.link.closePairing()

        try await site.call("/local/membership", body: ["email": site.email, "until": "2027-12-31T16:00:00Z"])
        await askServiceAgain()
        try await wait("both are members") { mac.devices.state.canSend && phone.state.canSend && mac.devices.state.canSync }
        try await picture("member", .account)
    }

    private func pair() async throws {
        await mac.link.showCode()
        try await wait("a code is shown") { if case .showing = mac.devices.state.pairing { return true } else { return false } }
        try await picture("code", .devices)
        guard case .showing(let code, _) = mac.devices.state.pairing else { throw Failure(description: "no code") }
        await phone.link.scan(code)
        try await wait("the Mac asks") { if case .asking = mac.devices.state.pairing { return true } else { return false } }
        try check(mac.devices.state.phones.isEmpty && phone.state.computers.isEmpty, "paired before the user allowed it")
        try await picture("asking", .devices)
        await mac.link.allowPairing()
        try await wait("both are paired") { mac.devices.state.phones.first?.status == .paired && phone.state.computers.first?.status == .paired }
        await phone.link.closePairing()
        try await picture("paired", .devices)
    }

    /// The user lets the phone type at the cursor.
    private func letPhoneType(_ isAllowed: Bool) async throws {
        guard let target = mac.devices.state.phones.first else { throw Failure(description: "no phone") }
        await mac.perform(.setTyping(target.id, isAllowed)) { _ in nil }
        try await wait("the phone \(isAllowed ? "may" : "may not") type") { mac.devices.state.phones.first?.mayType == isAllowed }
    }

    private func typeHere() async throws {
        guard let computer = phone.state.computers.first else { throw Failure(description: "no Mac") }
        let filed = bus.pendingCount, client = field.client
        try await letPhoneType(true)
        try await picture("may-type", .devices)

        // Sentence by sentence, each once the one before is there.
        try await site.call("/local/counts/clear", body: [:])
        var expected: [String] = [], times: [TimeInterval] = []
        for number in 1...20 {
            let start = Date()
            expected.append("第 \(number) 句话，从手机直接打到光标处。")
            try await phone.link.send(expected.last!, to: computer.id)
            guard await AccountPreview.wait(until: { client.texts.count == number }) else { throw Failure(description: "sentence \(number) is not at the cursor") }
            times.append(client.arrivedAt.timeIntervalSince(start))
        }
        times.sort()
        print(String(format: "ok            from sending to the cursor: half within %.0f ms, 19 of 20 within %.0f ms, all within %.0f ms", times[9] * 1000, times[18] * 1000, times[19] * 1000))

        // All at once.
        try await site.call("/local/counts/clear", body: [:])
        for number in 21...30 {
            expected.append("第 \(number) 句，一句接一句。")
            try await phone.link.send(expected.last!, to: computer.id)
        }
        try await wait("ten sentences in a row are at the cursor") { client.texts.count == 30 }
        try check(client.texts == expected && bus.pendingCount == filed, "typed in another order, twice, or into the Mailbox as well: \(client.texts)")
        try await wait("the phone hears that they arrived") { phone.state.transfers.prefix(10).allSatisfy { $0.state == .delivered } }

        // The user is typing. After that a text comes too late, then into a field the cursor has just come to, and then it is over.
        try await site.call("/local/counts/clear", body: [:])
        let cases: [(String, () async throws -> Void)] = [
            ("while the user types", { self.field.isInUse = true }), ("too late", { self.field.isInUse = false; self.clock.ahead = 40 }),
            ("into a new field", { self.clock.ahead = 0; self.field.enter(ago: 0) }), ("turned off", { self.field.enter(); try await self.letPhoneType(false) }),
        ]
        for (index, (name, change)) in cases.enumerated() {
            try await change()
            try await phone.link.send(name, to: computer.id)
            try await wait("a text goes to the Mailbox: \(name)") { bus.pendingCount == filed + index + 1 }
        }
        try check(client.texts == expected, "typed all the same: \(client.texts.suffix(4))")
        try field.draw(to: pictures.appendingPathComponent("typed.png"))
    }

    private func whileTheMacIsAway() async throws {
        await mac.link.stop()
        guard let computer = phone.state.computers.first else { throw Failure(description: "no Mac") }
        let before = bus.pendingCount
        for number in 1...3 { try await phone.link.send("Mac 不在的时候，第 \(number) 条", to: computer.id) }
        try check(bus.pendingCount == before, "a stopped Mac received something")
        await mac.link.start()
        try await wait("three texts sent meanwhile arrive") { bus.pendingCount == before + 3 }
        let texts = mailbox.snapshot.threads.sorted { $0.createdAt < $1.createdAt }.suffix(3).compactMap { $0.messages.first?.body }
        try check(texts == (1...3).map { "Mac 不在的时候，第 \($0) 条" }, "they are out of order: \(texts)")
    }

    private let fifth = SyncedSettings.habit(scheme: "wubi86", option: "rimes_wubi_fifth_code")
    private var fifthOnThisMac: Bool? { habits.load()["builtin:wubi86", "rimes_wubi_fifth_code"] }

    private func syncSettings() async throws {
        phoneSettings.set(.flag(true), for: fifth)
        await phone.link.setSync(true)
        try await wait("the phone has written its settings") { if case .upToDate = phone.state.sync { return true } else { return false } }
        try check(fifthOnThisMac == nil, "settings arrived where sync is off")
        await mac.link.setSync(true)
        try await wait("the Mac has the phone's setting") { fifthOnThisMac == true }
        try await wait("the Mac is up to date") { if case .upToDate = mac.devices.state.sync { return true } else { return false } }
        try habits.set(false, schema: "builtin:wubi86", option: "rimes_wubi_fifth_code")
        await mac.link.settingsChanged()
        try await wait("the phone has the Mac's setting") { phoneSettings.current[fifth] == .flag(false) }
        try await picture("sync", .sync)
    }

    /// The access tokens run out while both devices are connected.
    private func afterAnHour() async throws {
        try await site.call("/local/clock", body: ["advance": 4_000])
        try await exchange("一小时以后")
    }

    private func useAI() async throws {
        // Signing in was all it took.
        try check(mac.usesBuiltInAI, "犀术AI is not in use after signing in")
        await mac.account.refresh()
        let before = mac.account.aiAllowance?.remaining ?? 0, mark = UUID().uuidString.prefix(8).lowercased()
        let question = "把这句话润色一下 \(mark)", letters = "jintiantianqihenhao" + mark
        let answer = await ask(question)
        guard case .success(let blocks)? = answer.result else { throw Failure(description: "犀术AI did not answer: \(String(describing: answer.result))") }
        await mac.account.refresh()
        let after = mac.account.aiAllowance?.remaining ?? 0
        try check(before - after == 1, "one request used up \(before - after)")
        print("ok            犀术AI answered with \(blocks.map(\.text.count).reduce(0, +)) characters; \(after) requests left")
        try await picture("uses-ai", .account)

        // What is sent while the user writes says so, and nothing else does. The service keeps an
        // ordinary question, and nothing of what was typed.
        let guessed = await guess(letters).result
        let sent = SentAIRequests.all
        try check(sent.count == 2 && sent[0].source == nil && sent[1].source == "typing" && sent.allSatisfy { $0.status == 200 }, "犀术AI was asked with \(sent), the guess: \(String(describing: guessed))")
        try await kept("an ordinary question", question, improving: true, review: true)
        try await kept("what was typed", letters, improving: false, review: false)
        print("ok            the service keeps nothing of what was typed")

        // The review turns a question down, or stops an answer on its way. The same words for
        // both, and nothing of the answer is left.
        for refused in [await ask("#refuse-input \(mark)"), await ask("#refuse-output \(mark)"), await guess("#refuse-output " + letters)] {
            guard case .failure(.invalidConfiguration("这段内容没有通过审核，请换个说法再试。"))? = refused.result, refused.left.allSatisfy({ $0 == AITextProviderBlock.takenBack })
            else { throw Failure(description: "the review was told as \(refused)") }
        }
        print("ok            what the review did not let through is told, and gone")

        // Turned off on the Mac, on again on the phone.
        try check(mac.account.improvement == true && phoneAccount.improvement == true, "the choice to improve 犀术AI does not start on")
        try check(await mac.account.setImprovement(false), "the choice was not taken: \(String(describing: mac.account.error))")
        try await kept("the question, turned off,", question, improving: false, review: true)
        await phoneAccount.refresh()
        try check(phoneAccount.improvement == false, "the phone does not hear of the choice")
        try check(await phoneAccount.setImprovement(true), "the choice was not taken: \(String(describing: phoneAccount.error))")
        await mac.account.refresh()
        try check(mac.account.improvement == true, "the Mac does not hear of the choice")
        let another = "再润色一句 \(mark)"
        _ = await ask(another)
        try await kept("a question, turned on again,", another, improving: true, review: true)
        print("ok            the choice to improve 犀术AI is the same on both, and the service holds to it")

        try await site.call("/local/settings", body: ["ai": ["settings": ["perMinute": 1]]])
        guard case .failure(.invalidConfiguration(let words))? = await ask("再来一次").result else { throw Failure(description: "the limit of a minute was not kept") }
        print("ok            past the limit of a minute: \(words)")
        await mac.account.forgetConversations()
        try check(mac.account.error == nil || mac.account.error?.code == "ai_rate_limited", "deleting the conversations: \(String(describing: mac.account.error))")
        try await site.call("/local/settings", body: ["ai": ["settings": ["perMinute": 10]]])
        try await site.call("/local/counts/clear", body: [:])
        try check(await mac.account.forgetConversations(), "deleting the conversations: \(String(describing: mac.account.error))")
        try await kept("a deleted conversation", another, improving: false, review: true)
        print("ok            deleted conversations are gone, but for the copy the review keeps")
    }

    /// What the service has on record of a text: to improve its answers, and for its review.
    private func kept(_ what: String, _ text: String, improving: Bool, review: Bool) async throws {
        let records = try await site.call("/local/records")
        func holds(_ list: String) throws -> Bool {
            guard let items = records[list] as? [[String: Any]] else { throw Failure(description: "the service has no list of \(list)") }
            return try items.contains { String(decoding: try JSONSerialization.data(withJSONObject: $0), as: UTF8.self).contains(text) }
        }
        let now = (try holds("conversations"), try holds("reviews"))
        try check(now == (improving, review), "\(what) is kept to improve the answers: \(now.0), for the review: \(now.1)")
    }

    /// The account was signed out everywhere. The pairing outlives that.
    private func afterTheSignInWasEnded() async throws {
        try await site.call("/local/sign-out", body: ["email": site.email])
        try await wait("both notice") { !mac.devices.state.isSignedIn && !phone.state.isSignedIn }
        try await wait("the Mac's page shows it by itself") { mac.account.phase == .signedOut }
        await askServiceAgain()
        try check(mac.account.phase == .signedOut && phoneAccount.phase == .signedOut, "still signed in")
        try await picture("signed-out-by-the-service", .devices)
        await mac.signIn()
        try check(mac.account.phase == .signedIn, "the Mac cannot sign in again: \(String(describing: mac.account.error))")
        try await signInPhone()
        try await wait("still paired after signing in again") { mac.devices.state.phones.first?.status == .paired && phone.state.computers.first?.status == .paired }
        try await exchange("重新登录以后")
    }

    private func afterTheMembership() async throws {
        try await site.call("/local/membership", body: ["email": site.email, "until": NSNull()])
        await askServiceAgain()
        try await wait("neither is a member") { !mac.devices.state.canSend && !phone.state.canSend }
        guard let sending = PhoneSending(mac), let target = sending.phones.first else { throw Failure(description: "the phone is gone") }
        let outcome = await sending.result(of: "会员结束以后", subject: "", to: target)
        try check(outcome.isProblem && outcome.text.contains("会员功能"), "after the membership: \(outcome.text)")
        try await picture("after-membership", .devices)
        try await site.call("/local/membership", body: ["email": site.email, "until": "2027-12-31T16:00:00Z"])
        await askServiceAgain()
        try await wait("both are members again") { mac.devices.state.canSend && phone.state.canSend }
    }

    /// The keychain was carried to another Mac. This one goes on being signed in.
    private func onAnotherMac() async throws {
        let here = KeychainServiceSecretStore(service: place.accountItem), there = KeychainServiceSecretStore(service: copiedItem)
        for key in ["site-credentials", "site-host"] {
            guard let data = try here.read(key) else { throw Failure(description: "there is no \(key)") }
            try there.write(data, key: key)
        }
        let copy = ServiceAccount(store: MacServiceStore(there, host: { Data("another Mac".utf8) }))
        try check(await copy.credentials() == nil, "the copy is used on another Mac")
        try check(try there.read("site-credentials") == nil && there.read("site-host") == nil, "the copy is still there")
        try await MacBuiltInAI.account.checkSession()
        await mac.account.refresh()
        try check(mac.account.phase == .signedIn && mac.account.error == nil, "the copy ended the sign-in of this Mac: \(String(describing: mac.account.error))")
        print("ok            a sign-in carried to another Mac is dropped there and goes on here")
    }

    private func removePhone() async throws {
        guard let old = mac.devices.state.phones.first?.id else { throw Failure(description: "no phone") }
        try await letPhoneType(true)
        await mac.link.remove(old)
        try await wait("the phone is signed out") { !phone.state.isSignedIn }
        try check(PhoneSending(mac) == nil, "a removed phone can be sent to")
        await phoneAccount.refresh()
        try check(phoneAccount.phase == .signedOut, "the removed phone is still signed in")
        try await signInPhone()
        await mac.link.loadDevices()
        try await wait("it comes back as a new device") { mac.devices.state.unpaired.first.map { $0.id != old } == true && mac.devices.state.phones.isEmpty }
        try check(phone.state.computers.isEmpty, "the removed phone still trusts the Mac")
        // Its new keys work like any other's. It may not type any more, so its text goes to the Mailbox.
        try await pair()
        try await exchange("重新配对以后")
    }

    private func deleteAccount() async throws {
        let isWrong = await mac.account.deleteAccount(password: "not the password")
        try check(!isWrong && mac.account.phase == .signedIn, "a wrong password deleted the account")
        try check(await mac.account.deleteAccount(password: site.password), "the account was not deleted: \(String(describing: mac.account.error))")
        try await wait("the phone is signed out") { !phone.state.isSignedIn }
        try await wait("nothing is left in the keychain") {
            (try? KeychainServiceSecretStore(service: place.accountItem).read("site-credentials")) == .some(nil)
                && (try? KeychainDeviceSecretStore(service: place.devicesItem).read()) == .some(nil)
        }
        try await picture("deleted", .account)
    }
}

private extension FieldStandIn {
    /// What the user would see: the texts in the order they came.
    func draw(to file: URL) throws {
        let text = NSTextView(frame: NSRect(x: 0, y: 0, width: 560, height: 240))
        text.font = .systemFont(ofSize: 13)
        text.textContainerInset = NSSize(width: 12, height: 12)
        text.string = client.texts.joined()
        let window = NSWindow(contentRect: text.frame, styleMask: [.titled, .closable], backing: .buffered, defer: true)
        window.isReleasedWhenClosed = false
        window.title = "测试用的输入框"
        window.contentView = text
        guard let view = window.contentView?.superview, let picture = view.bitmapImageRepForCachingDisplay(in: view.bounds) else { throw ServiceError.badResponse }
        view.cacheDisplay(in: view.bounds, to: picture)
        try picture.representation(using: .png, properties: [:])?.write(to: file)
    }
}
