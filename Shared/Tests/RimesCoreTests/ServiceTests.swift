import CryptoKit
import XCTest
@testable import RimesCore

private final class MemoryStore: ServiceSecretStore, @unchecked Sendable {
    private let lock = NSLock()
    private var items: [String: Data] = [:]
    func read(_ key: String) throws -> Data? { lock.withLock { items[key] } }
    func write(_ data: Data, key: String) throws { lock.withLock { items[key] = data } }
    func delete(_ key: String) throws { lock.withLock { items[key] = nil } }
}

private final class Clock: @unchecked Sendable {
    private let lock = NSLock()
    private var value = Date(timeIntervalSince1970: 1_800_000_000)
    var now: Date { lock.withLock { value } }
    func advance(_ seconds: TimeInterval) { lock.withLock { value += seconds } }
}

/// Stands in for xsime-server. It checks the device proof the same way the server does.
private final class FakeServer: ServiceTransport, @unchecked Sendable {
    private let lock = NSLock()
    var origin = "https://svc.test"
    var accountEnabled = true
    var refreshFails = false
    var aiModels: [String]?
    /// Makes a refresh slow enough for two callers to overlap.
    var refreshDelay: UInt64 = 0
    private(set) var access = "xa_1"
    private(set) var refresh = "xr_1"
    private(set) var refreshCalls = 0
    private(set) var lastRecord: DeviceRecord?
    private var generation = 1
    private let challenge = Data(repeating: 7, count: 32)

    /// Invalidates the current access token without the client knowing.
    func expireAccessToken() { lock.withLock { access = "xa_revoked" } }

    func send(_ request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        if refreshDelay > 0, request.url!.path == "/v1/auth/refresh" { try await Task.sleep(nanoseconds: refreshDelay) }
        return handle(request)
    }

    private func reply(_ request: URLRequest, _ status: Int, _ json: [String: Any]) -> (Data, HTTPURLResponse) {
        (try! JSONSerialization.data(withJSONObject: json),
         HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: nil, headerFields: nil)!)
    }

    private func failure(_ request: URLRequest, _ status: Int, _ code: String) -> (Data, HTTPURLResponse) {
        reply(request, status, ["error": ["code": code, "message": code]])
    }

    private func tokens() -> [String: Any] {
        ["access_token": access, "access_expires_in": 3600, "refresh_token": refresh, "refresh_expires_in": 7_776_000]
    }

    private func handle(_ request: URLRequest) -> (Data, HTTPURLResponse) {
        lock.lock()
        defer { lock.unlock() }
        let body = request.httpBody.flatMap { try? JSONSerialization.jsonObject(with: $0) } as? [String: Any] ?? [:]
        let bearer = request.value(forHTTPHeaderField: "Authorization")?.replacingOccurrences(of: "Bearer ", with: "")
        switch request.url!.path {
        case "/.well-known/xsime-server":
            var ai: [String: Any] = ["enabled": false]
            if let aiModels { ai = ["enabled": true, "base_path": "/v1/ai", "models": aiModels] }
            return reply(request, 200, ["protocol": 1, "version": "test", "origin": origin,
                                        "modules": ["account": ["enabled": accountEnabled, "methods": ["email_code"]], "ai": ai]])
        case "/v1/ai/usage":
            guard bearer == access else { return failure(request, 401, "unauthorized") }
            return reply(request, 200, ["period": "2026-12", "used_tokens": 1200, "limit_tokens": 1_000_000, "resets_at": 1_798_761_600])
        case "/v1/auth/email/start":
            let email = (body["email"] as! String).trimmingCharacters(in: .whitespaces).lowercased()
            return reply(request, 200, ["challenge_id": "ch_1", "challenge": challenge.base64URL, "email": email, "expires_in": 600])
        case "/v1/auth/email/verify":
            guard body["code"] as? String == "123456" else { return failure(request, 400, "invalid_code") }
            guard let record = (body["device_record"] as? String).flatMap(Data.init(base64URL:)).flatMap({ try? DeviceRecord.parseSigned($0) })
            else { return failure(request, 400, "invalid_device_record") }
            let message = DeviceIdentity.loginMessage(origin: origin, email: "user@example.com", challenge: challenge)
            guard let signature = (body["signature"] as? String).flatMap(Data.init(base64URL:)),
                  let key = try? Curve25519.Signing.PublicKey(rawRepresentation: record.signingPublicKey),
                  key.isValidSignature(signature, for: message) else { return failure(request, 400, "invalid_signature") }
            lastRecord = record
            var out = tokens()
            out["account_id"] = "acc_1"
            out["device_id"] = record.deviceID
            return reply(request, 200, out)
        case "/v1/auth/refresh":
            refreshCalls += 1
            guard !refreshFails, body["refresh_token"] as? String == refresh else { return failure(request, 401, "unauthorized") }
            generation += 1
            access = "xa_\(generation)"
            refresh = "xr_\(generation)"
            return reply(request, 200, tokens())
        case "/v1/account":
            guard bearer == access else { return failure(request, 401, "unauthorized") }
            return reply(request, 200, ["account_id": "acc_1", "email": "user@example.com", "device_id": lastRecord?.deviceID ?? ""])
        case "/v1/auth/logout":
            return reply(request, 204, [:])
        default:
            return failure(request, 404, "not_found")
        }
    }
}

