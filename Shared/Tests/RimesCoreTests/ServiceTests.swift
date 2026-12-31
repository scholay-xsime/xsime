import CryptoKit
import XCTest
@testable import RimesCore

private final class MemoryStore: ServiceSecretStore, @unchecked Sendable {
    private let lock = NSLock()
    private var items: [String: Data] = [:]
    private var closed = false, refusal: Int?
    /// Stands for the keychain of a locked device: nothing can be read, not even that nothing is there.
    var isClosed: Bool { get { lock.withLock { closed } } set { lock.withLock { closed = newValue } } }
    /// What the keychain answers to whatever it is given to keep, when it does not keep it.
    var writingFails: Int? { get { lock.withLock { refusal } } set { lock.withLock { refusal = newValue } } }
    func read(_ key: String) throws -> Data? {
        try lock.withLock { if closed { throw NSError(domain: NSOSStatusErrorDomain, code: -25308) }; return items[key] }
    }
    func write(_ data: Data, key: String) throws {
        try lock.withLock { if let refusal { throw NSError(domain: NSOSStatusErrorDomain, code: refusal) }; items[key] = data }
    }
    func delete(_ key: String) throws { lock.withLock { items[key] = nil } }
}

/// Holds back whoever waits until it is opened.
private actor Gate {
    private var isOpen = false
    private var waiting: [CheckedContinuation<Void, Never>] = []
    func wait() async { if !isOpen { await withCheckedContinuation { waiting.append($0) } } }
    func open() { isOpen = true; waiting.forEach { $0.resume() }; waiting = [] }
}

private final class Clock: @unchecked Sendable {
    private let lock = NSLock()
    private var value = Date(timeIntervalSince1970: 1_800_000_000)
    var now: Date { lock.withLock { value } }
    func advance(_ seconds: TimeInterval) { lock.withLock { value += seconds } }
}

/// Stands in for a site's `/api/account` and `/api/ai` routes, following the Center's rules
/// for clients: a code works once and only with its verifier, and a refresh replaces both tokens.
/// The refresh token it was made with stays good until the new pair is first used; shown after
/// that, it ends the sign-in.
private final class FakeSite: ServiceTransport, @unchecked Sendable {
    private let lock = NSLock()
    var models = ["fast", "deep"]
    var aiOff = false
    var limit = 300, remaining = 298
    /// What the answer lists under `windows`, or nil for a site that counts by the day alone.
    var windows: [Any]?
    /// What the answer says of the model under `disclosure`, or nil for a site that says nothing.
    var modelNotice: Any?
    /// Answers every call with this status, as a service in trouble would.
    var failing: Int?
    var offline = false
    /// Makes a refresh slow enough for two callers to overlap.
    var refreshDelay: UInt64 = 0
    /// Runs while the answer to a refresh is on its way, with how many were asked for by then.
    /// Throwing loses the answer; the site has given it all the same.
    var whileAnswering: (@Sendable (_ refresh: Int) async throws -> Void)?
    private(set) var refreshCalls = 0
    /// Why the sign-in ended, where the site says so.
    private var endReason: String?
    /// How often the kept conversations were deleted.
    private(set) var forgotten = 0
    /// What the answers say of the account's choice under `improve`: true until its owner says
    /// no, or nil for a site that leaves the field out.
    var improve: Bool?
    /// A site whose token answers say nothing of the choice, though `me` does.
    var tokensLeaveImproveOut = false
    /// What the choice was set to, and by which terms.
    struct Improve: Equatable { var agree: Bool; var notice: String }
    private(set) var improveAsked: [Improve] = []
    /// The site takes the choice, but its answer does not arrive.
    var losesImproveAnswer = false
    private(set) var revoked: [String] = []
    private(set) var deviceNames: [String] = []
    /// The account's password, which deleting it asks for again.
    let password = "stand-in-password"
    /// An account made by signing in with a platform: no address, no password.
    var passwordless = false
    /// What the answers say of the account's membership: a JSON object, `NSNull()` for an
    /// ordinary account, or nil for a site that knows no memberships and leaves the field out.
    var membership: Any?
    /// A site whose proxy does not pass `GET /api/account/me` on.
    var withoutMe = false
    /// What `me` answers in place of the account, as a site of another shape would.
    var meAnswer: [String: Any]?
    /// Makes `me` slow enough for something else to happen meanwhile.
    var meDelay: UInt64 = 0
    /// Runs before `me` is answered, to do something while the answer is on its way.
    var beforeMe: (@Sendable () async -> Void)?
    /// Runs once `me` has been answered, before the answer arrives.
    var whileMeTravels: (@Sendable () async -> Void)?
    private(set) var meCalls = 0
    private(set) var deleted = false
    private var codes: [String: String] = [:] // code → challenge
    private var generation = 0
    private var live = false
    private var spent: Set<String> = []
    /// The refresh token the newest pair was given for, until that pair is first used.
    private var traded: String?
    var access: String { lock.withLock { "rssd_at_\(generation)" } }
    var refresh: String { lock.withLock { "rssd_rt_\(generation)" } }

    /// What the sign-in page does once the user agrees: issues a code for this request.
    func agree(to request: ServiceSignInRequest) -> URL {
        let query = URLComponents(url: request.url, resolvingAgainstBaseURL: false)!.queryItems!
        let value = { (name: String) in query.first { $0.name == name }!.value! }
        precondition(URLComponents(url: request.url, resolvingAgainstBaseURL: false)!.path == "/account/authorize/" && value("client_id") == "xsime" && value("code_challenge_method") == "S256")
        let code = "rssd_code_\(UUID().uuidString)"
        lock.withLock { codes[code] = value("code_challenge") }
        return URL(string: "\(value("redirect_uri"))?code=\(code)&state=\(value("state"))")!
    }

    /// What the site's own page does when the visitor deletes the account there.
    func deleteOnSite() { lock.withLock { deleted = true; live = false } }

    /// Another of the account's devices takes this one off the list, which ends its sign-in.
    func removeDevice() { lock.withLock { live = false; endReason = "device_removed" } }

    /// Ends the access token without the client knowing, as a refresh elsewhere would.
    func expireAccessToken() { lock.withLock { generation += 1 } }

    func send(_ request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        if lock.withLock({ offline }) { throw URLError(.notConnectedToInternet) }
        let body = request.httpBody.flatMap { try? JSONSerialization.jsonObject(with: $0) } as? [String: Any] ?? [:]
        if refreshDelay > 0, body["grantType"] as? String == "refresh_token" { try await Task.sleep(nanoseconds: refreshDelay) }
        if meDelay > 0, request.url?.path == "/api/account/me" { try await Task.sleep(nanoseconds: meDelay) }
        if let beforeMe, request.url?.path == "/api/account/me" { await beforeMe() }
        let answer = handle(request, body)
        if let whileMeTravels, request.url?.path == "/api/account/me" { await whileMeTravels() }
        if losesImproveAnswer, request.url?.path == "/api/account/improve" { throw URLError(.networkConnectionLost) }
        if let whileAnswering, body["grantType"] as? String == "refresh_token" { try await whileAnswering(lock.withLock { refreshCalls }) }
        return answer
    }

    private func reply(_ request: URLRequest, _ status: Int, _ json: [String: Any]) -> (Data, HTTPURLResponse) {
        (try! JSONSerialization.data(withJSONObject: json),
         HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: nil, headerFields: nil)!)
    }

    private func failure(_ request: URLRequest, _ status: Int, _ code: String, reason: String? = nil) -> (Data, HTTPURLResponse) {
        var error = ["code": code, "message": code]
        error["reason"] = reason
        return reply(request, status, ["error": error])
    }

    /// The first call with the newest pair uses up the refresh token it was given for.
    private func isSignedIn(_ bearer: String?) -> Bool {
        guard live, bearer == "rssd_at_\(generation)" else { return false }
        traded = nil
        return true
    }

    /// The account as every answer describes it.
    private func account() -> [String: Any] {
        var json: [String: Any] = passwordless
            ? ["email": NSNull(), "identities": [["platform": "linuxdo", "label": "neo"]]]
            : ["email": "reader@example.test", "identities": [[String: Any]]()]
        if let membership { json["membership"] = membership }
        if let improve { json["improve"] = improve }
        return json
    }

    private func issue(_ request: URLRequest) -> (Data, HTTPURLResponse) {
        spent.insert("rssd_rt_\(generation)")
        generation += 1
        live = true
        var account = account()
        if tokensLeaveImproveOut { account["improve"] = nil }
        return reply(request, 201, ["tokenType": "Bearer", "accessToken": "rssd_at_\(generation)", "expiresIn": 3600,
                                    "refreshToken": "rssd_rt_\(generation)", "account": account])
    }

    private func handle(_ request: URLRequest, _ body: [String: Any]) -> (Data, HTTPURLResponse) {
        lock.lock()
        defer { lock.unlock() }
        if let failing { return failure(request, failing, failing == 429 ? "account_rate_limited" : "upstream_unavailable") }
        let bearer = request.value(forHTTPHeaderField: "Authorization")?.replacingOccurrences(of: "Bearer ", with: "")
        precondition(request.value(forHTTPHeaderField: "Cookie") == nil && request.value(forHTTPHeaderField: "Origin") == nil)
        switch (request.httpMethod ?? "GET", request.url!.path) {
        case ("POST", "/api/account/token"):
            if body["grantType"] as? String == "authorization_code" {
                guard body["clientId"] as? String == "xsime", body["redirectUri"] as? String == "xsime://sign-in" else {
                    return failure(request, 400, "account_client_unknown")
                }
                // The first attempt spends the code, right or wrong.
                guard let code = body["code"] as? String, let challenge = codes.removeValue(forKey: code),
                      let verifier = body["codeVerifier"] as? String,
                      Data(SHA256.hash(data: Data(verifier.utf8))).base64EncodedString()
                        .replacingOccurrences(of: "+", with: "-").replacingOccurrences(of: "/", with: "_")
                        .replacingOccurrences(of: "=", with: "") == challenge
                else { return failure(request, 400, "account_grant_invalid") }
                if let name = body["deviceName"] as? String { deviceNames.append(name) }
                traded = nil
                endReason = nil
                return issue(request)
            }
            guard body["grantType"] as? String == "refresh_token", body["clientId"] as? String == "xsime",
                  let token = body["refreshToken"] as? String else { return failure(request, 400, "account_invalid_request") }
            refreshCalls += 1
            let isNewest = token == "rssd_rt_\(generation)"
            guard live, isNewest || token == traded else {
                if spent.contains(token) { live = false } // a replay ends the sign-in
                return failure(request, 400, "account_grant_invalid", reason: endReason)
            }
            if isNewest { traded = token }
            return issue(request)
        case ("POST", "/api/account/token/revoke"):
            if let token = body["refreshToken"] as? String {
                revoked.append(token)
                if token == "rssd_rt_\(generation)" { live = false }
            }
            return reply(request, 200, ["signedIn": false])
        case ("GET", "/api/account/me"):
            meCalls += 1
            if withoutMe { return failure(request, 404, "not_found") }
            guard isSignedIn(bearer) else { return failure(request, 401, "account_token_invalid") }
            return reply(request, 200, meAnswer ?? ["account": account(), "client": ["id": "xsime"]])
        case ("POST", "/api/account/improve"):
            guard improve != nil else { return failure(request, 404, "not_found") }
            guard isSignedIn(bearer) else { return failure(request, 401, "account_token_invalid") }
            guard body.count == 2, let agree = body["agree"] as? Bool, let notice = body["notice"] as? String, !notice.isEmpty else {
                return failure(request, 400, "account_invalid_request")
            }
            improveAsked.append(Improve(agree: agree, notice: notice))
            improve = agree
            if !agree { forgotten += 1 } // what was kept for it goes with it
            return reply(request, 201, ["improve": agree])
        case ("POST", "/api/account/delete"):
            guard isSignedIn(bearer) else { return failure(request, 401, "account_token_invalid") }
            // An account without a password is deleted only from the site's page.
            if passwordless { return failure(request, 403, "account_reauth_required") }
            guard body["password"] as? String == password else { return failure(request, 403, "account_wrong_password") }
            // The account and every sign-in with it go.
            deleted = true
            live = false
            return reply(request, 201, ["deleted": true, "signedIn": false, "account": NSNull()])
        case ("GET", "/api/ai/session"):
            if aiOff { return failure(request, 403, "service_unavailable") }
            guard isSignedIn(bearer) else { return failure(request, 401, "account_token_invalid") }
            var json: [String: Any] = ["signedIn": true, "day": "2026-12-15", "limit": limit, "remaining": remaining, "ownKey": false]
            if let windows { json["windows"] = windows }
            if let modelNotice { json["disclosure"] = modelNotice }
            if !models.isEmpty { json["models"] = models; json["defaultModel"] = models[0] }
            return reply(request, 200, json)
        case ("POST", "/api/ai/v1/messages"):
            if aiOff { return failure(request, 403, "service_unavailable") }
            guard isSignedIn(bearer) else { return failure(request, 401, "account_token_invalid") }
            // Nothing else is asked through this stand-in: the answers are `FakeAI`'s.
            guard body.count == 1, body["conversation_consent"] as? String == "withdrawn" else { return failure(request, 400, "ai_invalid_request") }
            forgotten += 1
            return reply(request, 200, ["conversations": "deleted"])
        default:
            return failure(request, 404, "not_found")
        }
    }
}

/// Stands in for a site's AI route in front of `URLSession`: hands out one answer after
/// another and keeps what it was asked.
private final class FakeAI: URLProtocol {
    struct Answer { var status: Int; var body: String }
    private static let lock = NSLock()
    nonisolated(unsafe) private static var answers: [Answer] = []
    nonisolated(unsafe) private static var tokens: [String] = []
    static func plan(_ next: [Answer]) { lock.withLock { answers = next; tokens = [] } }
    static var askedWith: [String] { lock.withLock { tokens } }
    static var client: AIClient {
        AIClient(configuration: {
            let configuration = URLSessionConfiguration.ephemeral
            configuration.protocolClasses = [FakeAI.self]
            return configuration
        })
    }
    static func refusal(_ status: Int, _ code: String) -> Answer {
        Answer(status: status, body: #"{"type":"error","error":{"type":"rate_limit_error","code":"\#(code)","message":"no"}}"#)
    }
    /// An answer with these events, in either format of the AI routes.
    static func stream(_ events: [String]) -> Answer { Answer(status: 200, body: events.map { "data: \($0)\n\n" }.joined()) }
    static let good = Answer(status: 200, body: """
    data: {"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":"好的"}}

    data: {"type":"message_delta","delta":{"stop_reason":"end_turn"}}

    data: {"type":"message_stop"}


    """)

    override class func canInit(with request: URLRequest) -> Bool { true }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }
    override func stopLoading() {}
    override func startLoading() {
        let answer = Self.lock.withLock { () -> Answer in
            Self.tokens.append(request.value(forHTTPHeaderField: "Authorization")?.replacingOccurrences(of: "Bearer ", with: "") ?? "")
            return Self.answers.isEmpty ? Answer(status: 500, body: "") : Self.answers.removeFirst()
        }
        let response = HTTPURLResponse(url: request.url!, statusCode: answer.status, httpVersion: nil, headerFields: nil)!
        client?.urlProtocol(self, didReceive: response, cacheStoragePolicy: .notAllowed)
        client?.urlProtocol(self, didLoad: Data(answer.body.utf8))
        client?.urlProtocolDidFinishLoading(self)
    }
}

