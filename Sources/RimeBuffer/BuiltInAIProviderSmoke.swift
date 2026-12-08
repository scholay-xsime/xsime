import Foundation
import RimesCore

private final class BuiltInAISmokeSecrets: ServiceSecretStore, @unchecked Sendable {
    private let lock = NSLock()
    private var values: [String: Data] = [:]
    func read(_ key: String) throws -> Data? { lock.withLock { values[key] } }
    func write(_ data: Data, key: String) throws { lock.withLock { values[key] = data } }
    func delete(_ key: String) throws { lock.withLock { values[key] = nil } }

    /// Stores a session as sign-in would, with an access token that expires `expiresIn` from now.
    func signIn(access: String, expiresIn: TimeInterval) throws {
        let now = Date().timeIntervalSinceReferenceDate
        try write(JSONSerialization.data(withJSONObject: [
            "address": "https://svc.test", "accountID": "acc_1", "deviceID": "dev_1", "email": "user@example.com",
            "accessToken": access, "accessExpiresAt": now + expiresIn,
            "refreshToken": "xr_1", "refreshExpiresAt": now + 86_400,
        ]), key: "credentials")
    }
}

/// Stands in for the service: answers token refreshes only.
private final class BuiltInAISmokeService: ServiceTransport, @unchecked Sendable {
    private let lock = NSLock()
    private var calls = 0
    var refreshCalls: Int { lock.withLock { calls } }
    func send(_ request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        guard request.url?.path == "/v1/auth/refresh" else { throw URLError(.badURL) }
        lock.withLock { calls += 1 }
        let body = try JSONSerialization.data(withJSONObject: [
            "access_token": "xa_refreshed", "access_expires_in": 3600,
            "refresh_token": "xr_2", "refresh_expires_in": 7_776_000,
        ])
        return (body, HTTPURLResponse(url: request.url!, statusCode: 200, httpVersion: nil, headerFields: nil)!)
    }
}

/// Stands in for the gateway: records what each model request carried and streams a reply.
private final class BuiltInAISmokeGateway: URLProtocol {
    private static let lock = NSLock()
    private static var seen: [(url: String, authorization: String, model: String)] = []
    static var requests: [(url: String, authorization: String, model: String)] { lock.withLock { seen } }
    static func reset() { lock.withLock { seen = [] } }