final class ServiceIdentityTests: XCTestCase {
    private struct Vector: Decodable {
        let sign_seed, sign_pub, kex_pub, platform, name, inbox_relay, device_id, encoding, signed_record: String
        let seq: UInt64
        let login_origin, login_email, login_challenge, login_message, login_signature: String
    }

    private func hex(_ string: String) -> Data {
        var out = Data(), index = string.startIndex
        while index < string.endIndex {
            let next = string.index(index, offsetBy: 2)
            out.append(UInt8(string[index..<next], radix: 16)!)
            index = next
        }
        return out
    }

    private func vector() throws -> Vector {
        let url = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
            .appendingPathComponent("../../../docs/protocols/vectors/identity-v1.json").standardizedFileURL
        return try JSONDecoder().decode(Vector.self, from: Data(contentsOf: url))
    }

    /// The Swift encoding must be byte-identical to the Go reference.
    func testMatchesReferenceVector() throws {
        let v = try vector()
        let record = DeviceRecord(signingPublicKey: hex(v.sign_pub), agreementPublicKey: hex(v.kex_pub), seq: v.seq,
                                  platform: v.platform, name: v.name, inboxRelay: v.inbox_relay)
        XCTAssertEqual(record.deviceID, v.device_id)
        XCTAssertEqual(try record.encoded(), hex(v.encoding))
        XCTAssertEqual(DeviceIdentity.loginMessage(origin: v.login_origin, email: v.login_email, challenge: hex(v.login_challenge)),
                       hex(v.login_message))

        // Signatures made by the reference verify here.
        XCTAssertEqual(try DeviceRecord.parseSigned(hex(v.signed_record)), record)
        let key = try Curve25519.Signing.PublicKey(rawRepresentation: hex(v.sign_pub))
        XCTAssertTrue(key.isValidSignature(hex(v.login_signature), for: hex(v.login_message)))

        // The same seed gives the same public key and device ID.
        let signing = try Curve25519.Signing.PrivateKey(rawRepresentation: hex(v.sign_seed))
        XCTAssertEqual(signing.publicKey.rawRepresentation, hex(v.sign_pub))
    }

    func testSignedRecordRoundTripAndRejection() throws {
        let keys = DeviceKeys()
        let record = keys.record(seq: 3, platform: "macos", name: "测试 Mac", inboxRelay: "wss://relay.example/v1")
        let signed = try keys.sign(record)
        XCTAssertEqual(try DeviceRecord.parseSigned(signed), record)
        XCTAssertEqual(record.deviceID.count, 26)
        XCTAssertEqual(try DeviceKeys(serialized: keys.serialized).deviceID, keys.deviceID)

        for index in signed.indices {
            var bad = signed
            bad[index] ^= 1
            XCTAssertThrowsError(try DeviceRecord.parseSigned(bad), "byte \(index)")
        }
        XCTAssertThrowsError(try DeviceRecord.parseSigned(signed + [0]))
        XCTAssertThrowsError(try DeviceRecord.parseSigned(signed.dropLast()))

        for mutate: (inout DeviceRecord) -> Void in [
            { $0.platform = "beos" }, { $0.name = "" }, { $0.name = "a\nb" },
            { $0.inboxRelay = "http://relay.example" }, { $0.inboxRelay = "https://u:p@relay.example" },
            { $0.seq = UInt64(Int64.max) + 1 }, { $0.name = String(repeating: "名", count: 43) },
        ] {
            var copy = record
            mutate(&copy)
            XCTAssertThrowsError(try keys.sign(copy))
        }
        // A record naming someone else's key cannot be signed with ours.
        XCTAssertThrowsError(try keys.sign(DeviceKeys().record(seq: 1, platform: "ios", name: "x")))
    }