final class ServiceClientTests: XCTestCase {
    /// The rule both implementations keep: `docs/protocols/service-address.md`.
    func testAddressVectors() throws {
        let vectors = try DeviceProtocolTests.vectors("service-address")
        XCTAssertEqual(vectors["official"] as? String, ServiceAddress.official)
        let valid = try XCTUnwrap(vectors["valid"] as? [[String: Any]]), invalid = try XCTUnwrap(vectors["invalid"] as? [String])
        XCTAssertFalse(valid.isEmpty || invalid.isEmpty)
        for entry in valid {
            let input = try XCTUnwrap(entry["input"] as? String), origin = try XCTUnwrap(entry["origin"] as? String)
            XCTAssertEqual(try ServiceAddress.normalize(input), origin, input)
            XCTAssertEqual(try ServiceAddress.normalize(origin), origin, "kept as it is: " + origin)
            XCTAssertEqual(ServiceAddress.isOfficial(input), entry["official"] as? Bool, input)
            XCTAssertEqual(try ServiceClient(address: input).origin, origin, input)
            // What a platform takes that reaches other machines by HTTPS only.
            let plain = entry["plain"] as? String
            XCTAssertEqual(plain != nil, origin.hasPrefix("http://"), input)
            for (rule, taken) in [(ServiceAddress.PlainHTTP.thisDevice, plain == nil || plain == "device"), (.never, plain == nil)] {
                if taken {
                    XCTAssertEqual(try ServiceAddress.normalize(input, plainHTTP: rule), origin, input)
                } else {
                    XCTAssertThrowsError(try ServiceAddress.normalize(input, plainHTTP: rule), input) { XCTAssertEqual(($0 as? ServiceError)?.code, "address_needs_https", input) }
                }
            }
        }
        for input in invalid {
            for rule in [ServiceAddress.PlainHTTP.ownNetwork, .thisDevice, .never] {
                XCTAssertThrowsError(try ServiceAddress.normalize(input, plainHTTP: rule), input) { XCTAssertEqual(($0 as? ServiceError)?.code, "invalid_address", input) }
            }
            XCTAssertFalse(ServiceAddress.isOfficial(input), input)
        }
        XCTAssertEqual(ServiceAddress.shown("https://xsime.com"), "xsime.com")
        XCTAssertEqual(ServiceAddress.shown(" http://192.168.1.20:8080/ "), "192.168.1.20:8080")
        XCTAssertEqual(ServiceAddress.shown("not an address"), "not an address")
    }

    func testAddressRules() {
        XCTAssertEqual(try ServiceClient.normalize(" xsime.example/ ").absoluteString, "https://xsime.example")
        XCTAssertEqual(try ServiceClient.normalize("http://127.0.0.1:8080").absoluteString, "http://127.0.0.1:8080")
        for bad in ["http://xsime.example", "https://user@xsime.example", "https://xsime.example/path", "https://xsime.example?x=1", "ftp://xsime.example", ""] {
            XCTAssertThrowsError(try ServiceClient.normalize(bad), bad)
        }
        XCTAssertEqual(try ServiceClient(address: "https://xsime.example").aiBaseURL, "https://xsime.example/api/ai/v1")
        XCTAssertEqual(try ServiceClient(address: "https://xsime.example").accountPage.absoluteString, "https://xsime.example/account/")
    }

    /// The verifier and challenge of RFC 7636, appendix B.
    func testSignInRequestCarriesThePKCEChallenge() throws {
        let client = try ServiceClient(address: "https://svc.test", transport: FakeSite())
        let request = client.signInRequest(verifier: "dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk", state: "state-1")
        XCTAssertEqual(request.url.absoluteString,
                       "https://svc.test/account/authorize/?client_id=xsime&redirect_uri=xsime://sign-in&code_challenge=E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM&code_challenge_method=S256&state=state-1")
        XCTAssertEqual(request.address, "https://svc.test")

        let fresh = client.signInRequest(), other = client.signInRequest()
        XCTAssertEqual(fresh.codeVerifier.count, 43)
        XCTAssertGreaterThanOrEqual(fresh.state.count, 22)
        XCTAssertNotEqual(fresh.codeVerifier, other.codeVerifier)
        XCTAssertNotEqual(fresh.state, other.state)
        XCTAssertNil(fresh.codeVerifier.rangeOfCharacter(from: CharacterSet(charactersIn: "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_").inverted))
        XCTAssertFalse(fresh.url.absoluteString.contains(fresh.codeVerifier), "the verifier never leaves the device before the trade")
    }

    func testOnlyThisRequestsAnswerIsAccepted() throws {
        let request = try ServiceClient(address: "https://svc.test", transport: FakeSite()).signInRequest(verifier: "v", state: "s1")
        func code(_ text: String) throws -> String { try ServiceClient.code(from: URL(string: text)!, for: request) }
        XCTAssertEqual(try code("xsime://sign-in?code=c1&state=s1"), "c1")
        XCTAssertEqual(try code("XSIME://sign-in?state=s1&code=c1"), "c1")
        for (text, expected) in [
            ("xsime://sign-in?code=c1&state=other", ServiceError.signInMismatch),
            ("xsime://sign-in?code=c1", .signInMismatch),
            ("xsime://sign-in?state=s1", .signInMismatch),
            ("xsime://sign-in?code=&state=s1", .signInMismatch),
            ("xsime://other?code=c1&state=s1", .signInMismatch),
            ("xsime://sign-in/extra?code=c1&state=s1", .signInMismatch),
            ("https://sign-in?code=c1&state=s1", .signInMismatch),
            ("xsime://sign-in?error=access_denied&state=s1", .signInCancelled),
            // A refusal that is not this request's is not believed either.
            ("xsime://sign-in?error=access_denied&state=other", .signInMismatch),
        ] {
            XCTAssertThrowsError(try code(text), text) { XCTAssertEqual($0 as? ServiceError, expected, text) }
        }
    }
}

/// 2027-06-30T00:00:00Z, after the test clock's start.
private let memberUntil = Date(timeIntervalSince1970: 1_814_313_600)
private let memberJSON: [String: Any] = ["plan": "member", "until": "2027-06-30T00:00:00.000Z", "entitlements": ["ai"]]
private let member = ServiceMembership(plan: "member", until: memberUntil, entitlements: ["ai"])

final class ServiceMembershipTests: XCTestCase {
    private func read(_ json: [String: Any]) -> ServiceMembership? { ServiceClient.membership(json) }

    func testAMembershipIsReadOnlyWhenItIsWhole() {
        XCTAssertEqual(read(memberJSON), member)
        // Without fractions of a second, and in another zone, it is the same moment.
        XCTAssertEqual(read(["plan": "member", "until": "2027-06-30T00:00:00Z"])?.until, memberUntil)
        XCTAssertEqual(read(["plan": "member", "until": "2027-06-30T08:00:00+08:00"])?.until, memberUntil)
        // No end, said either way. What this build does not know is kept; what is not a name is dropped.
        XCTAssertEqual(read(["plan": "member", "until": NSNull(), "entitlements": ["ai", "relay", 7] as [Any]]),
                       ServiceMembership(plan: "member", until: nil, entitlements: ["ai", "relay"]))
        XCTAssertEqual(read(["plan": "member"]), ServiceMembership(plan: "member"))

        // An ordinary account, and answers that are not a membership.
        XCTAssertNil(ServiceClient.membership(nil))
        XCTAssertNil(ServiceClient.membership(NSNull()))
        XCTAssertNil(ServiceClient.membership("member"))
        XCTAssertNil(read(["until": NSNull()]))
        XCTAssertNil(read(["plan": ""]))
        XCTAssertNil(read(["plan": 1]))
        // An end that cannot be read must not turn into "no end".
        for end in ["2027-06-30", "soon", 1_814_313_600, true] as [Any] {
            XCTAssertNil(read(["plan": "member", "until": end]), "\(end)")
        }
    }

    func testAMembershipLastsUntilItsEnd() {
        XCTAssertTrue(ServiceMembership(plan: "member").isActive(at: .distantFuture))
        XCTAssertTrue(member.isActive(at: memberUntil - 1))
        XCTAssertFalse(member.isActive(at: memberUntil))
    }

    func testTheAccountOfAnAnswer() {
        XCTAssertEqual(ServiceClient.account(["email": "reader@example.test", "membership": memberJSON] as [String: Any]),
                       ServiceAccountInfo(email: "reader@example.test", identities: [], membership: member))
        XCTAssertEqual(ServiceClient.account(["email": NSNull(), "identities": [["platform": "linuxdo", "label": "neo"]], "membership": NSNull()] as [String: Any]),
                       ServiceAccountInfo(email: "", identities: [ServiceIdentity(platform: "linuxdo", label: "neo")], membership: nil))
        // Neither an address nor a platform: not an account, member or not.
        XCTAssertNil(ServiceClient.account(["email": NSNull(), "membership": memberJSON] as [String: Any]))
        XCTAssertNil(ServiceClient.account(nil))
    }

    /// The example of the Center's contract, asked in Shanghai at 14:02 that day.
    private let counted: [Any] = [
        ["period": "fiveHours", "limit": 100, "remaining": 37, "resetsAt": "2026-12-23T11:02:10.000Z"],
        ["period": "week", "limit": 1000, "remaining": 640, "resetsAt": "2026-12-30T06:02:10.000Z"],
        ["period": "month", "limit": 3000, "remaining": 2640, "resetsAt": "2027-01-22T06:02:10.000Z"],
    ]
    private let asked = Date(timeIntervalSince1970: 1_798_005_730) // 2026-12-23T06:02:10Z

    /// Whether conversations may be used to improve the answers: yes, no, or not offered.
    func testTheChoiceToImproveIsReadAsTheServiceSaysIt() {
        func read(_ improve: Any?) -> Bool? {
            var account: [String: Any] = ["email": "reader@example.test"]
            if let improve { account["improve"] = improve }
            return ServiceClient.account(account)?.improvement
        }
        XCTAssertEqual(read(true), true)
        XCTAssertEqual(read(false), false)
        XCTAssertNil(read(nil), "an older site leaves the field out")
        XCTAssertNil(read(NSNull())); XCTAssertNil(read("yes"), "what cannot be read is no choice")
    }

    func testAllowancePeriodsAreReadAsTheServiceListsThem() throws {
        let windows = try XCTUnwrap(ServiceClient.windows(counted))
        XCTAssertEqual(windows.map(\.period), [.fiveHours, .week, .month])
        XCTAssertEqual(windows[0], ServiceAIWindow(period: .fiveHours, limit: 100, remaining: 37, resetsAt: asked + 5 * 3600))
        XCTAssertEqual(windows[2].resetsAt, asked + 30 * 86_400)

        // Nothing counted yet: the period has no end to name.
        let fresh = try XCTUnwrap(ServiceClient.windows([["period": "month", "limit": 30, "remaining": 30, "resetsAt": NSNull()] as [String: Any]]))
        XCTAssertEqual(fresh, [ServiceAIWindow(period: .month, limit: 30, remaining: 30)])

        // A period of a later service, and an entry that is not whole, are left out; the rest
        // still shows, the shortest first whatever the order.
        let mixed: [Any] = [counted[2], ["period": "year", "limit": 9, "remaining": 9], "?", ["period": "week", "limit": "many"], counted[0]]
        XCTAssertEqual(ServiceClient.windows(mixed)?.map(\.period), [.fiveHours, .month])
        XCTAssertEqual(ServiceClient.windows([["period": "year", "limit": 9, "remaining": 9] as [String: Any]]), [])

        // An older service lists none: its two numbers are the day's.
        XCTAssertNil(ServiceClient.windows(nil))
        XCTAssertEqual(ServiceAIAllowance(limit: 300, remaining: 298).windows, [ServiceAIWindow(period: .day, limit: 300, remaining: 298)])
        XCTAssertEqual(ServiceAIAllowance(limit: 9, remaining: 9, windows: []).windows, [])
    }

    func testAllowanceTexts() throws {
        let shanghai = try XCTUnwrap(TimeZone(identifier: "Asia/Shanghai"))
        let windows = try XCTUnwrap(ServiceClient.windows(counted))
        func reset(_ window: ServiceAIWindow, _ chinese: Bool, at now: Date? = nil) -> String? {
            ServiceText.allowanceReset(window, now: now ?? asked, chinese: chinese, timeZone: shanghai)
        }
        XCTAssertEqual(windows.map { reset($0, true) }, ["19:02 恢复", "12月30日 14:02 恢复", "1月22日 14:02 恢复"])
        XCTAssertEqual(windows.map { reset($0, false) }, ["Back at 7:02 PM", "Back on Dec 30 at 2:02 PM", "Back on Jan 22 at 2:02 PM"])
        XCTAssertEqual(reset(windows[1], true, at: asked + 6 * 86_400), "明天 14:02 恢复")
        // The end of the site's day is midnight there.
        let day = ServiceAIWindow(period: .day, limit: 30, remaining: 3, resetsAt: Date(timeIntervalSince1970: 1_798_041_600))
        XCTAssertEqual(reset(day, true), "明天 00:00 恢复")
        // A time that has passed is not shown as one to wait for.
        XCTAssertNil(reset(windows[0], true, at: asked + 5 * 3600))
        // No time given: the day of an older service, or a period that has not begun.
        XCTAssertEqual(reset(ServiceAIWindow(period: .day, limit: 30, remaining: 3), true), "每天恢复")
        XCTAssertNil(reset(ServiceAIWindow(period: .week, limit: 30, remaining: 30), true))
        XCTAssertNotNil(ServiceText.allowanceNote(ServiceAIAllowance(limit: 100, remaining: 37, windows: windows), chinese: true))
        XCTAssertNil(ServiceText.allowanceNote(ServiceAIAllowance(limit: 30, remaining: 3), chinese: true))

        XCTAssertEqual(Set(ServiceAIPeriod.allCases.map { ServiceText.allowanceTitle($0, chinese: true) }).count, 4)
        XCTAssertEqual(ServiceText.allowanceCount(limit: 100, remaining: 37, chinese: true), "还剩 37 次，共 100 次")
    }