    override class func canInit(with request: URLRequest) -> Bool { true }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }
    override func stopLoading() {}
    override func startLoading() {
        var body = request.httpBody ?? Data()
        if body.isEmpty, let stream = request.httpBodyStream {
            stream.open()
            var buffer = [UInt8](repeating: 0, count: 65_536)
            while stream.hasBytesAvailable {
                let count = stream.read(&buffer, maxLength: buffer.count)
                if count <= 0 { break }
                body.append(buffer, count: count)
            }
            stream.close()
        }
        let model = ((try? JSONSerialization.jsonObject(with: body)) as? [String: Any])?["model"] as? String ?? ""
        Self.lock.withLock {
            Self.seen.append((request.url?.absoluteString ?? "", request.value(forHTTPHeaderField: "Authorization") ?? "", model))
        }
        let response = HTTPURLResponse(url: request.url!, statusCode: 200, httpVersion: "HTTP/1.1",
                                       headerFields: ["Content-Type": "text/event-stream"])!
        client?.urlProtocol(self, didReceive: response, cacheStoragePolicy: .notAllowed)
        let reply = #"{"blocks":[{"text":"你好。","title":null}]}"#
        let chunk = try! JSONSerialization.data(withJSONObject: ["choices": [["delta": ["content": reply]]]])
        client?.urlProtocol(self, didLoad: Data("data: ".utf8) + chunk + Data("\n\ndata: [DONE]\n\n".utf8))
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
        let offer = ServiceAIOffer(baseURL: "https://svc.test/v1/ai", models: ["deepseek-flash", "qwen"])

        // The catalog entry follows the service.
        guard try !MacBuiltInAI.sync(offer: nil, catalogStore: catalog),
              try MacBuiltInAI.sync(offer: offer, catalogStore: catalog),
              let first = try catalog.load().profile(id: BuiltInAI.providerID),
              first.displayName == "犀术AI", first.baseURL == offer.baseURL, !first.requiresAPIKey,
              first.routes.map(\.modelID) == ["deepseek-flash", "qwen"],
              try !catalog.secretStore.hasStoredAPIKey(for: first.id) else { return fail("profile was not added as offered") }
        guard try !MacBuiltInAI.sync(offer: offer, catalogStore: catalog),
              try catalog.load().profile(id: BuiltInAI.providerID)?.revision == first.revision
        else { return fail("an unchanged offer rewrote the profile") }

        // A changed model list updates it; a model that stays keeps its route, so a selection survives.
        guard try MacBuiltInAI.sync(offer: .init(baseURL: offer.baseURL, models: ["qwen", "new"]), catalogStore: catalog),
              let second = try catalog.load().profile(id: BuiltInAI.providerID),
              second.revision > first.revision, second.routes.map(\.modelID) == ["qwen", "new"],
              second.route(id: MacBuiltInAI.routeID(for: "qwen"))?.modelID == "qwen",
              second.route(id: MacBuiltInAI.routeID(for: "deepseek-flash")) == nil
        else { return fail("a changed offer was not applied") }

        // Requests: the access token goes where a key would.
        let secrets = BuiltInAISmokeSecrets(), service = BuiltInAISmokeService()
        let account = ServiceAccount(store: secrets, platform: "macos", transport: service)
        let provider = AIProviderProfileTextProvider(
            selectionStore: AITextConnectorSelectionStore(defaults: UserDefaults(suiteName: "built-in-ai-smoke-\(UUID().uuidString)")!),
            catalogStore: catalog,
            sessionConfigurationFactory: {
                let configuration = URLSessionConfiguration.ephemeral
                configuration.protocolClasses = [BuiltInAISmokeGateway.self]
                return configuration
            },
            builtInAccount: { account })
        let route = try catalog.routeReference(profileID: BuiltInAI.providerID, routeID: MacBuiltInAI.routeID(for: "qwen"))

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

        try secrets.signIn(access: "xa_live", expiresIn: 3000)
        guard case .success(let blocks)? = generate(), blocks.first?.text == "你好。",
              let sent = BuiltInAISmokeGateway.requests.last, BuiltInAISmokeGateway.requests.count == 1,
              sent.url == "https://svc.test/v1/ai/chat/completions", sent.authorization == "Bearer xa_live",
              sent.model == "qwen", service.refreshCalls == 0 else { return fail("a signed-in request did not carry the access token") }

        // An expiring token is refreshed first.
        try secrets.signIn(access: "xa_stale", expiresIn: 5)
        guard case .success? = generate(), BuiltInAISmokeGateway.requests.last?.authorization == "Bearer xa_refreshed",
              service.refreshCalls == 1 else { return fail("an expiring token was not refreshed") }

        // Cancelled while waiting for the token: no request is made.
        BuiltInAISmokeGateway.reset()
        guard generate(cancelAtOnce: true) == nil, BuiltInAISmokeGateway.requests.isEmpty
        else { return fail("a cancelled request still went out") }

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

/// `built-in-ai-e2e`: the macOS request path against a real xsime-server with the AI module
/// on. XSIME_E2E_URL is its address; XSIME_E2E_CODE_CMD prints its log (XSIME_MAIL=log), from
/// which the sign-in code is read. Uses a throwaway account and temporary stores.
func runBuiltInAIEndToEnd() -> Bool {
    let env = ProcessInfo.processInfo.environment
    guard let address = env["XSIME_E2E_URL"], let codeCommand = env["XSIME_E2E_CODE_CMD"] else {
        print("set XSIME_E2E_URL and XSIME_E2E_CODE_CMD")
        return false
    }
    let root = FileManager.default.temporaryDirectory
        .appendingPathComponent("RimeBuffer-BuiltInAI-E2E-\(UUID().uuidString)", isDirectory: true)
    defer { try? FileManager.default.removeItem(at: root) }
    let account = ServiceAccount(store: BuiltInAISmokeSecrets(), platform: "macos")
    let email = "mac-\(UUID().uuidString.prefix(8).lowercased())@example.com"

    func wait<T>(_ work: @escaping () async throws -> T) throws -> T {
        var result: Result<T, Error>?
        Task { do { result = .success(try await work()) } catch { result = .failure(error) } }
        while result == nil { RunLoop.current.run(until: Date().addingTimeInterval(0.02)) }
        return try result!.get()
    }

    do {
        let challenge = try wait { try await account.startSignIn(address: address, email: email) }
        let process = Process(), pipe = Pipe()
        process.executableURL = URL(fileURLWithPath: "/bin/sh")
        process.arguments = ["-c", codeCommand]
        process.standardOutput = pipe
        try process.run()
        let log = String(decoding: pipe.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
        process.waitUntilExit()
        guard let line = log.split(separator: "\n").last(where: { $0.contains(email) && $0.contains("code is") }),
              let match = line.range(of: #"code is: (\d{6})"#, options: .regularExpression) else {
            print("no sign-in code in the server log")
            return false
        }
        _ = try wait { try await account.completeSignIn(address: address, challenge: challenge,
                                                        code: String(line[match].suffix(6)), deviceName: "E2E Mac") }
        guard let offer = try wait({ try await account.builtInAI() }) else {
            print("the server offers no built-in AI")
            return false
        }
        let catalog = AIProviderProfileCatalogStore(
            rootDirectory: root, legacyConfigurationStore: OpenAICompatibleConfigurationStore(rootDirectory: root))
        try MacBuiltInAI.sync(offer: offer, catalogStore: catalog)
        let provider = AIProviderProfileTextProvider(
            selectionStore: AITextConnectorSelectionStore(defaults: UserDefaults(suiteName: "built-in-ai-e2e-\(UUID().uuidString)")!),
            catalogStore: catalog, builtInAccount: { account })

        var ok = true
        for model in offer.models {
            let route = try catalog.routeReference(profileID: BuiltInAI.providerID, routeID: MacBuiltInAI.routeID(for: model))
            var result: Result<[AITextProviderBlock], AITextProviderError>?
            let started = Date()
            _ = provider.generate(
                AITextProviderRequest(requestID: UUID(), sourceText: "把这句话润色一下：今天天气很好我们出去走走吧", providerRoute: route),
                onEvent: { _ in }, completion: { result = $0 })
            while result == nil, Date().timeIntervalSince(started) < 120 { RunLoop.current.run(until: Date().addingTimeInterval(0.02)) }
            let seconds = String(format: "%.1f", Date().timeIntervalSince(started))
            switch result {
            case .success(let blocks)?:
                print("E2E-MAC \(model): ok, \(blocks.count) block(s), \(blocks.map(\.text.count).reduce(0, +)) chars, \(seconds)s")
            case .failure(let error)?:
                ok = false
                print("E2E-MAC \(model): failed after \(seconds)s: \(error) \(error.userFacingMessage)")
            case nil:
                ok = false
                print("E2E-MAC \(model): no result after \(seconds)s")
            }
        }
        let usage = try wait { try await account.authorized { client, token in try await client.aiUsage(token: token) } }
        print("E2E-MAC usage: \(usage.usedTokens) tokens")
        try wait { await account.signOut() }
        return ok && usage.usedTokens > 0
    } catch {
        print("E2E-MAC failed: \(error)")
        return false
    }
}