    func testBase64URL() {
        let data = Data([0xfb, 0xff, 0xfe, 0x01])
        XCTAssertEqual(data.base64URL, "-__-AQ")
        XCTAssertEqual(Data(base64URL: "-__-AQ"), data)
    }
}

final class ServiceAccountTests: XCTestCase {
    private let address = "https://svc.test"

    private func make(_ server: FakeServer, store: MemoryStore = MemoryStore(), clock: Clock = Clock()) -> ServiceAccount {
        ServiceAccount(store: store, platform: "macos", transport: server, now: { clock.now })
    }

    private func signIn(_ account: ServiceAccount, name: String = "Mac") async throws {
        let challenge = try await account.startSignIn(address: address, email: " User@Example.com ")
        XCTAssertEqual(challenge.email, "user@example.com")
        try await account.completeSignIn(address: address, challenge: challenge, code: " 123456 ", deviceName: name)
    }

    func testAddressRules() {
        XCTAssertEqual(try ServiceClient.normalize("svc.test/").absoluteString, "https://svc.test")
        XCTAssertEqual(try ServiceClient.normalize("http://127.0.0.1:8080").absoluteString, "http://127.0.0.1:8080")
        for bad in ["http://svc.test", "https://u:p@svc.test", "https://svc.test/path", "https://svc.test?x=1", "ftp://svc.test", ""] {
            XCTAssertThrowsError(try ServiceClient.normalize(bad), bad)
        }
    }

    func testSignInStoresSessionAndProvesDevice() async throws {
        let server = FakeServer(), account = make(server)
        try await signIn(account)
        let saved = await account.credentials()
        XCTAssertEqual(saved?.email, "user@example.com")
        XCTAssertEqual(saved?.address, address)
        XCTAssertEqual(saved?.accessToken, "xa_1")
        let deviceID = await account.deviceID()
        XCTAssertEqual(saved?.deviceID, deviceID)
        XCTAssertEqual(server.lastRecord?.platform, "macos")
        XCTAssertEqual(server.lastRecord?.seq, 1)

        let info = try await account.authorized { client, token in try await client.account(token: token) }
        XCTAssertEqual(info.accountID, "acc_1")

        // Signing in again keeps the same device; a new name bumps the record sequence.
        try await signIn(account, name: "Renamed")
        XCTAssertEqual(server.lastRecord?.deviceID, deviceID)
        XCTAssertEqual(server.lastRecord?.seq, 2)
    }

    func testWrongCodeAndWrongServiceAreRefused() async throws {
        let server = FakeServer(), account = make(server)
        let challenge = try await account.startSignIn(address: address, email: "user@example.com")
        do {
            try await account.completeSignIn(address: address, challenge: challenge, code: "000000", deviceName: "Mac")
            XCTFail("wrong code accepted")
        } catch let error as ServiceError {
            XCTAssertEqual(error.code, "invalid_code")
        }
        let none = await account.credentials()
        XCTAssertNil(none)

        // A service that identifies as another origin is refused before anything is sent to it.
        server.origin = "https://other.test"
        do {
            _ = try await account.startSignIn(address: address, email: "user@example.com")
            XCTFail("origin mismatch accepted")
        } catch let error as ServiceError {
            XCTAssertEqual(error, .originMismatch)
        }
        server.origin = address
        server.accountEnabled = false
        do {
            _ = try await account.startSignIn(address: address, email: "user@example.com")
            XCTFail("service without accounts accepted")
        } catch let error as ServiceError {
            XCTAssertEqual(error, .unsupported)
        }
    }