    func testEachRefusalSaysWhatRanOut() throws {
        let shanghai = try XCTUnwrap(TimeZone(identifier: "Asia/Shanghai"))
        let allowance = ServiceAIAllowance(limit: 100, remaining: 0, windows: ServiceClient.windows(counted))
        func say(_ code: String, _ status: Int = 429, _ allowance: ServiceAIAllowance? = nil, chinese: Bool = true) -> String {
            BuiltInAI.message(for: ServiceError(status: status, code: code, message: "service words"), allowance: allowance,
                              now: asked, chinese: chinese, timeZone: shanghai)
        }
        XCTAssertEqual(say("ai_five_hour_limit", 429, allowance), "犀术AI 5 小时内的次数已用完，19:02 恢复")
        XCTAssertEqual(say("ai_weekly_limit", 429, allowance), "犀术AI 7 天内的次数已用完，12月30日 14:02 恢复")
        XCTAssertEqual(say("ai_monthly_limit", 429, allowance), "犀术AI 30 天内的次数已用完，1月22日 14:02 恢复")
        XCTAssertEqual(say("ai_monthly_limit", 429, allowance, chinese: false),
                       "XSIME AI requests for these 30 days are used up. They are back on Jan 22 at 2:02 PM")
        // Without the time, or with the allowance of another period, it still names what ran out.
        XCTAssertEqual(say("ai_daily_limit"), "犀术AI 今天的次数已用完，请明天再试")
        XCTAssertEqual(say("ai_weekly_limit", 429, ServiceAIAllowance(limit: 30, remaining: 0)), "犀术AI 7 天内的次数已用完，请稍后再试")

        // Every refusal of the contract has words of its own or its status's, never the code
        // or the service's text.
        let refusals = [("ai_rate_limited", 429), ("ai_site_budget", 429), ("ai_busy", 503), ("ai_request_too_large", 413),
                        ("ai_invalid_request", 400), ("ai_request_rejected", 400), ("service_unavailable", 403), ("ai_sign_in_required", 403),
                        ("ai_upstream_unreachable", 502), ("ai_upstream_error", 502), ("ai_upstream_rejected", 502),
                        ("account_token_invalid", 401), ("signed_out", 401), ("ai_new_reason", 418)]
        for (code, status) in refusals {
            for chinese in [true, false] {
                let text = say(code, status, chinese: chinese)
                XCTAssertFalse(text.isEmpty || text.contains(code) || text.contains("service words"), code)
            }
        }
        // Too fast, and the service's own budget, are not the account's requests running out.
        XCTAssertFalse(say("ai_rate_limited").contains("用完"))
        XCTAssertFalse(say("ai_site_budget").contains("用完"))
    }

    func testTheModelNoticeIsShownAsTheServiceWordsIt() {
        XCTAssertEqual(ServiceClient.modelNotice(["model": " 某某大模型 ", "filing": "某地-某某-2026"]),
                       ServiceAIModelNotice(name: "某某大模型", filing: "某地-某某-2026"))
        XCTAssertEqual(ServiceClient.modelNotice(["model": "某某大模型", "filing": NSNull()] as [String: Any]), ServiceAIModelNotice(name: "某某大模型"))
        for nothing: Any? in [nil, NSNull(), "text", ["filing": "某地-某某-2026"], ["model": " "], ["model": NSNull(), "filing": NSNull()]] {
            XCTAssertNil(ServiceClient.modelNotice(nothing))
        }

        // A service that names its model without a number is not given the bundled number.
        XCTAssertEqual(BuiltInAI.modelNotice(from: ServiceAIModelNotice(name: "甲")), ServiceAIModelNotice(name: "甲"))
        XCTAssertEqual(BuiltInAI.modelNotice(from: nil), BuiltInAI.bundledModelNotice)

        // The number is the one of the filed model, not of the algorithm behind it.
        XCTAssertFalse(BuiltInAI.bundledModelNotice.filing.contains("网信算备"))
        XCTAssertFalse(BuiltInAI.bundledModelNotice.name.isEmpty || BuiltInAI.bundledModelNotice.filing.isEmpty)

        // Both words the labelling rules ask for.
        XCTAssertTrue(ServiceText.aiGenerated(chinese: true).contains("AI") && ServiceText.aiGenerated(chinese: true).contains("生成"))
    }

