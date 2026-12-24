import AppKit
import RimesCore

private final class BuiltInAISmokeSecrets: ServiceSecretStore, @unchecked Sendable {
    private let lock = NSLock()
    private var values: [String: Data] = [:]
    func read(_ key: String) throws -> Data? { lock.withLock { values[key] } }
    func write(_ data: Data, key: String) throws { lock.withLock { values[key] = data } }
    func delete(_ key: String) throws { lock.withLock { values[key] = nil } }

    /// Stores a session as sign-in would, with an access token that expires `expiresIn` from now.
    /// `improvement` is nil for a service from before that choice.
    func signIn(access: String, expiresIn: TimeInterval, improvement: Bool? = true) throws {
        let now = Date().timeIntervalSinceReferenceDate
        var credentials: [String: Any] = [
            "address": "https://svc.test", "email": "user@example.com",
            "accessToken": access, "accessExpiresAt": now + expiresIn, "refreshToken": "rssd_rt_1",
        ]
        credentials["improvement"] = improvement
        try write(JSONSerialization.data(withJSONObject: credentials), key: "site-credentials")
    }
}

/// Stands in for the service: answers token refreshes only.
private final class BuiltInAISmokeService: ServiceTransport, @unchecked Sendable {
    private let lock = NSLock()
    private var calls = 0
    var refreshCalls: Int { lock.withLock { calls } }
    func send(_ request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        guard request.url?.path == "/api/account/token" else { throw URLError(.badURL) }
        lock.withLock { calls += 1 }
        let body = try JSONSerialization.data(withJSONObject: [
            "tokenType": "Bearer", "accessToken": "xa_refreshed", "expiresIn": 3600,
            "refreshToken": "rssd_rt_2", "account": ["email": "user@example.com"],
        ])
        return (body, HTTPURLResponse(url: request.url!, statusCode: 200, httpVersion: nil, headerFields: nil)!)
    }
}

extension URLRequest {
    /// The body, which a session hands to a `URLProtocol` as a stream.
    var sentBody: Data {
        var body = httpBody ?? Data()
        if body.isEmpty, let stream = httpBodyStream {
            stream.open()
            defer { stream.close() }
            var buffer = [UInt8](repeating: 0, count: 65_536)
            while stream.hasBytesAvailable {
                let count = stream.read(&buffer, maxLength: buffer.count)
                if count <= 0 { break }
                body.append(buffer, count: count)
            }
        }
        return body
    }
}

/// Stands in for the gateway: records what each model request carried and streams a reply.
private final class BuiltInAISmokeGateway: URLProtocol {
    private static let lock = NSLock()
    typealias Request = (url: String, authorization: String, model: String, body: [String: Any])
    private static var seen: [Request] = []
    static var requests: [Request] { lock.withLock { seen } }
    private static var answer = 200
    /// The status the next requests are answered with.
    static var status: Int { get { lock.withLock { answer } } set { lock.withLock { answer = newValue } } }
    /// How the next answers end.
    enum Ending {
        case whole
        /// The review stops the answer after this much of it, or something else goes wrong there.
        case refused(after: [String]), broken(after: [String]), lost(after: [String])
        /// The review does not let the question through.
        case refusedAtOnce
    }
    private static var end = Ending.whole
    static var ending: Ending { get { lock.withLock { end } } set { lock.withLock { end = newValue } } }
    static func reset() { lock.withLock { seen = []; answer = 200; end = .whole } }
    private static let refusal = #"{"type":"error","error":{"type":"invalid_request_error","code":"ai_content_refused","message":"x"}}"#
    private static let fault = #"{"type":"error","error":{"type":"api_error","code":"ai_upstream_failed","message":"x"}}"#