    func testRefreshOnExpiryAndOnRejection() async throws {
        let server = FakeServer(), clock = Clock(), account = make(server, clock: clock)
        try await signIn(account)

        clock.advance(3590) // inside the refresh margin
        _ = try await account.authorized { client, token in try await client.account(token: token) }
        XCTAssertEqual(server.refreshCalls, 1)
        var saved = await account.credentials()
        XCTAssertEqual(saved?.accessToken, "xa_2")

        // The service drops the token early: one refresh, then the call succeeds.
        server.expireAccessToken()
        _ = try await account.authorized { client, token in try await client.account(token: token) }
        XCTAssertEqual(server.refreshCalls, 2)
        saved = await account.credentials()
        XCTAssertEqual(saved?.refreshToken, "xr_3")
    }

    func testEndedSessionClearsCredentials() async throws {
        let server = FakeServer(), clock = Clock(), account = make(server, clock: clock)
        try await signIn(account)
        server.refreshFails = true
        clock.advance(4000)
        do {
            _ = try await account.authorized { client, token in try await client.account(token: token) }
            XCTFail("call succeeded on an ended session")
        } catch let error as ServiceError {
            XCTAssertTrue(error.isUnauthorized)
        }
        let saved = await account.credentials()
        XCTAssertNil(saved)
        // The device keys survive sign-out.
        let deviceID = await account.deviceID()
        XCTAssertNotNil(deviceID)
    }

    /// The app and the keyboard extension share one stored session. If one has refreshed,
    /// the other must pick the new tokens up rather than replay the old refresh token.
    func testAdoptsTokensRefreshedByAnotherProcess() async throws {
        let server = FakeServer(), store = MemoryStore(), clock = Clock()
        let app = make(server, store: store, clock: clock), keyboard = make(server, store: store, clock: clock)
        try await signIn(app)
        _ = await keyboard.credentials()

        clock.advance(3590)
        _ = try await app.authorized { client, token in try await client.account(token: token) }
        XCTAssertEqual(server.refreshCalls, 1)
        _ = try await keyboard.authorized { client, token in try await client.account(token: token) }
        XCTAssertEqual(server.refreshCalls, 1, "the second process must not refresh again")
    }

    /// Two processes whose tokens expire together must not both present the refresh token:
    /// the service would end the session. The lock file makes the second wait and adopt.
    func testRefreshLockSerializesProcesses() async throws {
        let server = FakeServer(), store = MemoryStore(), clock = Clock()
        let lock = FileManager.default.temporaryDirectory.appendingPathComponent("refresh-\(UUID()).lock")
        defer { try? FileManager.default.removeItem(at: lock) }
        let app = ServiceAccount(store: store, platform: "ios", transport: server, refreshLock: lock, now: { clock.now })
        let keyboard = ServiceAccount(store: store, platform: "ios", transport: server, refreshLock: lock, now: { clock.now })
        try await signIn(app)
        clock.advance(3590)
        server.refreshDelay = 300_000_000

        async let first = app.accessToken()
        async let second = keyboard.accessToken()
        let tokens = try await [first.token, second.token]
        XCTAssertEqual(tokens, ["xa_2", "xa_2"])
        XCTAssertEqual(server.refreshCalls, 1)
        let saved = await app.credentials()
        XCTAssertEqual(saved?.refreshToken, "xr_2")
    }

    func testAccessTokenRefreshesNearExpiry() async throws {
        let server = FakeServer(), clock = Clock(), account = make(server, clock: clock)
        do { _ = try await account.accessToken(); XCTFail("token without a session") } catch let error as ServiceError {
            XCTAssertTrue(error.isUnauthorized)
        }
        try await signIn(account)
        var token = try await account.accessToken()
        XCTAssertEqual(token.token, "xa_1")
        clock.advance(3590)
        token = try await account.accessToken()
        XCTAssertEqual(token.token, "xa_2")
        XCTAssertEqual(token.expiresAt, clock.now.addingTimeInterval(3600))
    }