    func testARefusalIsReadFromEitherShape() {
        let chat = Data(#"{"error":{"code":"ai_weekly_limit","message":"m"}}"#.utf8)
        let messages = Data(#"{"type":"error","error":{"type":"rate_limit_error","code":"ai_weekly_limit","message":"m"}}"#.utf8)
        for body in [chat, messages] { XCTAssertEqual(ServiceError(status: 429, body: body), ServiceError(status: 429, code: "ai_weekly_limit", message: "m")) }
        XCTAssertEqual(ServiceError(status: 502, body: Data("<html>".utf8)), ServiceError(status: 502, code: "http_502", message: ""))
    }

    private func question(_ token: String) throws -> URLRequest {
        let provider = BuiltInAI.provider(for: ServiceAIOffer(baseURL: "https://svc.test/api/ai/v1"), name: "犀术AI")
        return try AIRequest.make(provider: provider, key: token, source: "你好", instruction: "", consent: provider.consentIdentity)
    }

    func testARefusedRequestSaysWhyOnlyWhenAsked() async throws {
        let request = try question("t")
        FakeAI.plan([FakeAI.refusal(429, "ai_five_hour_limit"), FakeAI.refusal(429, "ai_five_hour_limit"), .init(status: 502, body: "<html>")])
        do { _ = try await FakeAI.client.generate(request) { _, _ in }; XCTFail("answered") }
        catch CoreError.response(let status) { XCTAssertEqual(status, 429) }
        do { _ = try await FakeAI.client.generate(request, explained: true) { _, _ in }; XCTFail("answered") }
        catch let error as ServiceError { XCTAssertEqual(error.status, 429); XCTAssertEqual(error.code, "ai_five_hour_limit") }
        do { _ = try await FakeAI.client.generate(request, explained: true) { _, _ in }; XCTFail("answered") }
        catch let error as ServiceError { XCTAssertEqual(error, ServiceError(status: 502, code: "http_502", message: "")) }
    }

    /// The safety review can stop an answer that has begun. Whoever asked for reasons learns that
    /// it was the review, so the part on the screen can go; any other request still only fails.
    func testAnAnswerTheReviewStopsSaysSo() async throws {
        let started = #"{"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":"从前"}}"#
        let thought = #"{"type":"content_block_delta","index":0,"delta":{"type":"thinking_delta","thinking":"想"}}"#
        let stopped = #"{"type":"error","error":{"type":"permission_error","code":"ai_content_refused","message":"no"}}"#
        let failed = #"{"type":"error","error":{"type":"api_error","message":"回答中断了"}}"#
        let messages = try question("t")
        var chat = messages
        chat.url = URL(string: "https://svc.test/api/ai/v1/chat/completions")
        let chatStarted = #"{"choices":[{"delta":{"content":"从前"}}]}"#, chatStopped = #"{"error":{"code":"ai_content_refused","message":"no"}}"#

        func refusal(_ request: URLRequest, _ events: [String]) async throws -> ServiceError? {
            FakeAI.plan([FakeAI.stream(events)])
            do { _ = try await FakeAI.client.generate(request, explained: true) { _, _ in }; return nil } catch let error as ServiceError { return error }
        }
        for (request, events) in [(messages, [thought, started, stopped]), (messages, [thought, stopped]), (messages, [stopped]),
                                  (chat, [chatStarted, chatStopped]), (chat, [chatStopped])] {
            let error = try await refusal(request, events)
            XCTAssertEqual(error?.isContentRefused, true)
        }

        // Without a code nothing is known but that the answer is not whole, and an own provider's
        // errors are read as before.
        for (request, events, explained) in [(messages, [started, failed], true), (messages, [started, stopped], false), (chat, [chatStarted, chatStopped], false)] {
            FakeAI.plan([FakeAI.stream(events)])
            do { _ = try await FakeAI.client.generate(request, explained: explained) { _, _ in }; XCTFail("answered") }
            catch CoreError.incomplete {}
        }
    }

    func testRefusedTextIsWordedAndNotSentAgain() {
        // One sentence, whether the answer had begun or not, and whatever the status.
        for status in [200, 400, 403, 422, 451] {
            let refusal = ServiceError(status: status, code: "ai_content_refused", message: "service words")
            XCTAssertEqual(BuiltInAI.message(for: refusal, chinese: true), "这段内容没有通过审核，请换个说法再试。")
            XCTAssertEqual(BuiltInAI.message(for: refusal, chinese: false), "This text did not pass review. Please rephrase it and try again.")
            XCTAssertFalse(refusal.mayBeSpelling)
        }
        // A request the service cannot read may be written another way. Refused text is sent once.
        XCTAssertTrue(ServiceError(status: 400, code: "ai_request_rejected", message: "").mayBeSpelling)
        XCTAssertTrue(ServiceError(status: 422, code: "http_422", message: "").mayBeSpelling)
        XCTAssertFalse(ServiceError(status: 429, code: "ai_rate_limited", message: "").mayBeSpelling)
    }

    /// The user agrees once, where they sign in, so one sentence has to do here. These are the
    /// facts it may not lose: who answers, how long the copy for the review stays, and where the
    /// notice with the rest of it stands.
    func testTheAccountTextsKeepToTheFacts() throws {
        for chinese in [true, false] {
            let days = chinese ? "30 天" : "30 days"
            XCTAssertTrue(ServiceText.signedOutNote(chinese: chinese).contains("xsime.com"))
            XCTAssertTrue(ServiceText.signedOutNote(chinese: chinese).contains(chinese ? "阿里云" : "Alibaba Cloud"))
            XCTAssertTrue(ServiceText.improveNote(chinese: chinese).contains(days))
            XCTAssertTrue(ServiceText.conversationsDeleted(chinese: chinese).text.contains(days))
            // Not everything goes with the account, and not only the account goes.
            for part in chinese ? ["会员", "对话", "同步", "法律要求留存的记录除外"] : ["membership", "conversations", "synced", "except records the law requires"] {
                XCTAssertTrue(ServiceText.deleteConsequences(chinese: chinese).contains(part), part)
            }
        }
        XCTAssertEqual(try ServiceClient(address: "https://xsime.example").privacyPage.absoluteString, "https://xsime.example/privacy/")
    }

    func testMembershipTexts() throws {
        let utc = try XCTUnwrap(TimeZone(identifier: "UTC")), shanghai = try XCTUnwrap(TimeZone(identifier: "Asia/Shanghai"))
        // It ends as June 30 begins in UTC, so June 29 is the last day it covers there. In
        // Shanghai that moment is 08:00 on June 30.
        XCTAssertEqual(ServiceText.membershipValidity(member, chinese: true, timeZone: utc), "有效期至 2027年6月29日")
        XCTAssertEqual(ServiceText.membershipValidity(member, chinese: true, timeZone: shanghai), "有效期至 2027年6月30日")
        XCTAssertEqual(ServiceText.membershipValidity(member, chinese: false, timeZone: shanghai), "Until June 30, 2027")
        XCTAssertEqual(ServiceText.membershipValidity(ServiceMembership(plan: "member"), chinese: true), "长期有效")
        XCTAssertEqual(ServiceText.membershipValidity(ServiceMembership(plan: "member"), chinese: false), "No end date")

        XCTAssertNotNil(ServiceText.membershipAIBenefit(member, chinese: true))
        XCTAssertNotNil(ServiceText.membershipAIBenefit(member, chinese: false))
        XCTAssertNil(ServiceText.membershipAIBenefit(ServiceMembership(plan: "member", entitlements: ["relay"]), chinese: true))
        XCTAssertNil(ServiceText.membershipAIBenefit(nil, chinese: true))
        // Nothing here invites anyone to buy or upgrade: a membership is only ever granted.
        for chinese in [true, false] {
            let shown = ServiceText.membershipValidity(member, chinese: chinese) + (ServiceText.membershipAIBenefit(member, chinese: chinese) ?? "")
            for word in ["购买", "开通", "升级", "续费", "订阅", "buy", "purchase", "upgrade", "subscribe", "renew"] {
                XCTAssertFalse(shown.lowercased().contains(word), word)
            }
        }
    }
}

final class ServiceAccountTests: XCTestCase {
    private func make(_ site: FakeSite, store: MemoryStore = MemoryStore(), clock: Clock = Clock(), lock: URL? = nil,
                      patience: TimeInterval = 10, time: BackgroundTime = .unlimited) -> ServiceAccount {
        ServiceAccount(store: store, transport: site, refreshLock: lock, patience: patience, backgroundTime: time, now: { clock.now })
    }

    /// A lock file's place for one test.
    private func lockFile() -> URL {
        let file = FileManager.default.temporaryDirectory.appendingPathComponent("refresh-\(UUID()).lock")
        addTeardownBlock { try? FileManager.default.removeItem(at: file) }
        return file
    }

    /// Holds the lock as another process would, until the descriptor is closed.
    private func hold(_ lock: URL) throws -> Int32 {
        let file = open(lock.path, O_CREAT | O_RDWR, 0o600)
        guard file >= 0, flock(file, LOCK_EX | LOCK_NB) == 0 else { throw POSIXError(.EWOULDBLOCK) }
        return file
    }

    @discardableResult
    private func signIn(_ account: ServiceAccount, _ site: FakeSite, deviceName: String? = "Test Mac") async throws -> ServiceCredentials {
        let request = try await account.beginSignIn(address: "https://svc.test")
        return try await account.completeSignIn(request, callback: site.agree(to: request), deviceName: deviceName)
    }

    private func expect(_ code: String, _ work: () async throws -> Void, file: StaticString = #filePath, line: UInt = #line) async {
        do { try await work(); XCTFail("expected \(code)", file: file, line: line) }
        catch let error as ServiceError { XCTAssertEqual(error.code, code, file: file, line: line) }
        catch { XCTFail("unexpected \(error)", file: file, line: line) }
    }

    func testSignInStoresTheSession() async throws {
        let site = FakeSite(), clock = Clock(), account = make(site, clock: clock)
        let none = await account.credentials()
        XCTAssertNil(none)
        let saved = try await signIn(account, site)
        XCTAssertEqual(saved, ServiceCredentials(address: "https://svc.test", email: "reader@example.test", accessToken: "rssd_at_1",
                                                 accessExpiresAt: clock.now.addingTimeInterval(3600), refreshToken: "rssd_rt_1"))
        let stored = await account.credentials()
        XCTAssertEqual(stored, saved)
        XCTAssertEqual(site.deviceNames, ["Test Mac"])
        XCTAssertEqual(site.refreshCalls, 0)
    }

    func testACodeWorksOnceAndOnlyForItsRequest() async throws {
        let site = FakeSite(), account = make(site)
        let request = try await account.beginSignIn(address: "https://svc.test")
        let callback = site.agree(to: request)

        // Another sign-in's answer, or one with a changed state, is refused before any call.
        let other = try await account.beginSignIn(address: "https://svc.test")
        await expect("sign_in_mismatch") { try await account.completeSignIn(other, callback: callback, deviceName: nil) }

        // The right answer with the wrong verifier spends the code and stores nothing.
        var forged = request
        forged.codeVerifier = String(repeating: "x", count: 43)
        await expect("account_grant_invalid") { try await account.completeSignIn(forged, callback: callback, deviceName: nil) }
        await expect("account_grant_invalid") { try await account.completeSignIn(request, callback: callback, deviceName: nil) }
        let stored = await account.credentials()
        XCTAssertNil(stored)

        // Refusing on the page reaches the caller as a cancellation.
        let refused = URL(string: "xsime://sign-in?error=access_denied&state=\(request.state)")!
        await expect("sign_in_cancelled") { try await account.completeSignIn(request, callback: refused, deviceName: nil) }
        XCTAssertEqual(site.deviceNames, [])
    }

    func testRefreshOnExpiryAndOnRejection() async throws {
        let site = FakeSite(), clock = Clock(), account = make(site, clock: clock)
        try await signIn(account, site)

        var status = try await account.aiStatus()
        XCTAssertEqual(status.allowance, ServiceAIAllowance(limit: 300, remaining: 298))
        XCTAssertEqual(site.refreshCalls, 0)

        // About to expire: refreshed before the call.
        clock.advance(3590)
        status = try await account.aiStatus()
        XCTAssertNotNil(status.offer)
        XCTAssertEqual(site.refreshCalls, 1)
        var saved = await account.credentials()
        XCTAssertEqual(saved?.refreshToken, "rssd_rt_2")
        XCTAssertEqual(saved?.accessExpiresAt, clock.now.addingTimeInterval(3600))

        // Still fresh by the clock, but the service no longer takes the access token: one
        // refresh and one more try. Here the refresh token went stale with it, so the
        // sign-in is over and the stored session is cleared.
        site.expireAccessToken()
        await expect("account_grant_invalid") { _ = try await account.aiStatus() }
        saved = await account.credentials()
        XCTAssertNil(saved)
        await expect("signed_out") { _ = try await account.accessToken() }
    }

    func testAReplayedRefreshTokenEndsTheSession() async throws {
        let site = FakeSite(), store = MemoryStore(), clock = Clock(), account = make(site, store: store, clock: clock)
        let first = try await signIn(account, site)
        clock.advance(3590)
        _ = try await account.aiStatus()
        XCTAssertEqual(site.refreshCalls, 1)

        // The new pair is in use. An old copy of the session is put back, as a restored backup would do.
        try store.write(try JSONEncoder().encode(first), key: ServiceAccount.credentialsKey)
        do { _ = try await account.accessToken(); XCTFail("a spent refresh token was accepted") }
        catch let error as ServiceError { XCTAssertTrue(error.isUnauthorized); XCTAssertEqual(error.code, "account_grant_invalid") }
        let saved = await account.credentials()
        XCTAssertNil(saved)
    }

    func testTroubleAtTheServiceKeepsTheSession() async throws {
        let site = FakeSite(), clock = Clock(), account = make(site, clock: clock)
        let saved = try await signIn(account, site)
        clock.advance(3590)
        for status in [429, 502, 503] {
            site.failing = status
            do { _ = try await account.accessToken(); XCTFail("refreshed through \(status)") }
            catch let error as ServiceError { XCTAssertEqual(error.status, status) }
            let kept = await account.credentials()
            XCTAssertEqual(kept, saved, "a \(status) must not sign the user out")
        }
        site.failing = nil
        site.offline = true
        do { _ = try await account.accessToken(); XCTFail("refreshed offline") } catch { XCTAssertTrue(error is URLError) }
        let kept = await account.credentials()
        XCTAssertEqual(kept, saved)
        site.offline = false
        let token = try await account.accessToken()
        XCTAssertEqual(token.token, "rssd_at_2")
    }

    func testAdoptsTokensRefreshedByAnotherProcess() async throws {
        let site = FakeSite(), store = MemoryStore(), clock = Clock()
        let app = make(site, store: store, clock: clock), keyboard = make(site, store: store, clock: clock)
        try await signIn(app, site)
        _ = await keyboard.credentials()

        clock.advance(3590)
        _ = try await app.aiStatus()
        XCTAssertEqual(site.refreshCalls, 1)
        _ = try await keyboard.aiStatus()
        XCTAssertEqual(site.refreshCalls, 1, "the second process must not refresh again")

        // Signed out in one process: the other does not bring the session back.
        await app.signOut()
        await expect("signed_out") { _ = try await keyboard.accessToken() }
    }

    func testCallersInOneProcessShareARefresh() async throws {
        let site = FakeSite(), clock = Clock(), account = make(site, clock: clock)
        try await signIn(account, site)
        clock.advance(3590)
        site.refreshDelay = 200_000_000
        async let first = account.accessToken()
        async let second = account.accessToken()
        let tokens = try await [first.token, second.token]
        XCTAssertEqual(tokens, ["rssd_at_2", "rssd_at_2"])
        XCTAssertEqual(site.refreshCalls, 1)
    }

    /// Two processes whose tokens expire together must not both present the refresh token:
    /// the service would end the session. The lock file makes the second wait and adopt.
    func testRefreshLockSerializesProcesses() async throws {
        let site = FakeSite(), store = MemoryStore(), clock = Clock()
        let lock = FileManager.default.temporaryDirectory.appendingPathComponent("refresh-\(UUID()).lock")
        defer { try? FileManager.default.removeItem(at: lock) }
        let app = make(site, store: store, clock: clock, lock: lock), keyboard = make(site, store: store, clock: clock, lock: lock)
        try await signIn(app, site)
        clock.advance(3590)
        site.refreshDelay = 300_000_000

        async let first = app.accessToken()
        async let second = keyboard.accessToken()
        let tokens = try await [first.token, second.token]
        XCTAssertEqual(tokens, ["rssd_at_2", "rssd_at_2"])
        XCTAssertEqual(site.refreshCalls, 1)
        let saved = await app.credentials()
        XCTAssertEqual(saved?.refreshToken, "rssd_rt_2")
    }

    /// The other process takes longer over its answer than this one waits. Going ahead without the
    /// lock would show the service the same refresh token twice, and the sign-in would be over.
    func testWaitingTooLongForAnotherProcessKeepsTheSession() async throws {
        let site = FakeSite(), store = MemoryStore(), clock = Clock(), lock = lockFile(), asked = Gate(), answer = Gate()
        let app = make(site, store: store, clock: clock, lock: lock), keyboard = make(site, store: store, clock: clock, lock: lock, patience: 0.3)
        let saved = try await signIn(app, site)
        clock.advance(3590)
        site.whileAnswering = { refresh in
            guard refresh == 1 else { return }
            await asked.open()
            await answer.wait()
        }
        async let first = app.accessToken()
        await asked.wait()
        await expect("refresh_busy") { _ = try await keyboard.accessToken() }
        await expect("refresh_busy") { _ = try await keyboard.aiStatus() }
        XCTAssertEqual(site.refreshCalls, 1, "one refresh token must not be shown twice")
        let kept = await keyboard.credentials()
        XCTAssertEqual(kept, saved)
        XCTAssertFalse(ServiceError.refreshBusy.isUnauthorized || ServiceError.refreshBusy.endsSession)

        await answer.open()
        let token = try await first.token
        XCTAssertEqual(token, "rssd_at_2")
        // Its turn comes, and the new pair is there.
        let taken = try await keyboard.accessToken().token
        XCTAssertEqual(taken, "rssd_at_2")
        XCTAssertEqual(site.refreshCalls, 1)
    }

    /// The other process has stored its answer but not let go of the lock yet.
    func testTokensStoredDuringTheWaitAreTaken() async throws {
        let site = FakeSite(), store = MemoryStore(), clock = Clock(), lock = lockFile()
        let keyboard = make(site, store: store, clock: clock, lock: lock, patience: 0.5)
        var saved = try await signIn(keyboard, site)
        clock.advance(3590)
        let held = try hold(lock)
        defer { close(held) }
        async let token = keyboard.accessToken().token
        try await Task.sleep(nanoseconds: 200_000_000)
        saved.accessToken = "rssd_at_other"; saved.refreshToken = "rssd_rt_other"; saved.accessExpiresAt = clock.now.addingTimeInterval(3600)
        try store.write(JSONEncoder().encode(saved), key: ServiceAccount.credentialsKey)
        let taken = try await token
        XCTAssertEqual(taken, "rssd_at_other")
        XCTAssertEqual(site.refreshCalls, 0)
    }

    /// What the service says of the account is written only in turn. Written at any other time it
    /// could put tokens back that the other process has just replaced.
    func testTheAccountIsWrittenOnlyInTurn() async throws {
        let site = FakeSite(), store = MemoryStore(), clock = Clock(), lock = lockFile()
        let account = make(site, store: store, clock: clock, lock: lock, patience: 0.2)
        let saved = try await signIn(account, site)
        site.membership = memberJSON
        let held = try hold(lock)
        var known = try await account.refreshAccount()
        XCTAssertEqual(known, saved)
        var stored = await account.credentials()
        XCTAssertEqual(stored, saved)
        close(held)
        known = try await account.refreshAccount()
        XCTAssertEqual(known.membership, member)
        stored = await account.credentials()
        XCTAssertEqual(stored, known)

        // A lock file that cannot be opened is no turn either. Tokens are still traded, because
        // there would be no signed-in use at all otherwise.
        let nowhere = lock.appendingPathComponent("refresh.lock"), other = MemoryStore()
        let unguarded = make(site, store: other, clock: clock, lock: nowhere)
        site.membership = NSNull()
        try await signIn(unguarded, site)
        site.membership = memberJSON
        known = try await unguarded.refreshAccount()
        XCTAssertNil(known.membership)
        clock.advance(3590)
        let token = try await unguarded.accessToken().token
        XCTAssertEqual(token, site.access)
        XCTAssertEqual(site.refreshCalls, 1)
    }

    /// The service gave new tokens and the answer never came. The old refresh token is good until
    /// the new pair is used, so asking again goes on with the sign-in.
    func testALostAnswerIsAskedForAgain() async throws {
        let site = FakeSite(), clock = Clock(), account = make(site, clock: clock)
        let saved = try await signIn(account, site)
        clock.advance(3590)
        site.whileAnswering = { refresh in if refresh == 1 { throw URLError(.networkConnectionLost) } }
        do { _ = try await account.accessToken(); XCTFail("an answer that was lost came") } catch { XCTAssertTrue(error is URLError, "\(error)") }
        let kept = await account.credentials()
        XCTAssertEqual(kept, saved)
        let status = try await account.aiStatus()
        XCTAssertNotNil(status.offer)
        XCTAssertEqual(site.refreshCalls, 2)
        let next = await account.credentials()
        XCTAssertEqual(next?.refreshToken, "rssd_rt_3")
    }

    /// Signed out in the app while the keyboard's new tokens are on their way: they are not stored.
    func testTokensThatComeAfterSigningOutAreDropped() async throws {
        let site = FakeSite(), store = MemoryStore(), clock = Clock(), asked = Gate(), answer = Gate()
        let app = make(site, store: store, clock: clock), keyboard = make(site, store: store, clock: clock)
        try await signIn(app, site)
        clock.advance(3590)
        site.whileAnswering = { _ in await asked.open(); await answer.wait() }
        let refresh = Task { try await keyboard.accessToken().token }
        await asked.wait()
        await app.signOut()
        await answer.open()
        await expect("signed_out") { _ = try await refresh.value }
        let left = await keyboard.credentials()
        XCTAssertNil(left)
    }

    /// Removed from the account on another device. The keyboard is the first to be told, and the app
    /// says why on the account page until there is a new sign-in.
    @MainActor
    func testARemovedDeviceIsToldWhy() async throws {
        let site = FakeSite(), store = MemoryStore()
        let app = make(site, store: store), keyboard = make(site, store: store)
        try await signIn(app, site)
        site.removeDevice()
        do { _ = try await keyboard.aiStatus(); XCTFail("a removed device was served") } catch let error as ServiceError {
            XCTAssertEqual(error, ServiceError(status: 401, code: "account_grant_invalid", message: "account_grant_invalid", reason: "device_removed"))
            XCTAssertTrue(error.isDeviceRemoved)
            XCTAssertEqual(BuiltInAI.message(for: error, chinese: true), "这台设备已从账号里移除，请在 App 里重新登录")
        }
        let model = ServiceAccountModel(account: app, address: "https://svc.test", deviceName: nil, official: "https://svc.test")
        await model.load()
        XCTAssertEqual(model.phase, .signedOut)
        XCTAssertTrue(model.loaded)
        XCTAssertEqual(ServiceText.message(for: try XCTUnwrap(model.error), chinese: true), "这台设备已从账号里移除，请重新登录。")

        await model.signIn { page, _ in
            let state = URLComponents(url: page, resolvingAgainstBaseURL: false)!.queryItems!.first { $0.name == "state" }!.value!
            return site.agree(to: ServiceSignInRequest(address: "https://svc.test", state: state, codeVerifier: "", url: page))
        }
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertNil(model.error)
        var ending = await app.ending()
        XCTAssertNil(ending)

        // Any other end gives no reason. Signing out leaves nothing to explain.
        site.expireAccessToken()
        await model.refresh()
        XCTAssertEqual(model.phase, .signedOut)
        XCTAssertEqual(model.error?.code, "account_grant_invalid")
        XCTAssertEqual(model.error?.isDeviceRemoved, false)
        ending = await app.ending()
        XCTAssertEqual(ending?.code, "account_grant_invalid")
        await model.signOut()
        ending = await app.ending()
        XCTAssertNil(ending)
    }

    // MARK: Time in the background

    /// Stands in for the system that gives time and takes it back.
    private final class FakeSystem: @unchecked Sendable {
        private let lock = NSLock()
        private var asked: [String] = [], expire: (@Sendable () -> Void)?
        /// There is no time to have: the system says so before the work starts.
        var isOutOfTime = false
        /// Runs when the time is given back.
        var onEnd: (@Sendable () -> Void)?
        var log: [String] { lock.withLock { asked } }

        var time: BackgroundTime {
            BackgroundTime { [self] reason, expire in
                lock.withLock { asked.append(reason); self.expire = expire }
                if isOutOfTime { expire() }
                return { [self] in
                    onEnd?()
                    lock.withLock { asked.append("end") }
                }
            }
        }
        func runOut() { lock.withLock { expire }?() }
    }

    /// The process is kept from being suspended from before the refresh is sent until its answer is
    /// stored and the lock is free again.
    func testTokensAreTradedAndStoredInTimeAskedFor() async throws {
        let site = FakeSite(), store = MemoryStore(), clock = Clock(), lock = lockFile(), system = FakeSystem()
        let account = make(site, store: store, clock: clock, lock: lock, time: system.time)
        try await signIn(account, site)
        XCTAssertEqual(system.log, [])
        clock.advance(3590)
        site.whileAnswering = { _ in XCTAssertEqual(system.log, ["Refresh the sign-in"]) }
        system.onEnd = {
            let stored = (try? store.read(ServiceAccount.credentialsKey)).flatMap { try? JSONDecoder().decode(ServiceCredentials.self, from: $0) }
            XCTAssertEqual(stored?.refreshToken, "rssd_rt_2")
            let file = open(lock.path, O_RDWR)
            XCTAssertEqual(flock(file, LOCK_EX | LOCK_NB), 0, "still locked")
            close(file)
        }
        _ = try await account.accessToken()
        XCTAssertEqual(system.log, ["Refresh the sign-in", "end"])
    }

    /// The time runs out before the answer is there: the request is dropped, the lock is let go of
    /// and the sign-in stays for the next try.
    func testRunningOutOfTimeKeepsTheSession() async throws {
        let site = FakeSite(), store = MemoryStore(), clock = Clock(), lock = lockFile(), system = FakeSystem(), asked = Gate()
        let account = make(site, store: store, clock: clock, lock: lock, time: system.time)
        let saved = try await signIn(account, site)
        clock.advance(3590)
        site.whileAnswering = { refresh in
            guard refresh == 1 else { return }
            await asked.open()
            // As `URLSession` reports a request that was called off.
            do { try await Task.sleep(nanoseconds: 60_000_000_000) } catch { throw URLError(.cancelled) }
        }
        let refresh = Task { try await account.accessToken().token }
        await asked.wait()
        system.runOut()
        await expect("refresh_busy") { _ = try await refresh.value }
        XCTAssertEqual(system.log, ["Refresh the sign-in", "end"])
        let kept = await account.credentials()
        XCTAssertEqual(kept, saved)
        close(try hold(lock))
        let token = try await account.accessToken().token
        XCTAssertEqual(token, site.access)
    }

    func testNothingIsAskedWithoutTime() async throws {
        let site = FakeSite(), clock = Clock(), system = FakeSystem()
        let account = make(site, clock: clock, lock: lockFile(), time: system.time)
        let saved = try await signIn(account, site)
        clock.advance(3590)
        system.isOutOfTime = true
        await expect("refresh_busy") { _ = try await account.accessToken() }
        XCTAssertEqual(site.refreshCalls, 0)
        let kept = await account.credentials()
        XCTAssertEqual(kept, saved)
    }

    func testAIStatusFollowsTheService() async throws {
        let site = FakeSite(), account = make(site)
        try await signIn(account, site)
        var status = try await account.aiStatus()
        // The site's model names are not kept: the offer is only where to send requests.
        XCTAssertEqual(status.offer, ServiceAIOffer(baseURL: "https://svc.test/api/ai/v1"))
        XCTAssertEqual(status.allowance, ServiceAIAllowance(limit: 300, remaining: 298))
        XCTAssertFalse(String(describing: status).contains("deep"))

        // A site that no longer lists its models still offers its AI; switched off, it does not,
        // and the session stays.
        site.models = []
        status = try await account.aiStatus()
        XCTAssertNotNil(status.offer)
        site.aiOff = true
        status = try await account.aiStatus()
        XCTAssertNil(status.offer)
        let saved = await account.credentials()
        XCTAssertNotNil(saved)
    }

    func testAIStatusCarriesThePeriodsAndTheModelNotice() async throws {
        let site = FakeSite(), account = make(site)
        try await signIn(account, site)
        site.limit = 100; site.remaining = 0
        site.windows = [["period": "fiveHours", "limit": 100, "remaining": 0, "resetsAt": "2026-12-23T11:02:10.000Z"],
                        ["period": "month", "limit": 3000, "remaining": 2640, "resetsAt": "2027-01-22T06:02:10.000Z"]]
        site.modelNotice = ["model": "某某大模型", "filing": "某地-某某-2026"]
        var status = try await account.aiStatus()
        XCTAssertNotNil(status.offer, "used up for now is not the same as not offered")
        XCTAssertEqual(status.allowance?.windows.map(\.period), [.fiveHours, .month])
        XCTAssertEqual(status.allowance?.remaining, 0)
        XCTAssertEqual(status.model, ServiceAIModelNotice(name: "某某大模型", filing: "某地-某某-2026"))
        let limit = ServiceError(status: 429, code: "ai_five_hour_limit", message: "")
        XCTAssertEqual(status.allowance?.window(for: limit)?.period, .fiveHours)
        XCTAssertNil(status.allowance?.window(for: ServiceError(status: 429, code: "ai_rate_limited", message: "")))

        // Allowed nothing at all: there is no AI for this account, and the numbers stay so the
        // account page can say why.
        site.limit = 0
        site.windows = [["period": "month", "limit": 0, "remaining": 0, "resetsAt": NSNull()] as [String: Any]]
        status = try await account.aiStatus()
        XCTAssertNil(status.offer)
        XCTAssertEqual(status.allowance?.limit, 0)
    }

    /// Taking the agreement back deletes what the service kept, whatever is left of the requests.
    @MainActor
    func testKeptConversationsAreDeletedOnRequest() async throws {
        let site = FakeSite(), account = make(site)
        try await signIn(account, site)
        site.limit = 0; site.remaining = 0
        site.expireAccessToken()
        await expect("account_grant_invalid") { try await account.forgetConversations() }
        XCTAssertEqual(site.forgotten, 0)

        try await signIn(account, site)
        try await account.forgetConversations()
        XCTAssertEqual(site.forgotten, 1)

        let model = ServiceAccountModel(account: account, address: "https://svc.test", deviceName: nil, official: "https://svc.test")
        await model.load()
        let gone = await model.forgetConversations()
        XCTAssertTrue(gone); XCTAssertNil(model.error); XCTAssertEqual(site.forgotten, 2)
        // Not done is not said to be done, and the sign-in stands.
        site.offline = true
        let kept = await model.forgetConversations()
        XCTAssertFalse(kept); XCTAssertEqual(model.error?.code, "network"); XCTAssertEqual(model.phase, .signedIn)
        XCTAssertEqual(site.forgotten, 2)
    }

    /// The choice is the account's: made on one device, it holds on all of them.
    func testTheChoiceToImproveFollowsTheAccount() async throws {
        let site = FakeSite(), clock = Clock(), account = make(site, clock: clock)
        site.improve = true
        let saved = try await signIn(account, site)
        XCTAssertEqual(saved.improvement, true, "on until its owner says no")

        // The service is told which words the user was shown, and deletes what it kept for this.
        try await account.setImprovement(false)
        XCTAssertEqual(site.improveAsked, [.init(agree: false, notice: BuiltInAI.improveNotice)])
        XCTAssertEqual(site.forgotten, 1)
        var stored = await account.credentials()
        XCTAssertEqual(stored?.improvement, false)
        XCTAssertEqual(stored?.refreshToken, saved.refreshToken)

        // Turned on again on another device: the next look shows it.
        site.improve = true
        var known = try await account.refreshAccount()
        XCTAssertEqual(known.improvement, true)
        XCTAssertEqual(site.refreshCalls, 0)

        // A token answer that says nothing of it changes nothing. A site that no longer offers the
        // choice says so by leaving it out where it describes the account.
        site.tokensLeaveImproveOut = true
        clock.advance(3590)
        _ = try await account.accessToken()
        XCTAssertEqual(site.refreshCalls, 1)
        stored = await account.credentials()
        XCTAssertEqual(stored?.improvement, true)
        site.improve = nil
        known = try await account.refreshAccount()
        XCTAssertNil(known.improvement)
        await expect("not_found") { try await account.setImprovement(false) }

        // Another account starts with its own choice.
        site.improve = false; site.tokensLeaveImproveOut = false
        let other = try await signIn(account, site)
        XCTAssertEqual(other.improvement, false)
    }

    /// The page asks how the account is while the user turns the switch: what the service said a
    /// moment before does not turn it back.
    func testAnOlderAnswerDoesNotUndoTheChoice() async throws {
        let site = FakeSite(), account = make(site)
        site.improve = true
        try await signIn(account, site)
        site.membership = memberJSON
        site.whileMeTravels = { _ = try? await account.setImprovement(false) }
        let known = try await account.refreshAccount()
        XCTAssertEqual(site.improveAsked.count, 1)
        XCTAssertEqual(known.improvement, false)
        XCTAssertEqual(known.membership, member, "the rest of the answer counts")
        let stored = await account.credentials()
        XCTAssertEqual(stored, known)
    }

    @MainActor
    func testModelHasTheSwitchToImprove() async throws {
        let site = FakeSite(), account = make(site)
        try await signIn(account, site)
        let model = ServiceAccountModel(account: account, address: "https://svc.test", deviceName: nil, official: "https://svc.test")
        await model.load()
        XCTAssertEqual(model.privacyPage?.absoluteString, "https://svc.test/privacy/")
        // An older service: there is no switch.
        XCTAssertNil(model.improvement)
        site.improve = true
        await model.refresh()
        XCTAssertEqual(model.improvement, true)

        // Deleting what was kept is not the same as saying no.
        var done = await model.forgetConversations()
        XCTAssertTrue(done); XCTAssertEqual(site.forgotten, 1)
        XCTAssertEqual(model.improvement, true); XCTAssertEqual(site.improveAsked, [])

        // The choice is about what was kept as well, so it can be made while there is no AI to ask.
        site.aiOff = true
        await model.refresh()
        XCTAssertNil(model.ai); XCTAssertEqual(model.improvement, true)
        done = await model.setImprovement(false)
        XCTAssertTrue(done); XCTAssertNil(model.error); XCTAssertEqual(model.improvement, false)
        XCTAssertEqual(site.forgotten, 2)

        // Not reached: nothing changes, the reason is there, and the sign-in stands.
        site.offline = true
        done = await model.setImprovement(true)
        XCTAssertFalse(done); XCTAssertEqual(model.error?.code, "network")
        XCTAssertEqual(model.improvement, false); XCTAssertEqual(model.phase, .signedIn)
        XCTAssertEqual(site.improveAsked.count, 1)
    }

    /// The service took the choice and its answer was lost: what is shown is what it holds to.
    @MainActor
    func testALostAnswerDoesNotHideWhatTheServiceTook() async throws {
        let site = FakeSite(), account = make(site)
        site.improve = true
        try await signIn(account, site)
        let model = ServiceAccountModel(account: account, address: "https://svc.test", deviceName: nil, official: "https://svc.test")
        await model.load()
        site.losesImproveAnswer = true
        let done = await model.setImprovement(false)
        XCTAssertFalse(done); XCTAssertNotNil(model.error)
        for _ in 0..<300 where model.improvement != false { try await Task.sleep(nanoseconds: 10_000_000) }
        XCTAssertEqual(model.improvement, false)
    }

    func testAskingTheAIReplacesATokenOnce() async throws {
        let site = FakeSite(), account = make(site)
        try await signIn(account, site)
        let make: @Sendable (String) throws -> URLRequest = { token in
            let provider = BuiltInAI.provider(for: ServiceAIOffer(baseURL: "https://svc.test/api/ai/v1"), name: "犀术AI")
            return try AIRequest.make(provider: provider, key: token, source: "你好", instruction: "", consent: provider.consentIdentity)
        }
        FakeAI.plan([FakeAI.refusal(401, "account_token_invalid"), FakeAI.good])
        let answer = try await account.askAI(using: FakeAI.client, request: make) { _, _ in }
        XCTAssertEqual(answer, "好的")
        XCTAssertEqual(FakeAI.askedWith, ["rssd_at_1", "rssd_at_2"])
        XCTAssertEqual(site.refreshCalls, 1)

        // Out of requests: said once, with the reason, and the sign-in stays.
        FakeAI.plan([FakeAI.refusal(429, "ai_monthly_limit"), FakeAI.good])
        await expect("ai_monthly_limit") { _ = try await account.askAI(using: FakeAI.client, request: make) { _, _ in } }
        XCTAssertEqual(FakeAI.askedWith, ["rssd_at_2"])
        site.windows = [["period": "month", "limit": 300, "remaining": 0, "resetsAt": "2100-01-22T12:00:00.000Z"] as [String: Any]]
        let words = await account.explain(ServiceError(status: 429, code: "ai_monthly_limit", message: ""), chinese: true)
        XCTAssertTrue(words.hasPrefix("犀术AI 30 天内的次数已用完，2100年1月22日"), words)
        var saved = await account.credentials()
        XCTAssertNotNil(saved)

        // The service has ended the sign-in: nothing more is asked, and the session is cleared.
        site.deleteOnSite()
        FakeAI.plan([FakeAI.refusal(401, "account_token_invalid"), FakeAI.good])
        await expect("account_grant_invalid") { _ = try await account.askAI(using: FakeAI.client, request: make) { _, _ in } }
        saved = await account.credentials()
        XCTAssertNil(saved)
        FakeAI.plan([FakeAI.good])
        await expect("signed_out") { _ = try await account.askAI(using: FakeAI.client, request: make) { _, _ in } }
        XCTAssertEqual(FakeAI.askedWith, [])
    }

    func testBuiltInProviderFollowsTheService() throws {
        let own = ProviderConfiguration(name: "Mine", baseURL: "https://api.example.com/v1", model: "m")
        var providers = [ProviderConfiguration](), selected: UUID?
        let offer = ServiceAIOffer(baseURL: "https://svc.test/api/ai/v1")

        // First appearance: added, and selected only because nothing else was. Its model is
        // the fixed name the service maps to its own choice.
        XCTAssertTrue(BuiltInAI.sync(offer: offer, name: "Built-in", providers: &providers, selected: &selected))
        XCTAssertEqual(providers.map(\.id), [BuiltInAI.providerID])
        XCTAssertEqual(providers[0].model, BuiltInAI.model)
        XCTAssertEqual(selected, BuiltInAI.providerID)
        XCTAssertFalse(BuiltInAI.sync(offer: offer, name: "Built-in", providers: &providers, selected: &selected))
        // Signing in was the agreement to it. Before text goes to a provider of the user's own, they are asked.
        XCTAssertFalse(providers[0].needsConsent)
        XCTAssertTrue(own.needsConsent)

        // An entry saved by an older build with a real model name is rewritten.
        providers[0].model = "some-real-model"
        XCTAssertTrue(BuiltInAI.sync(offer: offer, name: "Built-in", providers: &providers, selected: &selected))
        XCTAssertEqual(providers[0].model, BuiltInAI.model)

        // A different address replaces the old one; the user's own provider is untouched.
        providers.insert(own, at: 0)
        XCTAssertTrue(BuiltInAI.sync(offer: .init(baseURL: "https://other.test/api/ai/v1"), name: "Built-in", providers: &providers, selected: &selected))
        XCTAssertEqual(providers.map(\.baseURL), [own.baseURL, "https://other.test/api/ai/v1"])

        // Signed out or no longer offered: removed, selection falls back to the user's own.
        XCTAssertTrue(BuiltInAI.sync(offer: nil, name: "Built-in", providers: &providers, selected: &selected))
        XCTAssertEqual(providers, [own])
        XCTAssertEqual(selected, own.id)
        XCTAssertFalse(BuiltInAI.sync(offer: nil, name: "Built-in", providers: &providers, selected: &selected))

        // Present but not selected when the user already uses their own provider.
        XCTAssertTrue(BuiltInAI.sync(offer: offer, name: "Built-in", providers: &providers, selected: &selected))
        XCTAssertEqual(selected, own.id)
    }

    func testSignOutRevokesAndClearsEvenOffline() async throws {
        let site = FakeSite(), account = make(site)
        try await signIn(account, site)
        await account.signOut()
        XCTAssertEqual(site.revoked, ["rssd_rt_1"])
        var saved = await account.credentials()
        XCTAssertNil(saved)

        try await signIn(account, site)
        site.offline = true
        await account.signOut()
        saved = await account.credentials()
        XCTAssertNil(saved)
    }

    func testTheMembershipFollowsTheService() async throws {
        let site = FakeSite(), clock = Clock(), account = make(site, clock: clock)
        await expect("signed_out") { try await account.refreshAccount() }

        site.membership = memberJSON
        let saved = try await signIn(account, site)
        XCTAssertEqual(saved.membership, member)

        // Asking again changes nothing and trades no tokens.
        var known = try await account.refreshAccount()
        XCTAssertEqual(known, saved)
        XCTAssertEqual(site.meCalls, 1)

        // The owner takes the end away, then ends the membership. Each shows at the next look,
        // and the tokens stay as they were.
        site.membership = ["plan": "member", "until": NSNull(), "entitlements": ["ai"]] as [String: Any]
        known = try await account.refreshAccount()
        XCTAssertEqual(known.membership, ServiceMembership(plan: "member", until: nil, entitlements: ["ai"]))
        site.membership = NSNull()
        known = try await account.refreshAccount()
        XCTAssertNil(known.membership)
        XCTAssertEqual(known.accessToken, saved.accessToken)
        XCTAssertEqual(known.refreshToken, saved.refreshToken)
        XCTAssertEqual(known.accessExpiresAt, saved.accessExpiresAt)
        var stored = await account.credentials()
        XCTAssertEqual(stored, known)
        XCTAssertEqual(site.refreshCalls, 0)

        // A refresh's answer carries it too.
        site.membership = memberJSON
        clock.advance(3590)
        known = try await account.refreshAccount()
        XCTAssertEqual(site.refreshCalls, 1)
        XCTAssertEqual(known.membership, member)
        XCTAssertEqual(known.accessToken, site.access)
        stored = await account.credentials()
        XCTAssertEqual(stored, known)
    }

    func testAnAddressAddedOnTheSiteShowsAtTheNextLook() async throws {
        let site = FakeSite(), account = make(site)
        site.passwordless = true
        let saved = try await signIn(account, site)
        XCTAssertFalse(saved.hasPassword)
        // On the site's page the account's owner adds an address and a password.
        site.passwordless = false
        let known = try await account.refreshAccount()
        XCTAssertEqual(known.email, "reader@example.test")
        XCTAssertTrue(known.hasPassword)
        XCTAssertEqual(known.refreshToken, saved.refreshToken)
    }

    func testASiteWithoutTheRouteKeepsWhatTheTokensSaid() async throws {
        let site = FakeSite(), account = make(site)
        site.membership = memberJSON
        let saved = try await signIn(account, site)

        // The site's proxy does not pass the route on; the answer has another shape; the
        // service is in trouble. None is an error, and what is known stays.
        site.membership = NSNull()
        site.withoutMe = true
        var known = try await account.refreshAccount()
        XCTAssertEqual(known, saved)
        site.withoutMe = false
        site.meAnswer = ["account": ["email": NSNull()]]
        known = try await account.refreshAccount()
        XCTAssertEqual(known, saved)
        site.meAnswer = nil
        site.failing = 503
        known = try await account.refreshAccount()
        XCTAssertEqual(known, saved)
        site.failing = nil
        XCTAssertEqual(site.meCalls, 2) // a failing service does not get as far as the route

        // No network is reported, and nothing changes.
        site.offline = true
        do { try await account.refreshAccount(); XCTFail("answered while offline") } catch { XCTAssertTrue(error is URLError, "\(error)") }
        site.offline = false
        let kept = await account.credentials()
        XCTAssertEqual(kept, saved)

        // A sign-in the service has ended is an error, and the session goes.
        site.expireAccessToken()
        await expect("account_grant_invalid") { try await account.refreshAccount() }
        let gone = await account.credentials()
        XCTAssertNil(gone)
    }

    /// The keyboard trades tokens while the app is asking about the account. What the app
    /// then stores must carry the keyboard's tokens, not the ones it started with.
    func testAnAccountRefreshKeepsTokensTradedMeanwhile() async throws {
        let site = FakeSite(), store = MemoryStore(), clock = Clock()
        let lock = FileManager.default.temporaryDirectory.appendingPathComponent("refresh-\(UUID()).lock")
        defer { try? FileManager.default.removeItem(at: lock) }
        let app = make(site, store: store, clock: clock, lock: lock), keyboard = make(site, store: store, clock: clock, lock: lock)
        let first = try await signIn(app, site)
        site.beforeMe = {
            site.beforeMe = nil // the app asks once more with the new token
            do { try await keyboard.checkSession() } catch { XCTFail("\(error)") }
            // Granted after the keyboard's refresh, so only `me` can tell the app.
            site.membership = memberJSON
        }
        let known = try await app.refreshAccount()
        XCTAssertEqual(known.membership, member)
        XCTAssertNotEqual(known.refreshToken, first.refreshToken)
        XCTAssertEqual(known.refreshToken, site.refresh)
        XCTAssertEqual(known.accessToken, site.access)
        let stored = await keyboard.credentials()
        XCTAssertEqual(stored, known)
        XCTAssertEqual(site.refreshCalls, 1)
    }

    func testDeletingTheAccountNeedsThePasswordAndEndsTheSession() async throws {
        let site = FakeSite(), clock = Clock(), account = make(site, clock: clock)
        await expect("signed_out") { try await account.deleteAccount(password: site.password) }

        try await signIn(account, site)
        // A wrong password, or no network, leaves the account and this sign-in as they were.
        await expect("account_wrong_password") { try await account.deleteAccount(password: "wrong") }
        site.offline = true
        do { try await account.deleteAccount(password: site.password); XCTFail("deleted while offline") } catch {}
        site.offline = false
        var stored = await account.credentials()
        XCTAssertNotNil(stored)
        XCTAssertFalse(site.deleted)

        // An access token about to expire is refreshed first.
        clock.advance(3590)
        try await account.deleteAccount(password: site.password)
        XCTAssertTrue(site.deleted)
        XCTAssertEqual(site.refreshCalls, 1)
        stored = await account.credentials()
        XCTAssertNil(stored)
        XCTAssertTrue(site.revoked.isEmpty) // nothing left to revoke
    }

    /// The setting 服务器地址: whoever is signed in leaves the old service first, and nothing
    /// changes for an address that cannot be used.
    @MainActor
    func testChangingTheServerSignsOutFirst() async throws {
        let site = FakeSite(), account = make(site)
        try await signIn(account, site)
        var saved: [String?] = [], leaves = 0
        let model = ServiceAccountModel(account: account, address: "https://svc.test", deviceName: nil, official: "https://svc.test", saveAddress: { saved.append($0) })
        model.onLeave = { leaves += 1 }
        await model.load()
        XCTAssertTrue(model.isOfficial)

        for bad in ["http://svc.example", "https://svc.example/path", "ftp://svc.example"] {
            let changed = await model.useServer(bad)
            XCTAssertFalse(changed, bad)
            XCTAssertEqual(model.error?.code, "invalid_address", bad)
        }
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertEqual(model.address, "https://svc.test")
        XCTAssertTrue(saved.isEmpty)
        XCTAssertEqual(leaves, 0)

        // The same service, however it is written, changes nothing.
        var changed = await model.useServer(" HTTPS://SVC.TEST/ ")
        XCTAssertTrue(changed)
        XCTAssertNil(model.error)
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertTrue(saved.isEmpty)

        // Plain HTTP to another machine is what the Apple systems turn away: said, and nothing changes.
        for needsHTTPS in ["http://192.168.1.20:8080/", "http://nas.local"] {
            changed = await model.useServer(needsHTTPS)
            XCTAssertFalse(changed, needsHTTPS)
            XCTAssertEqual(model.error?.code, "address_needs_https", needsHTTPS)
            XCTAssertEqual(ServiceText.message(for: try XCTUnwrap(model.error), chinese: true), ServiceText.serverNeedsHTTPS(chinese: true))
        }
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertTrue(saved.isEmpty)
        // A line end counts as space, alone or around an address.
        changed = await model.useServer("\r\n https://svc.test \r\n")
        XCTAssertTrue(changed)
        XCTAssertNil(model.error)
        XCTAssertTrue(saved.isEmpty)

        changed = await model.useServer("https://nas.example:8443/")
        XCTAssertTrue(changed)
        XCTAssertEqual(model.phase, .signedOut)
        XCTAssertEqual(model.address, "https://nas.example:8443")
        XCTAssertFalse(model.isOfficial)
        XCTAssertEqual(saved, ["https://nas.example:8443"])
        XCTAssertEqual(leaves, 1)
        XCTAssertEqual(site.revoked.count, 1) // told at the service it was signed in at
        var stored = await account.credentials()
        XCTAssertNil(stored)

        // On a server of the user's own nobody is called a member, whatever it answers.
        site.membership = memberJSON
        site.improve = true
        await model.signIn { page, _ in
            XCTAssertTrue(page.absoluteString.hasPrefix("https://nas.example:8443/account/authorize/?"))
            return site.agree(to: ServiceSignInRequest(address: "https://nas.example:8443", state: "", codeVerifier: "", url: page))
        }
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertEqual(model.credentials?.address, "https://nas.example:8443")
        XCTAssertNotNil(model.credentials?.membership)
        XCTAssertNil(model.membership)
        XCTAssertFalse(model.isOfficial)
        // Nor is there 犀术AI, or a choice about it, though this server would answer both.
        await model.refresh()
        XCTAssertNil(model.error)
        XCTAssertNil(model.ai)
        XCTAssertNil(model.aiAllowance)
        XCTAssertNil(model.aiModel)
        XCTAssertNotNil(model.credentials?.improvement)
        XCTAssertNil(model.improvement)

        // An empty field is the official service again.
        changed = await model.useServer("  ")
        XCTAssertTrue(changed)
        XCTAssertEqual(model.phase, .signedOut)
        XCTAssertEqual(model.address, "https://svc.test")
        XCTAssertTrue(model.isOfficial)
        XCTAssertEqual(saved, ["https://nas.example:8443", nil])
        XCTAssertEqual(leaves, 2)
        XCTAssertEqual(site.revoked.count, 2)
        stored = await account.credentials()
        XCTAssertNil(stored)
    }

    /// A sign-in the screen has not shown yet is ended as well, and one that cannot be seen
    /// (a locked device) keeps the address as it is.
    @MainActor
    func testChangingTheServerLeavesNoSignInBehind() async throws {
        let site = FakeSite(), store = MemoryStore(), account = make(site, store: store)
        try await signIn(account, site)
        var saved: [String?] = [], leaves = 0
        let model = ServiceAccountModel(account: account, address: "https://svc.test", deviceName: nil, official: "https://svc.test", saveAddress: { saved.append($0) })
        model.onLeave = { leaves += 1 }

        store.isClosed = true
        var changed = await model.useServer("https://own.example")
        XCTAssertFalse(changed)
        XCTAssertEqual(model.error?.code, "store_locked")
        XCTAssertEqual(model.address, "https://svc.test")
        XCTAssertTrue(saved.isEmpty)

        // Not loaded: the model still says signed out, and the sign-in is there.
        store.isClosed = false
        XCTAssertEqual(model.phase, .signedOut)
        changed = await model.useServer("https://own.example")
        XCTAssertTrue(changed)
        XCTAssertNil(model.error)
        XCTAssertEqual(saved, ["https://own.example"])
        XCTAssertEqual(leaves, 1)
        XCTAssertEqual(site.revoked.count, 1)
        let stored = await account.credentials()
        XCTAssertNil(stored)
    }

    func testAnAddressSetInTheAppIsNeverTheOfficialService() {
        let suite = "service-address-\(UUID().uuidString)"
        let defaults = UserDefaults(suiteName: suite)!
        defer { defaults.removePersistentDomain(forName: suite) }
        XCTAssertEqual(ServiceFeature.address(defaults: defaults), "https://xsime.com")
        ServiceFeature.setAddress("https://own.example", defaults: defaults)
        XCTAssertEqual(ServiceFeature.address(defaults: defaults), "https://own.example")
        // Only a practice service named in the launch arguments plays the official one.
        XCTAssertEqual(ServiceFeature.official(defaults: defaults), "https://xsime.com")
        ServiceFeature.setAddress("https://xsime.com", defaults: defaults)
        XCTAssertNil(defaults.object(forKey: ServiceFeature.addressKey))
        ServiceFeature.setAddress("https://own.example", defaults: defaults)
        ServiceFeature.setAddress(nil, defaults: defaults)
        XCTAssertNil(defaults.object(forKey: ServiceFeature.addressKey))
    }

    func testTheServerTextsNameTheServer() {
        for chinese in [true, false] {
            XCTAssertEqual(ServiceText.signedOutNote(chinese: chinese, address: "https://xsime.com/"), ServiceText.signedOutNote(chinese: chinese))
            let own = ServiceText.signedOutNote(chinese: chinese, address: "http://192.168.1.20:8080")
            XCTAssertTrue(own.contains("192.168.1.20:8080"))
            // Nothing of the official service is promised for another server.
            for word in ["xsime.com", "阿里云", "Alibaba", "犀术AI", "XSIME AI", "会员", "member"] { XCTAssertFalse(own.contains(word), word) }
            XCTAssertFalse(ServiceText.ownServerPitch(chinese: chinese).contains(chinese ? "犀术AI" : "XSIME AI"))
            XCTAssertEqual(ServiceText.serverValue("xsime.com", chinese: chinese), chinese ? "官方服务" : "Official service")
            XCTAssertEqual(ServiceText.serverValue("https://ime.example.org:8443", chinese: chinese), "ime.example.org:8443")
            XCTAssertTrue(ServiceText.serverInvalid(chinese: chinese).contains("https://"))
            // Neither promises plain HTTP: where it may go differs by platform.
            XCTAssertFalse(ServiceText.serverInvalid(chinese: chinese).contains("http://"))
            XCTAssertTrue(ServiceText.serverNeedsHTTPS(chinese: chinese).contains("https://"))
        }
    }

    @MainActor
    func testModelDeletesTheAccount() async throws {
        let site = FakeSite(), account = make(site)
        try await signIn(account, site)
        let model = ServiceAccountModel(account: account, address: "https://svc.test", deviceName: nil, official: "https://svc.test")
        await model.load()
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertNotNil(model.ai)
        var leaves = 0
        model.onLeave = { leaves += 1 }

        var gone = await model.deleteAccount(password: "")
        XCTAssertFalse(gone)
        gone = await model.deleteAccount(password: "wrong")
        XCTAssertFalse(gone)
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertEqual(model.error?.code, "account_wrong_password")
        XCTAssertFalse(ServiceText.message(for: try XCTUnwrap(model.error), chinese: true).contains("account_wrong_password"))
        model.clearError()
        XCTAssertNil(model.error)
        XCTAssertEqual(leaves, 0)

        gone = await model.deleteAccount(password: site.password)
        XCTAssertTrue(gone)
        XCTAssertEqual(leaves, 1)
        XCTAssertEqual(model.phase, .signedOut)
        XCTAssertTrue(model.accountDeleted)
        XCTAssertNil(model.credentials)
        XCTAssertNil(model.ai) // the built-in AI entry goes with it
        XCTAssertTrue(model.aiChecked)
        XCTAssertNil(model.error)

        // Signing in again (a new account) clears the notice.
        await model.signIn { page, _ in
            let state = URLComponents(url: page, resolvingAgainstBaseURL: false)!.queryItems!.first { $0.name == "state" }!.value!
            return site.agree(to: ServiceSignInRequest(address: "https://svc.test", state: state, codeVerifier: "", url: page))
        }
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertFalse(model.accountDeleted)
    }

    /// An account made with a platform has no address and no password. It signs in like any
    /// other, is named by its platform, and is deleted on the site's page.
    @MainActor
    func testAnAccountWithoutAPasswordIsDeletedOnTheSite() async throws {
        let site = FakeSite(), store = MemoryStore(), account = make(site, store: store)
        site.passwordless = true
        let saved = try await signIn(account, site)
        XCTAssertEqual(saved.email, "")
        XCTAssertFalse(saved.hasPassword)
        XCTAssertEqual(saved.displayName, "LINUX DO · neo")
        let reread = await make(site, store: store).credentials()
        XCTAssertEqual(reread?.identities, [ServiceIdentity(platform: "linuxdo", label: "neo")])

        let model = ServiceAccountModel(account: account, address: "https://svc.test", deviceName: nil, official: "https://svc.test")
        await model.load()
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertNotNil(model.ai)

        var leaves = 0
        model.onLeave = { leaves += 1 }

        // The service refuses a client's deletion of such an account; the session stays.
        var gone = await model.deleteAccount(password: "anything")
        XCTAssertFalse(gone)
        XCTAssertEqual(model.error?.code, "account_reauth_required")
        XCTAssertEqual(model.phase, .signedIn)
        model.clearError()

        // Saying it is deleted while it is not changes nothing but the tokens.
        gone = await model.confirmDeletedOnSite()
        XCTAssertFalse(gone)
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertNil(model.error)
        XCTAssertFalse(model.accountDeleted)
        XCTAssertEqual(model.credentials?.accessToken, site.access)

        // Trouble reaching the service is not a deletion.
        site.offline = true
        gone = await model.confirmDeletedOnSite()
        XCTAssertFalse(gone)
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertEqual(model.error?.code, "network")
        site.offline = false
        XCTAssertEqual(leaves, 0)

        site.deleteOnSite()
        gone = await model.confirmDeletedOnSite()
        XCTAssertTrue(gone)
        XCTAssertEqual(leaves, 1)
        XCTAssertEqual(model.phase, .signedOut)
        XCTAssertTrue(model.accountDeleted)
        XCTAssertNil(model.credentials)
        XCTAssertNil(model.ai)
        XCTAssertNil(model.error)
        let left = await account.credentials()
        XCTAssertNil(left)
    }

    /// A session stored before platforms existed has no list of them and still reads.
    func testAStoredSessionWithoutIdentitiesStillReads() throws {
        let old = #"{"address":"https://svc.test","email":"reader@example.test","accessToken":"a","accessExpiresAt":0,"refreshToken":"r"}"#
        let read = try JSONDecoder().decode(ServiceCredentials.self, from: Data(old.utf8))
        XCTAssertNil(read.identities)
        XCTAssertNil(read.membership)
        XCTAssertNil(read.improvement)
        XCTAssertTrue(read.hasPassword)
        XCTAssertEqual(read.displayName, "reader@example.test")
        // A membership and the choice survive being stored.
        var granted = read
        granted.membership = member
        granted.improvement = true
        XCTAssertEqual(try JSONDecoder().decode(ServiceCredentials.self, from: JSONEncoder().encode(granted)), granted)
    }

    @MainActor
    func testModelShowsAMembershipWhileItLasts() async throws {
        let site = FakeSite(), clock = Clock(), account = make(site, clock: clock)
        try await signIn(account, site)
        let model = ServiceAccountModel(account: account, address: "https://svc.test", deviceName: nil, official: "https://svc.test", now: { clock.now })
        await model.load()
        XCTAssertNil(model.error)
        XCTAssertNil(model.membership)

        // Granted while the screen is open: the next look shows it.
        site.membership = memberJSON
        await model.refresh()
        XCTAssertNil(model.error)
        XCTAssertEqual(model.membership, member)
        XCTAssertNotNil(model.aiAllowance)

        // The app opened again finds it in the stored session, before any answer.
        site.offline = true
        let again = ServiceAccountModel(account: account, address: "https://svc.test", deviceName: nil, official: "https://svc.test", now: { clock.now })
        await again.load()
        XCTAssertEqual(again.membership, member)
        site.offline = false

        // Past its end it is an ordinary account, whether or not the service was asked since.
        clock.advance(memberUntil.timeIntervalSince(clock.now))
        XCTAssertNil(model.membership)
        XCTAssertEqual(model.credentials?.membership, member)
    }

    /// A site that knows nothing of memberships and does not serve `me` is as it was before.
    @MainActor
    func testModelAtASiteWithoutMemberships() async throws {
        let site = FakeSite(), account = make(site)
        site.withoutMe = true
        try await signIn(account, site)
        let model = ServiceAccountModel(account: account, address: "https://svc.test", deviceName: nil, official: "https://svc.test")
        await model.load()
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertNil(model.error)
        XCTAssertNil(model.membership)
        XCTAssertEqual(model.aiAllowance, ServiceAIAllowance(limit: 300, remaining: 298))
        XCTAssertEqual(site.meCalls, 1)
    }

    /// The watch can start the app while the phone is locked: the session is still there, only
    /// out of reach, so nothing may be taken away.
    @MainActor
    func testALockedDeviceIsNotSignedOut() async throws {
        let site = FakeSite(), store = MemoryStore(), clock = Clock(), account = make(site, store: store, clock: clock)
        try await signIn(account, site)
        let model = ServiceAccountModel(account: account, address: "https://svc.test", deviceName: nil, official: "https://svc.test", now: { clock.now })
        store.isClosed = true
        await model.load()
        XCTAssertFalse(model.loaded)
        XCTAssertFalse(model.aiChecked, "nothing was learned, so the provider list stays as it is")

        store.isClosed = false
        await model.load()
        XCTAssertTrue(model.loaded)
        XCTAssertEqual(model.phase, .signedIn)
        let asked = site.meCalls
        store.isClosed = true
        await model.refresh()
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertNotNil(model.ai)
        store.isClosed = false

        // Coming back into view asks again only after a while.
        await model.refresh(ifOlderThan: 600)
        XCTAssertEqual(site.meCalls, asked)
        clock.advance(601)
        await model.refresh(ifOlderThan: 600)
        XCTAssertEqual(site.meCalls, asked + 1)
        XCTAssertNil(model.error)
    }

    /// Asking the service again does not hold up the user, and an answer that comes after a
    /// sign-out does not bring the account back.
    @MainActor
    func testAnAnswerAfterSigningOutIsDropped() async throws {
        let site = FakeSite(), account = make(site)
        try await signIn(account, site)
        let model = ServiceAccountModel(account: account, address: "https://svc.test", deviceName: nil, official: "https://svc.test")
        await model.load()
        XCTAssertNotNil(model.ai)
        let asked = expectation(description: "asked"), answer = Gate()
        site.beforeMe = { asked.fulfill(); await answer.wait() }
        let refresh = Task { await model.refresh() }
        await fulfillment(of: [asked], timeout: 5)
        XCTAssertFalse(model.busy)
        await model.signOut()
        XCTAssertEqual(model.phase, .signedOut)
        site.beforeMe = nil
        await answer.open()
        await refresh.value
        XCTAssertEqual(model.phase, .signedOut)
        XCTAssertNil(model.credentials)
        XCTAssertNil(model.ai)
        XCTAssertNil(model.error, "signing out is not a failure to report")
    }

    /// A sign-out that could not be done now must not look done: the keyboard would go on using
    /// a sign-in that no page shows any more.
    @MainActor
    func testASignOutInTheMiddleOfSomethingElseIsNotShownAsDone() async throws {
        let site = FakeSite(), account = make(site)
        try await signIn(account, site)
        let model = ServiceAccountModel(account: account, address: "https://svc.test", deviceName: nil, official: "https://svc.test")
        var left = 0
        model.onLeave = { left += 1 }
        await model.load()
        let asked = expectation(description: "asked"), answer = Gate()
        site.whileAnswering = { _ in asked.fulfill(); await answer.wait() }
        let other = Task { await model.confirmDeletedOnSite() }
        await fulfillment(of: [asked], timeout: 5)
        XCTAssertTrue(model.busy)
        await model.signOut()
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertEqual(left, 0)
        site.whileAnswering = nil
        await answer.open()
        _ = await other.value
        await model.signOut()
        XCTAssertEqual(model.phase, .signedOut)
        XCTAssertEqual(left, 1)
        let stored = await account.credentials()
        XCTAssertNil(stored)
    }

    /// The page that asked was closed before the answer came. That says nothing about the service.
    @MainActor
    func testARefreshThatIsCalledOffIsNoFailure() async throws {
        let site = FakeSite(), account = make(site)
        try await signIn(account, site)
        let model = ServiceAccountModel(account: account, address: "https://svc.test", deviceName: nil, official: "https://svc.test")
        await model.load()
        site.meDelay = 60_000_000_000
        let page = Task { await model.refresh() }
        try await Task.sleep(nanoseconds: 50_000_000)
        page.cancel()
        await page.value
        XCTAssertNil(model.error)
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertNotNil(model.ai)

        // It can be asked again at once, and one that does fail says so.
        site.meDelay = 0
        site.membership = memberJSON
        await model.refresh()
        XCTAssertNotNil(model.membership)
        site.offline = true
        await model.refresh()
        XCTAssertEqual(model.error?.code, "network")
    }

    /// An old question that is still waiting for its answer does not keep a new sign-in from
    /// being asked about, and its answer changes nothing when it comes.
    @MainActor
    func testANewSignInIsAskedAboutBeforeAnOldAnswerComes() async throws {
        let site = FakeSite(), account = make(site)
        try await signIn(account, site)
        let model = ServiceAccountModel(account: account, address: "https://svc.test", deviceName: nil, official: "https://svc.test")
        await model.load()
        let asked = expectation(description: "asked"), answer = Gate()
        site.beforeMe = { asked.fulfill(); await answer.wait() }
        let old = Task { await model.refresh() }
        await fulfillment(of: [asked], timeout: 5)
        await model.signOut()
        site.beforeMe = nil
        await model.signIn { page, _ in
            let state = URLComponents(url: page, resolvingAgainstBaseURL: false)!.queryItems!.first { $0.name == "state" }!.value!
            return site.agree(to: ServiceSignInRequest(address: "https://svc.test", state: state, codeVerifier: "", url: page))
        }
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertNotNil(model.ai)
        await answer.open()
        await old.value
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertNotNil(model.ai)
        XCTAssertNil(model.error)
    }

    /// Only a missing network sends the user to look for one. The system's own words, which are
    /// often in another language, are not shown.
    @MainActor
    func testTroubleOnTheDeviceIsNotCalledTheNetwork() async throws {
        let site = FakeSite(), store = MemoryStore()
        let model = ServiceAccountModel(account: make(site, store: store), address: "https://svc.test", deviceName: nil, official: "https://svc.test")
        await model.load()
        func signIn() async {
            await model.signIn { page, _ in
                let state = URLComponents(url: page, resolvingAgainstBaseURL: false)!.queryItems!.first { $0.name == "state" }!.value!
                return site.agree(to: ServiceSignInRequest(address: "https://svc.test", state: state, codeVerifier: "", url: page))
            }
        }

        store.writingFails = -34018
        await signIn()
        XCTAssertEqual(model.phase, .signedOut)
        XCTAssertEqual(ServiceText.message(for: try XCTUnwrap(model.error), chinese: true), "操作失败（NSOSStatusErrorDomain -34018）。")

        store.writingFails = nil
        site.offline = true
        await signIn()
        XCTAssertEqual(ServiceText.message(for: try XCTUnwrap(model.error), chinese: true), "无法连接服务，请检查网络后再试。")
        XCTAssertEqual(ServiceText.message(for: try XCTUnwrap(model.error), chinese: false), "Could not reach the service. Check the network and try again.")

        site.offline = false
        await signIn()
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertNil(model.error)
    }

    @MainActor
    func testModelSignsInThroughTheBrowser() async throws {
        let site = FakeSite(), account = make(site)
        let model = ServiceAccountModel(account: account, address: "https://svc.test", deviceName: "Test Mac", official: "https://svc.test")
        await model.load()
        XCTAssertEqual(model.phase, .signedOut)
        XCTAssertTrue(model.aiChecked)
        XCTAssertEqual(model.accountPage?.absoluteString, "https://svc.test/account/")

        // Closing the page is not an error, and nothing is stored.
        await model.signIn { page, scheme in
            XCTAssertEqual(URLComponents(url: page, resolvingAgainstBaseURL: false)?.path, "/account/authorize/")
            XCTAssertEqual(scheme, "xsime")
            XCTAssertEqual(model.phase, .signingIn)
            throw ServiceError.signInCancelled
        }
        XCTAssertEqual(model.phase, .signedOut)
        XCTAssertNil(model.error)

        // An answer for another request is reported and nothing is stored.
        await model.signIn { _, _ in URL(string: "xsime://sign-in?code=c&state=forged")! }
        XCTAssertEqual(model.phase, .signedOut)
        XCTAssertEqual(model.error, .signInMismatch)

        await model.signIn { page, _ in
            let state = URLComponents(url: page, resolvingAgainstBaseURL: false)!.queryItems!.first { $0.name == "state" }!.value!
            let request = ServiceSignInRequest(address: "https://svc.test", state: state, codeVerifier: "", url: page)
            return site.agree(to: request)
        }
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertNil(model.error)
        XCTAssertEqual(model.credentials?.email, "reader@example.test")
        XCTAssertEqual(model.ai, ServiceAIOffer(baseURL: "https://svc.test/api/ai/v1"))
        XCTAssertEqual(model.aiAllowance?.remaining, 298)
        XCTAssertNil(model.aiModel)
        site.modelNotice = ["model": "某某大模型", "filing": "某地-某某-2026"]
        await model.refresh()
        XCTAssertEqual(model.aiModel?.filing, "某地-某某-2026")

        // A second model (the app opened again) finds the session.
        let again = ServiceAccountModel(account: account, address: "https://svc.test", deviceName: nil, official: "https://svc.test")
        await again.load()
        XCTAssertEqual(again.phase, .signedIn)
        XCTAssertEqual(again.credentials?.email, "reader@example.test")

        // While the service cannot be reached, what was known stays and the user stays signed in.
        site.offline = true
        await model.refresh()
        XCTAssertEqual(model.phase, .signedIn)
        XCTAssertEqual(model.error?.code, "network")
        XCTAssertNotNil(model.ai)
        site.offline = false

        // The sign-in ended at the service: the screen goes back to signed out. That is not the
        // user giving the account up, which only signing out here is.
        var leaves = 0
        model.onLeave = { leaves += 1 }
        again.onLeave = { leaves += 1 }
        site.expireAccessToken()
        await model.refresh()
        XCTAssertEqual(model.phase, .signedOut)
        XCTAssertNil(model.ai)
        XCTAssertNil(model.aiModel)
        XCTAssertEqual(leaves, 0)

        await again.signOut()
        XCTAssertEqual(again.phase, .signedOut)
        XCTAssertEqual(leaves, 1)
    }

    /// The whole sign-in against a running stand-in of a site: rssd's
    /// `scripts/rssd-site-services-mock.mjs --client xsime=xsime://sign-in --daily-signed-in 30`, or
    /// the Center's own code, `rssd/local-site/serve.cjs --client xsime=xsime://sign-in`, behind
    /// something that forwards `/api/ai/v1/` to `/api/ai/` as the site does. The page's part is
    /// played over HTTP. Skipped unless XSIME_SITE_MOCK holds the address.
    func testWholeSignInAgainstASiteStandIn() async throws {
        guard let address = ProcessInfo.processInfo.environment["XSIME_SITE_MOCK"], !address.isEmpty else {
            throw XCTSkip("XSIME_SITE_MOCK is not set")
        }
        let clock = Clock(), store = MemoryStore()
        let account = ServiceAccount(store: store, now: { clock.now })
        let request = try await account.beginSignIn(address: address)

        // The page: a visitor session, a new account, then agreeing to this client.
        let browser = URLSession(configuration: .ephemeral)
        func page(_ path: String, csrf: String? = nil, body: [String: Any]? = nil) async throws -> [String: Any] {
            var call = URLRequest(url: URL(string: address + path)!)
            if let body {
                call.httpMethod = "POST"
                call.httpBody = try JSONSerialization.data(withJSONObject: body)
                call.setValue("application/json", forHTTPHeaderField: "Content-Type")
                call.setValue(address, forHTTPHeaderField: "Origin")
            }
            if let csrf { call.setValue(csrf, forHTTPHeaderField: "X-RSSD-CSRF") }
            let (data, response) = try await browser.data(for: call)
            let json = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
            XCTAssertTrue((200..<300).contains((response as! HTTPURLResponse).statusCode), "\(path): \(json)")
            return json
        }
        let opened = try await page("/api/account/session")
        let csrf = try XCTUnwrap(opened["csrf"] as? String)
        let email = "swift-\(UUID().uuidString.prefix(8).lowercased())@example.test"
        let password = "stand-in-only-\(UUID().uuidString)"
        _ = try await page("/api/account/register", csrf: csrf, body: ["email": email, "password": password])
        let query = URLComponents(url: request.url, resolvingAgainstBaseURL: false)!.queryItems!
        let asked: [String: Any] = Dictionary(uniqueKeysWithValues: [("clientId", "client_id"), ("redirectUri", "redirect_uri"),
            ("codeChallenge", "code_challenge"), ("codeChallengeMethod", "code_challenge_method"), ("state", "state")]
            .map { key, name in (key, query.first { $0.name == name }!.value!) })
        let checked = try await page("/api/account/authorize/check", csrf: csrf, body: asked)
        let client = try XCTUnwrap(checked["client"] as? [String: Any])
        XCTAssertEqual(client["id"] as? String, ServiceClient.clientID)
        let agreed = try await page("/api/account/authorize", csrf: csrf, body: asked)
        let callback = try XCTUnwrap(URL(string: try XCTUnwrap(agreed["callback"] as? String)))

        // The client: trade the code, use the token, refresh, sign out.
        let saved = try await account.completeSignIn(request, callback: callback, deviceName: "Swift test")
        XCTAssertEqual(saved.email, email)
        XCTAssertTrue(saved.accessToken.hasPrefix("rssd_at_"))
        do { _ = try await account.completeSignIn(request, callback: callback, deviceName: nil); XCTFail("a code worked twice") }
        catch let error as ServiceError { XCTAssertEqual(error.code, "account_grant_invalid") }

        var status = try await account.aiStatus()
        XCTAssertEqual(status.offer?.baseURL, address + "/api/ai/v1")
        XCTAssertEqual(status.allowance?.limit, 30)

        // The keyboard's AI request, in the messages format, read by the client's own decoder.
        // (AIRequest.make wants https, which the stand-in does not serve, so the request is put together here.)
        var call = URLRequest(url: URL(string: address + "/api/ai/v1/messages")!)
        call.httpMethod = "POST"
        call.setValue("application/json", forHTTPHeaderField: "Content-Type")
        call.setValue("Bearer \(saved.accessToken)", forHTTPHeaderField: "Authorization")
        call.httpBody = try JSONSerialization.data(withJSONObject: AIMessagesFormat.body(fromChat: [
            "model": BuiltInAI.model, "stream": true, "thinking": ["type": "disabled"],
            "messages": [["role": "system", "content": "润色"], ["role": "user", "content": "今日宜忌"]]]))
        let reply = try await AIClient().generate(call) { _, _ in }
        XCTAssertTrue(reply.contains("今日宜忌"), reply)
        let afterReply = try await account.aiStatus()
        XCTAssertEqual(afterReply.allowance?.remaining, 29)

        clock.advance(3590)
        status = try await account.aiStatus()
        let rotated = await account.credentials()
        XCTAssertNotEqual(rotated?.refreshToken, saved.refreshToken)
        XCTAssertNotEqual(rotated?.accessToken, saved.accessToken)
        XCTAssertNotNil(status.offer)

        // The old access token died with the refresh.
        let direct = try ServiceClient(address: address)
        do { _ = try await direct.aiSession(token: saved.accessToken); XCTFail("an old access token worked") }
        catch let error as ServiceError { XCTAssertEqual(error.code, "account_token_invalid") }
        // The old refresh token ends the sign-in. At the Center it does so only two minutes later:
        // until then it may be a request that took long to arrive, and is told to wait.
        func replay() async throws -> String? {
            do { _ = try await direct.refresh(refreshToken: saved.refreshToken); return nil } catch let error as ServiceError { return error.code }
        }
        var refused = try await replay()
        if refused == "account_rate_limited" {
            status = try await account.aiStatus()
            XCTAssertNotNil(status.offer, "a late request ended the sign-in")
            _ = try await page("/local/clock", body: ["advance": 120])
            refused = try await replay()
        }
        XCTAssertEqual(refused, "account_grant_invalid", "a spent refresh token worked")
        do { _ = try await account.aiStatus(); XCTFail("the sign-in survived a replay") }
        catch let error as ServiceError { XCTAssertTrue(error.isUnauthorized) }
        let ended = await account.credentials()
        XCTAssertNil(ended)

        // A fresh sign-in, then signing out ends it at the service.
        let second = try await account.beginSignIn(address: address)
        let query2 = URLComponents(url: second.url, resolvingAgainstBaseURL: false)!.queryItems!
        var asked2 = asked
        asked2["codeChallenge"] = query2.first { $0.name == "code_challenge" }!.value!
        asked2["state"] = second.state
        let agreed2 = try await page("/api/account/authorize", csrf: csrf, body: asked2)
        let callback2 = try XCTUnwrap(URL(string: try XCTUnwrap(agreed2["callback"] as? String)))
        let again = try await account.completeSignIn(second, callback: callback2, deviceName: nil)
        await account.signOut()
        do { _ = try await direct.refresh(refreshToken: again.refreshToken); XCTFail("signed out, yet the refresh token worked") }
        catch let error as ServiceError { XCTAssertEqual(error.code, "account_grant_invalid") }

        // Deleting the account from the app: a wrong password changes nothing, the right one
        // ends every sign-in, and the address no longer signs in.
        let third = try await account.beginSignIn(address: address)
        let query3 = URLComponents(url: third.url, resolvingAgainstBaseURL: false)!.queryItems!
        var asked3 = asked
        asked3["codeChallenge"] = query3.first { $0.name == "code_challenge" }!.value!
        asked3["state"] = third.state
        let agreed3 = try await page("/api/account/authorize", csrf: csrf, body: asked3)
        let callback3 = try XCTUnwrap(URL(string: try XCTUnwrap(agreed3["callback"] as? String)))
        let last = try await account.completeSignIn(third, callback: callback3, deviceName: nil)
        do { try await account.deleteAccount(password: "not-" + password); XCTFail("deleted with a wrong password") }
        catch let error as ServiceError { XCTAssertEqual(error.code, "account_wrong_password") }
        let kept = await account.credentials()
        XCTAssertNotNil(kept)
        try await account.deleteAccount(password: password)
        let cleared = await account.credentials()
        XCTAssertNil(cleared)
        do { _ = try await direct.refresh(refreshToken: last.refreshToken); XCTFail("the account is gone, yet its refresh token worked") }
        catch let error as ServiceError { XCTAssertEqual(error.code, "account_grant_invalid") }
        // The page's own session for that account ended too.
        let after = try await page("/api/account/session")
        XCTAssertNotEqual(after["signedIn"] as? Bool, true)
    }

    /// A code without a sentence of its own is shown in brackets. None of these may be.
    func testMessagesCoverTheServiceCodes() {
        for code in ["network", "invalid_address", "address_needs_https", "bad_response", "sign_in_unavailable", "sign_in_mismatch", "account_client_unknown", "account_grant_invalid", "refresh_busy",
                     "account_rate_limited", "ai_rate_limited", "account_wrong_password", "account_reauth_required", "service_unavailable", "account_token_invalid", "signed_out"] {
            let error = ServiceError(status: 400, code: code, message: "")
            XCTAssertFalse(ServiceText.message(for: error, chinese: true).contains("（\(code)）"), code)
            XCTAssertFalse(ServiceText.message(for: error, chinese: false).contains("(\(code))"), code)
        }
        let unknown = ServiceError(status: 500, code: "new_code", message: "")
        XCTAssertTrue(ServiceText.message(for: unknown, chinese: true).contains("（new_code）"))
        XCTAssertTrue(ServiceText.message(for: unknown, chinese: false).contains("(new_code)"))
        for status in [401, 403, 429, 502, 503] { XCTAssertNotNil(BuiltInAI.message(status: status, chinese: true)) }
        XCTAssertNil(BuiltInAI.message(status: 400, chinese: true))
    }
}

final class ServiceFeatureTests: XCTestCase {
    /// Every build shows the account entry, an App Store build too, unless it was switched off by hand.
    func testTheAccountEntryShowsUnlessSwitchedOff() throws {
        let name = "service-feature-\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: name))
        defer { defaults.removePersistentDomain(forName: name) }
        XCTAssertTrue(ServiceFeature.isEnabled(defaults: defaults))
        defaults.set(false, forKey: ServiceFeature.defaultsKey)
        XCTAssertFalse(ServiceFeature.isEnabled(defaults: defaults))
        defaults.set(true, forKey: ServiceFeature.defaultsKey)
        XCTAssertTrue(ServiceFeature.isEnabled(defaults: defaults))
    }

    /// The update screen tells a TestFlight install from an App Store one by its receipt.
    func testOnlyASandboxReceiptMarksATestFlightInstall() {
        let app = URL(fileURLWithPath: "/private/var/containers/Bundle/Application/X/RIMES.app/StoreKit")
        XCTAssertTrue(ServiceFeature.isTestFlight(receipt: app.appendingPathComponent("sandboxReceipt")))
        XCTAssertFalse(ServiceFeature.isTestFlight(receipt: app.appendingPathComponent("receipt")))
        XCTAssertFalse(ServiceFeature.isTestFlight(receipt: nil))
    }
}

final class WatchAIHandoffTests: XCTestCase {
    private let offer = BuiltInAI.provider(for: ServiceAIOffer(baseURL: "https://xsime.com/api/ai/v1"), name: "犀术AI")
    private let other = ProviderConfiguration(id: UUID(), name: "Own", baseURL: "https://own.example/v1", model: "m")

    func testThePhoneGrantsOnlyTheBuiltInAI() {
        XCTAssertEqual(WatchAIHandoff.decide(providers: [other], serviceEnabled: true), .failure(.noAI))
        XCTAssertEqual(WatchAIHandoff.decide(providers: [offer], serviceEnabled: false), .failure(.noAI))
        XCTAssertEqual(WatchAIHandoff.decide(providers: [other, offer], serviceEnabled: true), .success(offer))
    }

    func testAGrantTravelsAndComesBackAsTheSameProvider() throws {
        let now = Date(timeIntervalSince1970: 1_800_000_000)
        let grant = WatchAIHandoff.Grant(baseURL: offer.baseURL, token: "access", expiresAt: now + 3600)
        let decoded = try WatchAIHandoff.decode(WatchAIHandoff.reply(grant), now: now).get()
        XCTAssertEqual(decoded, grant)
        let provider = decoded.provider(name: "犀术AI")
        XCTAssertEqual(provider, offer)
        XCTAssertEqual(provider.wireFormat, .messages)
        let request = try AIRequest.make(provider: provider, key: decoded.token, source: "你好",
                                         instruction: WatchAIHandoff.instruction(chinese: true), consent: provider.consentIdentity)
        XCTAssertEqual(request.url?.absoluteString, "https://xsime.com/api/ai/v1/messages")
        XCTAssertEqual(request.value(forHTTPHeaderField: "Authorization"), "Bearer access")

        // The model notice goes along when the phone has one.
        let named = WatchAIHandoff.Grant(baseURL: offer.baseURL, token: "access", expiresAt: now + 3600,
                                         model: ServiceAIModelNotice(name: "某某大模型", filing: "某地-某某-2026"))
        XCTAssertEqual(try WatchAIHandoff.decode(WatchAIHandoff.reply(named), now: now).get(), named)
        XCTAssertNil(WatchAIHandoff.reply(grant)["modelName"])
    }

    /// The watch asks the service itself what is left, with the token it was handed.
    func testAGrantCanAskForTheAllowance() async throws {
        let site = FakeSite(), account = ServiceAccount(store: MemoryStore(), transport: site)
        let request = try await account.beginSignIn(address: "https://svc.test")
        try await account.completeSignIn(request, callback: site.agree(to: request), deviceName: nil)
        let grant = WatchAIHandoff.Grant(baseURL: "https://svc.test/api/ai/v1", token: site.access, expiresAt: Date() + 3600)
        let allowance = await grant.allowance(transport: site)
        XCTAssertEqual(allowance, ServiceAIAllowance(limit: 300, remaining: 298))
        site.offline = true
        let unreachable = await grant.allowance(transport: site)
        XCTAssertNil(unreachable)
    }

    func testTheWatchRefusesWhatItCannotTrust() {
        let now = Date(timeIntervalSince1970: 1_800_000_000)
        func reply(_ base: String, _ token: String = "t", _ expires: Double = 1_800_003_600) -> [String: Any] {
            ["version": WatchAIHandoff.version, "baseURL": base, "token": token, "expiresAt": expires]
        }
        XCTAssertEqual(WatchAIHandoff.decode(reply("http://xsime.com/api/ai/v1"), now: now), .failure(.failed))
        XCTAssertEqual(WatchAIHandoff.decode(reply("https://xsime.com/api/ai/v1", ""), now: now), .failure(.failed))
        XCTAssertEqual(WatchAIHandoff.decode(reply("https://xsime.com/api/ai/v1", "t", 1_800_000_030), now: now), .failure(.failed))
        XCTAssertEqual(WatchAIHandoff.decode(["version": 2, "refusal": "locked"], now: now), .failure(.failed))
        XCTAssertEqual(WatchAIHandoff.decode(WatchAIHandoff.reply(.locked), now: now), .failure(.locked))
        XCTAssertEqual(WatchAIHandoff.decode(["version": WatchAIHandoff.version, "refusal": "later"], now: now), .failure(.failed))
        XCTAssertTrue(WatchAIHandoff.isRequest(WatchAIHandoff.request))
        XCTAssertFalse(WatchAIHandoff.isRequest(["kind": "builtInAI", "version": 2]))
    }
}