    override class func canInit(with request: URLRequest) -> Bool { true }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }
    override func stopLoading() {}
    override func startLoading() {
        let json = (try? JSONSerialization.jsonObject(with: request.sentBody)) as? [String: Any] ?? [:]
        // The messages format: the instruction travels in `system`, not as a message.
        let model = json["system"] is String && (json["messages"] as? [[String: Any]])?.allSatisfy({ $0["role"] as? String != "system" }) == true
            ? json["model"] as? String ?? "" : "not-the-messages-format"
        let (ending, status) = Self.lock.withLock { () -> (Ending, Int) in
            Self.seen.append((request.url?.absoluteString ?? "", request.value(forHTTPHeaderField: "Authorization") ?? "", model, json))
            if case .refusedAtOnce = Self.end { return (Self.end, 400) }
            return (Self.end, Self.answer)
        }
        let response = HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: "HTTP/1.1",
                                       headerFields: ["Content-Type": status == 200 ? "text/event-stream" : "application/json"])!
        client?.urlProtocol(self, didReceive: response, cacheStoragePolicy: .notAllowed)
        guard status == 200 else {
            client?.urlProtocol(self, didLoad: Data((status == 400 ? Self.refusal : #"{"type":"error","error":{"type":"rate_limit_error","code":"ai_daily_limit","message":"x"}}"#).utf8))
            client?.urlProtocolDidFinishLoading(self)
            return
        }
        let reply = #"{"blocks":[{"text":"你好。","title":null}]}"#
        func event(_ value: [String: Any]) -> Data {
            Data("event: \(value["type"]!)\ndata: ".utf8) + (try! JSONSerialization.data(withJSONObject: value)) + Data("\n\n".utf8)
        }
        client?.urlProtocol(self, didLoad: event(["type": "message_start", "message": ["model": BuiltInAI.model]])
            + event(["type": "content_block_start", "index": 0, "content_block": ["type": "text", "text": ""]]))
        switch ending {
        case .whole, .refusedAtOnce: break
        case .refused(let pieces), .broken(let pieces), .lost(let pieces):
            for piece in pieces { client?.urlProtocol(self, didLoad: event(["type": "content_block_delta", "index": 0, "delta": ["type": "text_delta", "text": piece]])) }
            if case .lost = ending {
                // A failure overtakes what was sent just before it.
                Thread.sleep(forTimeInterval: 0.2)
                client?.urlProtocol(self, didFailWithError: URLError(.networkConnectionLost))
                return
            }
            var reason = Self.refusal
            if case .broken = ending { reason = Self.fault }
            client?.urlProtocol(self, didLoad: Data("event: error\ndata: \(reason)\n\n".utf8))
            client?.urlProtocolDidFinishLoading(self)
            return
        }
        client?.urlProtocol(self, didLoad: event(["type": "content_block_delta", "index": 0, "delta": ["type": "text_delta", "text": reply]])
            + event(["type": "content_block_stop", "index": 0])
            + event(["type": "message_delta", "delta": ["stop_reason": "end_turn"]])
            + event(["type": "message_stop"]))
        client?.urlProtocolDidFinishLoading(self)
    }
}

/// 犀术AI on macOS: the catalog entry follows the service, and a request carries the
/// account's access token instead of a stored key. Uses temporary stores only.
func runBuiltInAIProviderSmokeTest() -> Bool {
    let root = FileManager.default.temporaryDirectory
        .appendingPathComponent("RimeBuffer-BuiltInAI-Smoke-\(UUID().uuidString)", isDirectory: true)
    defer { try? FileManager.default.removeItem(at: root) }
    func fail(_ what: String) -> Bool {
        FileHandle.standardError.write(Data("built-in-ai-smoke: \(what)\n".utf8))
        return false
    }

    do {
        let catalog = AIProviderProfileCatalogStore(
            rootDirectory: root, legacyConfigurationStore: OpenAICompatibleConfigurationStore(rootDirectory: root))
        let own = try catalog.upsert(
            AIProviderProfile(displayName: "Mine", baseURL: "https://api.example.com/v1", requiresAPIKey: true),
            secretUpdate: .set("synthetic-own-key"))
        let offer = ServiceAIOffer(baseURL: "https://svc.test/api/ai/v1")

        // The catalog entry follows the service.
        guard try !MacBuiltInAI.sync(offer: nil, catalogStore: catalog),
              try MacBuiltInAI.sync(offer: offer, catalogStore: catalog),
              let first = try catalog.load().profile(id: BuiltInAI.providerID),
              first.displayName == "犀术AI", first.baseURL == offer.baseURL, !first.requiresAPIKey,
              first.routes.map(\.id) == [MacBuiltInAI.routeID], first.routes.map(\.modelID) == [BuiltInAI.model],
              first.routes.map(\.displayName) == ["犀术AI"],
              try !catalog.secretStore.hasStoredAPIKey(for: first.id) else { return fail("profile was not added as offered") }
        guard try !MacBuiltInAI.sync(offer: offer, catalogStore: catalog),
              try catalog.load().profile(id: BuiltInAI.providerID)?.revision == first.revision
        else { return fail("an unchanged offer rewrote the profile") }

        // A new address updates it and keeps the route, so a selection survives.
        guard try MacBuiltInAI.sync(offer: .init(baseURL: "https://svc2.test/api/ai/v1"), catalogStore: catalog),
              let second = try catalog.load().profile(id: BuiltInAI.providerID),
              second.revision > first.revision, second.baseURL == "https://svc2.test/api/ai/v1",
              second.routes.map(\.id) == [MacBuiltInAI.routeID]
        else { return fail("a changed offer was not applied") }
        guard try MacBuiltInAI.sync(offer: offer, catalogStore: catalog) else { return fail("the address was not restored") }

        // Requests: the access token goes where a key would.
        let secrets = BuiltInAISmokeSecrets(), service = BuiltInAISmokeService()
        let account = ServiceAccount(store: secrets, transport: service)
        let suite = "built-in-ai-smoke-\(UUID().uuidString)"
        let defaults = UserDefaults(suiteName: suite)!
        defer { defaults.removePersistentDomain(forName: suite) }
        let provider = AIProviderProfileTextProvider(
            selectionStore: AITextConnectorSelectionStore(defaults: defaults),
            catalogStore: catalog,
            sessionConfigurationFactory: {
                let configuration = URLSessionConfiguration.ephemeral
                configuration.protocolClasses = [BuiltInAISmokeGateway.self]
                return configuration
            },
            builtInAccount: { account })
        let route = try catalog.routeReference(profileID: BuiltInAI.providerID, routeID: MacBuiltInAI.routeID)

        func generate(cancelAtOnce: Bool = false) -> Result<[AITextProviderBlock], AITextProviderError>? {
            var result: Result<[AITextProviderBlock], AITextProviderError>?
            // Most callers drop the cancellable; the request must not depend on it being kept.
            var running: (any AITextCancellable)? = provider.generate(
                AITextProviderRequest(requestID: UUID(), sourceText: "你好", providerRoute: route),
                onEvent: { _ in }, completion: { result = $0 })
            if cancelAtOnce { running?.cancel() }
            running = nil
            let deadline = Date().addingTimeInterval(cancelAtOnce ? 0.5 : 5)
            while result == nil, Date() < deadline { RunLoop.current.run(until: Date().addingTimeInterval(0.02)) }
            return result
        }

        // Signed out: fails with a message about signing in, and nothing is sent.
        guard case .failure(.invalidConfiguration(let message))? = generate(), message.contains("登录"),
              BuiltInAISmokeGateway.requests.isEmpty else { return fail("a signed-out request was not refused") }

        // Signed in: that is all it takes.
        try secrets.signIn(access: "xa_live", expiresIn: 3000)
        guard case .success(let blocks)? = generate(), blocks.first?.text == "你好。",
              let sent = BuiltInAISmokeGateway.requests.last, BuiltInAISmokeGateway.requests.count == 1,
              sent.url == "https://svc.test/api/ai/v1/messages", sent.authorization == "Bearer xa_live",
              sent.model == BuiltInAI.model, service.refreshCalls == 0 else { return fail("a signed-in request did not carry the access token") }

        // An expiring token is refreshed first.
        try secrets.signIn(access: "xa_stale", expiresIn: 5)
        guard case .success? = generate(), BuiltInAISmokeGateway.requests.last?.authorization == "Bearer xa_refreshed",
              service.refreshCalls == 1 else { return fail("an expiring token was not refreshed") }

        // A refusal from the service becomes words the user can act on.
        BuiltInAISmokeGateway.status = 429
        guard case .failure(.invalidConfiguration(let limit))? = generate(), limit.contains("今天的次数已用完")
        else { return fail("a refusal was not explained") }

        // Cancelled while waiting for the token: no request is made.
        BuiltInAISmokeGateway.reset()
        guard generate(cancelAtOnce: true) == nil, BuiltInAISmokeGateway.requests.isEmpty
        else { return fail("a cancelled request still went out") }

        // Consciousness-stream input sends by itself while the user writes. Each of its requests
        // says so, and the service keeps none of them. No other request says it, and the user's
        // own connector is told nothing.
        let mine = try catalog.upsert(
            AIProviderProfile(displayName: "Mine too", baseURL: "https://own.example.com/v1",
                              routes: [AIModelRoute(displayName: "m", modelID: "m", adapter: .openAIChatCompletions,
                                                    capabilities: [.textGeneration, .streamingText])]),
            secretUpdate: .clear)
        let selection = AITextConnectorSelectionStore(defaults: defaults)
        let stream = AIStreamInputInferenceEngine(provider: StreamInputConfiguredAITextProvider(
            connectorRegistry: AITextConnectorRegistry(selectionStore: selection, providers: [provider]), defaults: defaults))
        func typed(with profile: UUID, _ route: UUID) -> BuiltInAISmokeGateway.Request? {
            BuiltInAISmokeGateway.reset()
            selection.selectProviderRoute(profileID: profile, routeID: route)
            var done = false
            _ = stream.infer(
                StreamInputInferenceRequest(requestID: UUID(), sourceText: "jintiantianqihenhao", automaticSyllableSpaceOffsets: [],
                                            settings: PluginConfigurationCatalog.streamInputSettings(defaults: defaults),
                                            enforcingMinimumAfterRetry: false, excludedGuesses: []),
                onEvent: { _ in }, completion: { _ in done = true })
            let deadline = Date().addingTimeInterval(5)
            while !done, Date() < deadline { RunLoop.current.run(until: Date().addingTimeInterval(0.02)) }
            return BuiltInAISmokeGateway.requests.count == 1 ? BuiltInAISmokeGateway.requests.last : nil
        }
        for improvement in [true, false, nil] {
            try secrets.signIn(access: "xa_live", expiresIn: 3000, improvement: improvement)
            // A service that does not offer that choice does not know the word either.
            guard let guess = typed(with: BuiltInAI.providerID, MacBuiltInAI.routeID), guess.url == "https://svc.test/api/ai/v1/messages",
                  guess.body["request_source"] as? String == (improvement == nil ? nil : "typing"),
                  Set(guess.body.keys).subtracting(["request_source"]) == ["model", "stream", "messages", "system", "temperature", "thinking", "max_tokens"]
            else { return fail("what is sent while the user writes says \(BuiltInAISmokeGateway.requests.last?.body["request_source"] ?? "nothing") to a service whose choice is \(String(describing: improvement))") }
        }
        try secrets.signIn(access: "xa_live", expiresIn: 3000)
        guard let plain = typed(with: mine.id, mine.routes[0].id), plain.url == "https://own.example.com/v1/chat/completions",
              plain.body["model"] as? String == "m", plain.body["request_source"] == nil
        else { return fail("the user's own connector was told where the text came from") }
        BuiltInAISmokeGateway.reset()
        guard case .success? = generate(), let asked = BuiltInAISmokeGateway.requests.last,
              Set(asked.body.keys) == ["model", "stream", "messages", "system"]
        else { return fail("an ordinary request carried something else") }

        // The service's review can turn a question down, or stop an answer when a part of it is on
        // the screen. That part goes. What came of an answer that was merely cut off stays.
        let refused = "这段内容没有通过审核，请换个说法再试。"
        let halves = [#"{"blocks":[{"text":"前半句"#, #"，后半句","title":null},{"text":"第二个"#]
        func watched(_ contract: AITextProviderOutputContract, _ ending: BuiltInAISmokeGateway.Ending)
            -> (shown: Set<String>, left: [String], result: Result<[AITextProviderBlock], AITextProviderError>?) {
            BuiltInAISmokeGateway.reset()
            BuiltInAISmokeGateway.ending = ending
            var shown = Set<String>(), left: [Int: String] = [:], result: Result<[AITextProviderBlock], AITextProviderError>?
            _ = provider.generate(
                AITextProviderRequest(requestID: UUID(), sourceText: "你好", providerRoute: route, outputContract: contract),
                onEvent: { event in
                    guard case .blockSnapshot(let block) = event else { return }
                    shown.insert(block.text)
                    left[block.index] = block.text
                }, completion: { result = $0 })
            let deadline = Date().addingTimeInterval(5)
            while result == nil, Date() < deadline { RunLoop.current.run(until: Date().addingTimeInterval(0.02)) }
            return (shown, left.sorted { $0.key < $1.key }.map(\.value), result)
        }
        for contract in [AITextProviderOutputContract.semanticBlocks, .alternativeGuesses] {
            let stopped = watched(contract, .refused(after: halves))
            guard case .failure(.invalidConfiguration(refused))? = stopped.result, stopped.shown.contains("前半句，后半句"), stopped.shown.contains("第二个"),
                  stopped.left == [AITextProviderBlock.takenBack, AITextProviderBlock.takenBack], BuiltInAISmokeGateway.requests.count == 1
            else { return fail("a refused answer (\(contract)) left \(stopped)") }
            let turnedDown = watched(contract, .refusedAtOnce)
            guard case .failure(.invalidConfiguration(refused))? = turnedDown.result, turnedDown.shown.isEmpty, BuiltInAISmokeGateway.requests.count == 1
            else { return fail("a refused question (\(contract)) gave \(turnedDown)") }
            for ending in [BuiltInAISmokeGateway.Ending.broken(after: halves), .lost(after: halves)] {
                let cut = watched(contract, ending)
                guard case .failure? = cut.result, cut.left == ["前半句，后半句", "第二个"] else { return fail("\(ending): the answer (\(contract)) gave \(cut)") }
            }
        }

        // Consciousness-stream input leaves a failed guess standing and goes on from it. Of a
        // refused one the workbench shows the reason only, and the next guess starts afresh.
        selection.selectProviderRoute(profileID: BuiltInAI.providerID, routeID: MacBuiltInAI.routeID)
        let writing = StreamInputWorkspace(
            provider: provider, inferenceEngine: stream,
            runtime: StreamInputRuntime(bufferEnabled: { true }, capturesFocus: { _ in true }, pluginSelected: { true }, secureInput: { false }, liveFocus: { _, _ in true }),
            observesRuntimeNotifications: false)
        writing.start()
        defer { writing.stop() }
        var epochs = FocusEpochState(), seen = Set<String>()
        let focus = epochs.activate()
        let watch = NotificationCenter.default.addObserver(forName: .derivedBufferWorkspaceDidChange, object: writing, queue: nil) { _ in
            seen.formUnion(writing.outputBlocks.map(\.text))
        }
        defer { NotificationCenter.default.removeObserver(watch) }
        func type(_ letters: String, until isDone: () -> Bool) -> Bool {
            for letter in letters where !writing.capture(letter: letter, focusToken: focus) { return false }
            guard writing.settleForReturn(focusToken: focus) else { return false }
            let deadline = Date().addingTimeInterval(5)
            while !isDone(), Date() < deadline { RunLoop.current.run(until: Date().addingTimeInterval(0.02)) }
            return isDone()
        }
        BuiltInAISmokeGateway.reset()
        BuiltInAISmokeGateway.ending = .refused(after: halves)
        guard type("hao", until: { writing.phase == .failed(refused) }), seen.contains("前半句，后半句"),
              writing.outputBlocks.allSatisfy({ $0.text == AITextProviderBlock.takenBack }), writing.deliveryPendingBlocks.isEmpty
        else { return fail("consciousness-stream input is \(writing.phase), saw \(seen) and kept \(writing.outputBlocks.map(\.text))") }
        let rail = writing.shownSnapshot
        guard rail.phase == .failed, rail.message == refused, rail.outputBlocks.isEmpty, rail.outputRows.allSatisfy(\.blocks.isEmpty), rail.sourceText == writing.railSnapshot.sourceText
        else { return fail("the workbench shows \(rail.outputBlocks.map(\.text)) beside the reason") }
        guard !AIGeneratedLabel.isNeeded(workspace: writing, snapshot: rail, blocks: []) else { return fail("the workbench names an AI beside nothing it wrote") }
        if let folder = ProcessInfo.processInfo.environment["RIMEBUFFER_LAYOUT_TRANSITION_RENDER_DIR"] {
            _ = NSApplication.shared
            let style = BufferDerivedPresentationRules.style(for: writing.workspacePluginKey)
            guard BufferWindowController.shared.renderForPreview(to: folder + "/typing-refused.png", translationSnapshot: rail, presentationStyle: style)
            else { return fail("no picture of a refused guess") }
        }
        BuiltInAISmokeGateway.reset()
        guard type("ma", until: { writing.phase == .ready }), writing.outputBlocks.map(\.text) == ["你好。"], writing.shownSnapshot == writing.railSnapshot
        else { return fail("after a refused guess the next one is \(writing.phase), \(writing.outputBlocks.map(\.text))") }

        // The user's own provider still uses its stored key.
        guard try catalog.secretStore.secret(for: own.id)?.apiKey == "synthetic-own-key",
              try catalog.load().profile(id: own.id) == own
        else { return fail("the user's own provider changed") }

        // Signed out or no longer offered: removed; the user's own provider stays.
        guard try MacBuiltInAI.sync(offer: nil, catalogStore: catalog),
              try catalog.load().profile(id: BuiltInAI.providerID) == nil,
              try catalog.load().profile(id: own.id) != nil else { return fail("the profile was not removed") }
        return true
    } catch {
        return fail("\(error)")
    }
}

/// `built-in-ai-e2e`: the macOS request path against a running stand-in of the site
/// (rssd's `scripts/rssd-site-services-mock.mjs --client xsime=xsime://sign-in`), whose address
/// is XSIME_E2E_URL. The sign-in page's part is played over HTTP with a throwaway account;
/// stores are temporary.
func runBuiltInAIEndToEnd() -> Bool {
    guard let address = ProcessInfo.processInfo.environment["XSIME_E2E_URL"] else {
        print("set XSIME_E2E_URL")
        return false
    }
    let root = FileManager.default.temporaryDirectory
        .appendingPathComponent("RimeBuffer-BuiltInAI-E2E-\(UUID().uuidString)", isDirectory: true)
    defer { try? FileManager.default.removeItem(at: root) }
    let account = ServiceAccount(store: BuiltInAISmokeSecrets())

    func wait<T>(_ work: @escaping () async throws -> T) throws -> T {
        var result: Result<T, Error>?
        Task { do { result = .success(try await work()) } catch { result = .failure(error) } }
        while result == nil { RunLoop.current.run(until: Date().addingTimeInterval(0.02)) }
        return try result!.get()
    }

    do {
        let request = try wait { try await account.beginSignIn(address: address) }
        let callback = try wait { try await SitePageVisitor(address: address).agree(to: request.url) }
        _ = try wait { try await account.completeSignIn(request, callback: callback, deviceName: "E2E Mac") }
        let before = try wait { try await account.aiStatus() }
        guard let offer = before.offer, let allowance = before.allowance else {
            print("the site offers no AI to a signed-in account")
            return false
        }
        let catalog = AIProviderProfileCatalogStore(
            rootDirectory: root, legacyConfigurationStore: OpenAICompatibleConfigurationStore(rootDirectory: root))
        try MacBuiltInAI.sync(offer: offer, catalogStore: catalog)
        let suite = "built-in-ai-e2e-\(UUID().uuidString)"
        let defaults = UserDefaults(suiteName: suite)!
        defer { defaults.removePersistentDomain(forName: suite) }
        let provider = AIProviderProfileTextProvider(
            selectionStore: AITextConnectorSelectionStore(defaults: defaults),
            catalogStore: catalog, builtInAccount: { account })

        var ok = true
        let requests = 1
        for _ in 0..<requests {
            let route = try catalog.routeReference(profileID: BuiltInAI.providerID, routeID: MacBuiltInAI.routeID)
            var result: Result<[AITextProviderBlock], AITextProviderError>?
            let started = Date()
            _ = provider.generate(
                AITextProviderRequest(requestID: UUID(), sourceText: "把这句话润色一下：今天天气很好我们出去走走吧", providerRoute: route),
                onEvent: { _ in }, completion: { result = $0 })
            while result == nil, Date().timeIntervalSince(started) < 120 { RunLoop.current.run(until: Date().addingTimeInterval(0.02)) }
            let seconds = String(format: "%.1f", Date().timeIntervalSince(started))
            switch result {
            case .success(let blocks)?:
                print("E2E-MAC: ok, \(blocks.count) block(s), \(blocks.map(\.text.count).reduce(0, +)) chars, \(seconds)s")
            case .failure(let error)?:
                ok = false
                print("E2E-MAC: failed after \(seconds)s: \(error) \(error.userFacingMessage)")
            case nil:
                ok = false
                print("E2E-MAC: no result after \(seconds)s")
            }
        }
        let after = try wait { try await account.aiStatus() }
        let used = allowance.remaining - (after.allowance?.remaining ?? allowance.remaining)
        print("E2E-MAC allowance: \(used) of \(allowance.limit) used by \(requests) request(s)")
        try wait { await account.signOut() }
        return ok && used == requests
    } catch {
        print("E2E-MAC failed: \(error)")
        return false
    }
}