    func testBuiltInAIOfferAndUsage() async throws {
        let server = FakeServer(), account = make(server)
        let signedOut = try await account.builtInAI()
        XCTAssertNil(signedOut)
        try await signIn(account)
        let none = try await account.builtInAI()
        XCTAssertNil(none)

        server.aiModels = ["fast", "smart"]
        let offer = try await account.builtInAI()
        XCTAssertEqual(offer, ServiceAIOffer(baseURL: "https://svc.test/v1/ai", models: ["fast", "smart"]))
        let usage = try await account.authorized { client, token in try await client.aiUsage(token: token) }
        XCTAssertEqual(usage.usedTokens, 1200)
        XCTAssertEqual(usage.limitTokens, 1_000_000)
    }

    func testBuiltInProviderFollowsTheService() throws {
        let own = ProviderConfiguration(name: "Mine", baseURL: "https://api.example.com/v1", model: "m")
        var providers = [ProviderConfiguration](), selected: UUID?, consents = [String]()
        let offer = ServiceAIOffer(baseURL: "https://svc.test/v1/ai", models: ["fast", "smart"])

        // First appearance: added, and selected only because nothing else was.
        XCTAssertTrue(BuiltInAI.sync(offer: offer, name: "Built-in", providers: &providers, selected: &selected, consents: &consents))
        XCTAssertEqual(providers.map(\.id), [BuiltInAI.providerID])
        XCTAssertEqual(providers[0].model, "fast")
        XCTAssertEqual(selected, BuiltInAI.providerID)
        XCTAssertEqual(providers[0].consentIdentity, "https://svc.test/v1/ai/chat/completions")
        XCTAssertFalse(BuiltInAI.sync(offer: offer, name: "Built-in", providers: &providers, selected: &selected, consents: &consents))

        // The user's model choice survives while the service still offers it.
        providers[0].model = "smart"
        consents = [providers[0].consentIdentity, own.consentIdentity]
        XCTAssertFalse(BuiltInAI.sync(offer: offer, name: "Built-in", providers: &providers, selected: &selected, consents: &consents))
        XCTAssertTrue(BuiltInAI.sync(offer: .init(baseURL: offer.baseURL, models: ["fast"]), name: "Built-in",
                                     providers: &providers, selected: &selected, consents: &consents))
        XCTAssertEqual(providers[0].model, "fast")
        XCTAssertEqual(consents.count, 2, "same address keeps its consent")

        // A different address needs consent again; the user's own provider is untouched.
        providers.insert(own, at: 0)
        XCTAssertTrue(BuiltInAI.sync(offer: .init(baseURL: "https://other.test/v1/ai", models: ["fast"]), name: "Built-in",
                                     providers: &providers, selected: &selected, consents: &consents))
        XCTAssertEqual(consents, [own.consentIdentity])

        // Signed out or no longer offered: removed, selection falls back to the user's own.
        XCTAssertTrue(BuiltInAI.sync(offer: nil, name: "Built-in", providers: &providers, selected: &selected, consents: &consents))
        XCTAssertEqual(providers, [own])
        XCTAssertEqual(selected, own.id)
        XCTAssertFalse(BuiltInAI.sync(offer: nil, name: "Built-in", providers: &providers, selected: &selected, consents: &consents))

        // Present but not selected when the user already uses their own provider.
        XCTAssertTrue(BuiltInAI.sync(offer: offer, name: "Built-in", providers: &providers, selected: &selected, consents: &consents))
        XCTAssertEqual(selected, own.id)
    }

    func testSignOutClearsSessionEvenOffline() async throws {
        let server = FakeServer(), account = make(server)
        try await signIn(account)
        await account.signOut()
        let saved = await account.credentials()
        XCTAssertNil(saved)
        do {
            _ = try await account.authorized { client, token in try await client.account(token: token) }
            XCTFail("signed-out call succeeded")
        } catch let error as ServiceError {
            XCTAssertTrue(error.isUnauthorized)
        }
    }
}

private actor FirstByte {
    private var firstText: Date?, sawReasoning = false
    func note(reasoning: Bool, text: Bool) {
        if reasoning { sawReasoning = true }
        if text, firstText == nil { firstText = Date() }
    }
    func summary(since start: Date) -> String {
        "first text at \(firstText.map { String(format: "%.1f", $0.timeIntervalSince(start)) } ?? "-")s, reasoning shown: \(sawReasoning)"
    }
}

/// Runs against a real xsime-server when XSIME_E2E_URL is set. XSIME_E2E_CODE_CMD is a shell
/// command that prints the server log (XSIME_MAIL=log), from which the code is read.
final class ServiceEndToEndTests: XCTestCase {
    #if os(macOS)
    private func latestCode(for email: String) throws -> String {
        let process = Process(), pipe = Pipe()
        process.executableURL = URL(fileURLWithPath: "/bin/sh")
        process.arguments = ["-c", ProcessInfo.processInfo.environment["XSIME_E2E_CODE_CMD"]!]
        process.standardOutput = pipe
        try process.run()
        let log = String(decoding: pipe.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
        process.waitUntilExit()
        let line = try XCTUnwrap(log.split(separator: "\n").last { $0.contains(email) && $0.contains("code is") })
        let match = try XCTUnwrap(line.range(of: #"code is: (\d{6})"#, options: .regularExpression))
        return String(line[match].suffix(6))
    }

    /// Needs a server started with XSIME_AI=on. Set XSIME_E2E_AI=1 to run.
    func testBuiltInAIAgainstRealServer() async throws {
        let env = ProcessInfo.processInfo.environment
        guard let address = env["XSIME_E2E_URL"], env["XSIME_E2E_CODE_CMD"] != nil, env["XSIME_E2E_AI"] != nil else {
            throw XCTSkip("set XSIME_E2E_URL, XSIME_E2E_CODE_CMD and XSIME_E2E_AI to run")
        }
        let email = "ai-\(UUID().uuidString.prefix(8).lowercased())@example.com"
        let account = ServiceAccount(store: MemoryStore(), platform: "macos")
        let challenge = try await account.startSignIn(address: address, email: email)
        try await account.completeSignIn(address: address, challenge: challenge, code: try latestCode(for: email), deviceName: "E2E AI")

        let found = try await account.builtInAI()
        let offer = try XCTUnwrap(found)
        XCTAssertEqual(offer.baseURL, address + "/v1/ai")
        var providers = [ProviderConfiguration](), selected: UUID?, consents = [String]()
        BuiltInAI.sync(offer: offer, name: "XSIME AI", providers: &providers, selected: &selected, consents: &consents)
        let provider = try XCTUnwrap(providers.first)

        // The keyboard's own request, with the access token where an API key would go. A test
        // server is plain HTTP on loopback, which a provider address may not be, so the request
        // is built for an HTTPS stand-in and pointed back at the server.
        func request(model: String, token: String, extra: [String: Any]? = nil) throws -> URLRequest {
            var standIn = provider
            standIn.baseURL = "https://stand-in.invalid/v1/ai"
            standIn.model = model
            var request = try AIRequest.make(provider: standIn, key: token, source: "你好", instruction: AIPrompt.ask,
                                             consent: standIn.consentIdentity, extra: extra ?? AIThinking.off.attempts(model: model)[0])
            request.url = URL(string: offer.baseURL + "/chat/completions")
            return request
        }
        let token = try await account.accessToken().token
        let reply = try await AIClient().generate(try request(model: provider.model, token: token)) { _, _ in }
        XCTAssertFalse(reply.isEmpty)
        print("built-in AI replied with \(reply.count) characters")

        var usage = try await account.authorized { client, token in try await client.aiUsage(token: token) }
        XCTAssertGreaterThan(usage.usedTokens, 0)

        // With XSIME_E2E_AI=models: every offered model, thinking off and on, stepping through
        // the spellings the way the keyboard does when a service rejects one.
        if env["XSIME_E2E_AI"] == "models" {
            for model in offer.models {
                for level in [AIThinking.off, .medium] {
                    let attempts = level.attempts(model: model)
                    var outcome = "no attempt accepted"
                    for (index, extra) in attempts.enumerated() {
                        let started = Date(), first = FirstByte()
                        let before = try await account.authorized { client, token in try await client.aiUsage(token: token) }
                        do {
                            let text = try await AIClient().generate(try request(model: model, token: token, extra: extra)) { text, reasoning in
                                await first.note(reasoning: !reasoning.isEmpty, text: !text.isEmpty)
                            }
                            let after = try await account.authorized { client, token in try await client.aiUsage(token: token) }
                            let seen = await first.summary(since: started)
                            outcome = "attempt \(index) \(extra.keys.sorted()) ok, \(text.count) chars, \(seen), "
                                + "total \(String(format: "%.1f", Date().timeIntervalSince(started)))s, tokens +\(after.usedTokens - before.usedTokens)"
                            XCTAssertGreaterThan(after.usedTokens, before.usedTokens, "\(model) was not metered")
                            break
                        } catch CoreError.response(let code) where (code == 400 || code == 422) && index < attempts.count - 1 {
                            continue
                        } catch {
                            outcome = "attempt \(index) \(extra.keys.sorted()) failed: \(error)"
                            XCTFail("\(model) \(level): \(error)")
                            break
                        }
                    }
                    print("E2E-AI \(model) thinking=\(level.rawValue): \(outcome)")
                }
            }
        }

        func status(_ request: URLRequest) async -> Int {
            do { _ = try await AIClient().generate(request) { _, _ in }; return 200 }
            catch CoreError.response(let code) { return code } catch { return -1 }
        }
        let unknownModel = await status(try request(model: "not-offered", token: token))
        XCTAssertEqual(unknownModel, 404)
        let badToken = await status(try request(model: provider.model, token: "xa_wrong"))
        XCTAssertEqual(badToken, 401)

        // With XSIME_E2E_AI=quota the server's allowance is small enough to run out.
        if env["XSIME_E2E_AI"] == "quota" {
            var last = 200
            for _ in 0..<8 where last == 200 { last = await status(try request(model: provider.model, token: token)) }
            XCTAssertEqual(last, 429)
            XCTAssertNotNil(BuiltInAI.message(status: last, chinese: true))
            usage = try await account.authorized { client, token in try await client.aiUsage(token: token) }
            XCTAssertGreaterThanOrEqual(usage.usedTokens, usage.limitTokens)
        }
        await account.signOut()
    }

    func testFullFlowAgainstRealServer() async throws {
        let env = ProcessInfo.processInfo.environment
        guard let address = env["XSIME_E2E_URL"], env["XSIME_E2E_CODE_CMD"] != nil else {
            throw XCTSkip("set XSIME_E2E_URL and XSIME_E2E_CODE_CMD to run")
        }
        let email = "e2e-\(UUID().uuidString.prefix(8).lowercased())@example.com"
        let first = ServiceAccount(store: MemoryStore(), platform: "macos")
        let second = ServiceAccount(store: MemoryStore(), platform: "ios")

        var challenge = try await first.startSignIn(address: address, email: email.uppercased())
        XCTAssertEqual(challenge.email, email)
        try await first.completeSignIn(address: address, challenge: challenge, code: try latestCode(for: email), deviceName: "E2E Mac")
        let info = try await first.authorized { client, token in try await client.account(token: token) }
        XCTAssertEqual(info.email, email)

        // A second device on the same account (a new code needs a minute's gap on the server).
        try await Task.sleep(nanoseconds: 61_000_000_000)
        challenge = try await second.startSignIn(address: address, email: email)
        try await second.completeSignIn(address: address, challenge: challenge, code: try latestCode(for: email), deviceName: "E2E iPhone")
        let devices = try await second.authorized { client, token in try await client.devices(token: token) }
        XCTAssertEqual(Set(devices.map(\.name)), ["E2E Mac", "E2E iPhone"])
        XCTAssertEqual(devices.filter(\.isCurrent).map(\.platform), ["ios"])

        // Removing the first device ends its session at once.
        let firstDeviceID = await first.deviceID()
        let firstID = try XCTUnwrap(firstDeviceID)
        try await second.authorized { client, token in try await client.removeDevice(firstID, token: token) }
        do {
            _ = try await first.authorized { client, token in try await client.account(token: token) }
            XCTFail("removed device still signed in")
        } catch let error as ServiceError {
            XCTAssertTrue(error.isUnauthorized)
        }
        let cleared = await first.credentials()
        XCTAssertNil(cleared)

        // Deletion: start, confirm with the emailed code, and the session is gone.
        let deletion = try await second.authorized { client, token in try await client.startDeletion(token: token) }
        let until = try await second.confirmDeletion(challengeID: deletion, code: try latestCode(for: email))
        XCTAssertGreaterThan(until.timeIntervalSinceNow, 6 * 24 * 3600)
        let gone = await second.credentials()
        XCTAssertNil(gone)
    }
    #endif
}
