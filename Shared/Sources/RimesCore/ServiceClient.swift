import CryptoKit
import Foundation

/// An error the service reported, or a response the client refuses to trust.
public struct ServiceError: Error, Equatable {
    public var status: Int
    public var code: String
    public var message: String
    /// More about the same `code`, where the service gives it: why a sign-in ended, for one.
    public var reason: String?
    /// It ended an answer of which a part had been shown by then. That part goes with it.
    public var isMidAnswer = false

    public init(status: Int, code: String, message: String, reason: String? = nil) {
        self.status = status
        self.code = code
        self.message = message
        self.reason = reason
    }

    /// Reads the refusal in an answer. The account routes and both formats of the AI routes put
    /// the code and the message under `error`; an answer without them is known by its status.
    init(status: Int, body: Data) {
        let json = (try? JSONSerialization.jsonObject(with: body)) as? [String: Any]
        let error = json?["error"] as? [String: Any]
        self.init(status: status, code: error?["code"] as? String ?? "http_\(status)", message: error?["message"] as? String ?? "",
                  reason: error?["reason"] as? String)
    }

    /// Reads the refusal an answer was stopped with after it had begun, in both formats of the AI
    /// routes. The status was good by then, so only a code can say why; nil without one.
    init?(stopping event: [String: Any], status: Int = 200) {
        guard let error = event["error"] as? [String: Any], let code = error["code"] as? String, !code.isEmpty else { return nil }
        self.init(status: status, code: code, message: error["message"] as? String ?? "")
    }

    public static let invalidAddress = ServiceError(status: 0, code: "invalid_address", message: "The service address must be an HTTPS address.")
    public static let badResponse = ServiceError(status: 0, code: "bad_response", message: "The service sent an unexpected response.")
    /// The user closed the sign-in page or chose not to agree.
    public static let signInCancelled = ServiceError(status: 0, code: "sign_in_cancelled", message: "Sign-in was cancelled.")
    /// The page came back with something this sign-in did not ask for.
    public static let signInMismatch = ServiceError(status: 0, code: "sign_in_mismatch", message: "The sign-in answer does not belong to this request.")
    public static let signedOut = ServiceError(status: 401, code: "signed_out", message: "")
    /// The tokens could not be traded just now: the app or the keyboard is at it, or the system
    /// gave no more time. The sign-in stands and the next request tries again. It counts as
    /// trouble at the service (5xx), so whoever waits and retries then does so here too.
    public static let refreshBusy = ServiceError(status: 503, code: "refresh_busy", message: "")

    public var isUnauthorized: Bool { status == 401 }
    /// This device was removed from the account, from here or from another device, and its
    /// sign-in ended with that.
    public var isDeviceRemoved: Bool { reason == "device_removed" }
    /// The site's safety review did not let the question, or the answer, through. Sending the same
    /// text again changes nothing.
    public var isContentRefused: Bool { code == "ai_content_refused" }
    /// The service did not take the request as it was written, so it may take it with a parameter
    /// spelled another way. Text the safety review refused is not sent a second time for that.
    public var mayBeSpelling: Bool { (status == 400 || status == 422) && !isContentRefused }
    /// The service no longer accepts this sign-in: the user has to sign in again.
    public var endsSession: Bool { status == 401 || code == "account_grant_invalid" || code == "account_client_unknown" }
}

/// One sign-in this device has started: what it sent with the browser and must show again
/// when it trades the answer for tokens. It lives in memory only.
public struct ServiceSignInRequest: Equatable, Sendable {
    public var address: String
    public var state: String
    public var codeVerifier: String
    /// The site's sign-in page for this request. Open it in the system browser.
    public var url: URL
}

/// An outside platform's user that an account is linked to, such as a linux.do forum user.
public struct ServiceIdentity: Codable, Equatable, Sendable {
    public var platform: String
    /// The user's name on that platform, as the service reports it.
    public var label: String

    public init(platform: String, label: String) {
        self.platform = platform
        self.label = label
    }

    public var platformName: String {
        switch platform {
        case "linuxdo": return "LINUX DO"
        case "apple": return "Apple"
        case "google": return "Google"
        default: return platform
        }
    }
}

/// What the service's owner has given an account beyond an ordinary one. Nobody buys a
/// membership and the app cannot start one: the owner grants it, with an end or without.
public struct ServiceMembership: Codable, Equatable, Sendable {
    /// The entitlement for more requests at the service's AI.
    public static let ai = "ai"

    public var plan: String
    /// When it ends. Nil: it has no end.
    public var until: Date?
    /// What it gives. Names this build does not know are kept and not shown.
    public var entitlements: [String]

    public init(plan: String, until: Date? = nil, entitlements: [String] = []) {
        self.plan = plan
        self.until = until
        self.entitlements = entitlements
    }

    /// The service stops naming a membership once it has ended. This is for an answer stored
    /// on the device before that.
    public func isActive(at now: Date) -> Bool { until.map { $0 > now } ?? true }
}

/// Whether the account's owner lets the service keep questions and answers longer, to improve the
/// answers. The choice is the account's: it holds on every device, and the service goes by it
/// without being told again with each request. Nothing is kept for this unless they agreed.
public enum ServiceImprovement: String, Codable, Sendable {
    /// Not asked yet, which comes to the same as no.
    case unasked
    case agreed, declined
}

/// An account as the service describes it in an answer.
public struct ServiceAccountInfo: Equatable, Sendable {
    /// Empty for an account made by signing in with a platform: it has no address and no
    /// password until its owner adds them on the site's page.
    public var email: String
    public var identities: [ServiceIdentity] = []
    public var membership: ServiceMembership?
    /// Nil where the service does not offer the choice, as an older one does not.
    public var improvement: ServiceImprovement?
}

public struct ServiceTokens: Equatable, Sendable {
    public var accessToken: String
    public var expiresIn: Int
    public var refreshToken: String
    public var account: ServiceAccountInfo
}

/// What the site's AI offers the signed-in account now.
public struct ServiceAISession: Equatable, Sendable {
    public var signedIn: Bool
    public var allowance: ServiceAIAllowance
    /// The model notice, when the site gives one.
    public var model: ServiceAIModelNotice?
}

public protocol ServiceTransport: Sendable {
    func send(_ request: URLRequest) async throws -> (Data, HTTPURLResponse)
}

/// URLSession transport that keeps nothing on disk and never follows redirects, so a
/// token or code cannot be forwarded to another host.
public final class URLSessionServiceTransport: NSObject, ServiceTransport, URLSessionTaskDelegate, @unchecked Sendable {
    private lazy var session: URLSession = {
        let config = URLSessionConfiguration.ephemeral
        config.timeoutIntervalForRequest = 20
        config.httpCookieStorage = nil
        config.urlCache = nil
        return URLSession(configuration: config, delegate: self, delegateQueue: nil)
    }()

    public func send(_ request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        let (data, response) = try await session.data(for: request)
        guard let http = response as? HTTPURLResponse else { throw ServiceError.badResponse }
        return (data, http)
    }

    public func urlSession(_ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse,
                           newRequest request: URLRequest, completionHandler: @escaping (URLRequest?) -> Void) {
        completionHandler(nil)
    }
}

/// Stateless client for the account and AI routes a site serves under `/api/`. The site
/// forwards them to its RSSD Center; this client never talks to the Center itself and holds
/// nothing but its user's tokens. The contract is the Center's `rssd/SITE-SERVICES.md`,
/// section "Clients".
public struct ServiceClient: Sendable {
    /// The official service. Accounts and 犀术AI are this site's.
    public static let officialAddress = "https://xsime.com"
    /// How the site knows this application. The site's owner lists the client and its
    /// redirect address; a sign-in for any other pair is refused before the user is asked.
    public static let clientID = "xsime"
    public static let redirectURI = "xsime://sign-in"
    public static let callbackScheme = "xsime"

    public let baseURL: URL
    let transport: ServiceTransport

    /// `address` must be an HTTPS origin. Plain HTTP is accepted only for loopback, for development.
    public init(address: String, transport: ServiceTransport = URLSessionServiceTransport()) throws {
        baseURL = try Self.normalize(address)
        self.transport = transport
    }

    public var origin: String { baseURL.absoluteString }
    /// The OpenAI-compatible base address of the site's AI: `chat/completions` under it is the
    /// site's chat route.
    public var aiBaseURL: String { origin + "/api/ai/v1" }
    /// Where the user manages the account itself (password) in a browser.
    public var accountPage: URL { baseURL.appendingPathComponent("account/") }

    static func normalize(_ address: String) throws -> URL {
        var text = address.trimmingCharacters(in: .whitespacesAndNewlines)
        while text.hasSuffix("/") { text.removeLast() }
        if !text.contains("://") { text = "https://" + text }
        guard let parts = URLComponents(string: text), let host = parts.host, !host.isEmpty,
              parts.user == nil, parts.password == nil, parts.query == nil, parts.fragment == nil, parts.path.isEmpty,
              parts.scheme == "https" || (parts.scheme == "http" && ["localhost", "127.0.0.1", "::1"].contains(host)),
              let url = parts.url
        else { throw ServiceError.invalidAddress }
        return url
    }

    private func request(_ method: String, _ path: String, token: String? = nil, body: [String: Any]? = nil) async throws -> [String: Any] {
        var req = URLRequest(url: baseURL.appendingPathComponent(path))
        req.httpMethod = method
        req.cachePolicy = .reloadIgnoringLocalAndRemoteCacheData
        req.setValue("application/json", forHTTPHeaderField: "Accept")
        if let token { req.setValue("Bearer " + token, forHTTPHeaderField: "Authorization") }
        if let body {
            req.httpBody = try JSONSerialization.data(withJSONObject: body)
            req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        }
        let (data, response) = try await transport.send(req)
        guard (200..<300).contains(response.statusCode) else { throw ServiceError(status: response.statusCode, body: data) }
        return (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] ?? [:]
    }

    // MARK: Sign-in

    static func base64URL(_ data: Data) -> String {
        data.base64EncodedString().replacingOccurrences(of: "+", with: "-")
            .replacingOccurrences(of: "/", with: "_").replacingOccurrences(of: "=", with: "")
    }

    /// The PKCE challenge for a verifier: the base64url of its SHA-256.
    static func challenge(for verifier: String) -> String {
        base64URL(Data(SHA256.hash(data: Data(verifier.utf8))))
    }

    static func randomToken(bytes count: Int) -> String {
        var generator = SystemRandomNumberGenerator()
        return base64URL(Data((0..<count).map { _ in UInt8.random(in: .min ... .max, using: &generator) }))
    }

    /// Starts a sign-in with a fresh verifier and state.
    public func signInRequest() -> ServiceSignInRequest {
        signInRequest(verifier: Self.randomToken(bytes: 32), state: Self.randomToken(bytes: 16))
    }

    func signInRequest(verifier: String, state: String) -> ServiceSignInRequest {
        var parts = URLComponents(url: baseURL.appendingPathComponent("account/authorize/"), resolvingAgainstBaseURL: false)!
        parts.queryItems = [
            URLQueryItem(name: "client_id", value: Self.clientID),
            URLQueryItem(name: "redirect_uri", value: Self.redirectURI),
            URLQueryItem(name: "code_challenge", value: Self.challenge(for: verifier)),
            URLQueryItem(name: "code_challenge_method", value: "S256"),
            URLQueryItem(name: "state", value: state),
        ]
        return ServiceSignInRequest(address: origin, state: state, codeVerifier: verifier, url: parts.url!)
    }

    /// Reads the address the sign-in page sent the browser back to. Anything that is not this
    /// request's own answer is refused, so a link from elsewhere cannot finish a sign-in.
    public static func code(from callback: URL, for request: ServiceSignInRequest) throws -> String {
        guard let parts = URLComponents(url: callback, resolvingAgainstBaseURL: false),
              let expected = URLComponents(string: redirectURI),
              parts.scheme?.lowercased() == expected.scheme, parts.host == expected.host, parts.path == expected.path
        else { throw ServiceError.signInMismatch }
        let values = Dictionary((parts.queryItems ?? []).map { ($0.name, $0.value ?? "") }, uniquingKeysWith: { first, _ in first })
        guard values["state"] == request.state else { throw ServiceError.signInMismatch }
        if values["error"] != nil { throw ServiceError.signInCancelled }
        guard let code = values["code"], !code.isEmpty else { throw ServiceError.signInMismatch }
        return code
    }

    /// Reads a time the service wrote: ISO 8601, with or without fractions of a second.
    static func date(_ text: String) -> Date? {
        let formatter = ISO8601DateFormatter()
        for options: ISO8601DateFormatter.Options in [[.withInternetDateTime], [.withInternetDateTime, .withFractionalSeconds]] {
            formatter.formatOptions = options
            if let date = formatter.date(from: text) { return date }
        }
        return nil
    }

    /// Reads the `membership` of an account. A site that grants none sends null or leaves the
    /// field out. One that cannot be read in full is not shown at all: a membership with an end
    /// this build cannot read must not be shown as one without an end.
    static func membership(_ value: Any?) -> ServiceMembership? {
        guard let json = value as? [String: Any], let plan = json["plan"] as? String, !plan.isEmpty else { return nil }
        var until: Date?
        if let end = json["until"], !(end is NSNull) {
            guard let text = end as? String, let date = date(text) else { return nil }
            until = date
        }
        return ServiceMembership(plan: plan, until: until, entitlements: (json["entitlements"] as? [Any] ?? []).compactMap { $0 as? String })
    }

    /// Reads the `improve` of an account: true, false, or null for one that has not been asked. A
    /// site without the choice leaves the field out.
    static func improvement(_ account: [String: Any]) -> ServiceImprovement? {
        switch account["improve"] {
        case is NSNull: return .unasked
        case let agreed as Bool: return agreed ? .agreed : .declined
        default: return nil
        }
    }

    /// Reads the `account` of an answer.
    static func account(_ value: Any?) -> ServiceAccountInfo? {
        guard let account = value as? [String: Any] else { return nil }
        let identities = (account["identities"] as? [[String: Any]] ?? []).compactMap { item -> ServiceIdentity? in
            guard let platform = item["platform"] as? String, !platform.isEmpty else { return nil }
            return ServiceIdentity(platform: platform, label: item["label"] as? String ?? "")
        }
        let email = account["email"] as? String ?? ""
        // An account is known by its address or by a platform; one with neither is not an answer.
        guard !email.isEmpty || !identities.isEmpty else { return nil }
        return ServiceAccountInfo(email: email, identities: identities, membership: membership(account["membership"]),
                                  improvement: improvement(account))
    }

    private static func tokens(_ json: [String: Any]) -> ServiceTokens? {
        guard (json["tokenType"] as? String)?.lowercased() == "bearer",
              let access = json["accessToken"] as? String, !access.isEmpty,
              let ttl = json["expiresIn"] as? Int, ttl > 0,
              let refresh = json["refreshToken"] as? String, !refresh.isEmpty,
              let account = account(json["account"])
        else { return nil }
        return ServiceTokens(accessToken: access, expiresIn: ttl, refreshToken: refresh, account: account)
    }

    /// Trades the code the page answered with for this device's tokens. A code works once.
    public func exchange(code: String, for request: ServiceSignInRequest, deviceName: String?) async throws -> ServiceTokens {
        var body: [String: Any] = ["grantType": "authorization_code", "code": code, "codeVerifier": request.codeVerifier,
                                   "clientId": Self.clientID, "redirectUri": Self.redirectURI]
        if let deviceName, !deviceName.isEmpty { body["deviceName"] = String(deviceName.prefix(80)) }
        guard let tokens = Self.tokens(try await self.request("POST", "api/account/token", body: body)) else { throw ServiceError.badResponse }
        return tokens
    }

    /// Replaces both tokens. The old access token stops working at once. The old refresh token is
    /// good until the new pair is first used, so a lost answer is asked for again with it; shown
    /// after that, it ends the sign-in. So the answer is stored before it is used, and two
    /// processes never ask at the same time: of two answers only the later one is good.
    public func refresh(refreshToken: String) async throws -> ServiceTokens {
        let json = try await request("POST", "api/account/token",
                                     body: ["grantType": "refresh_token", "refreshToken": refreshToken, "clientId": Self.clientID])
        guard let tokens = Self.tokens(json) else { throw ServiceError.badResponse }
        return tokens
    }

    /// The account the access token names, as the service knows it now. A membership the owner
    /// granted or ended since this device last traded tokens shows here first.
    public func account(token: String) async throws -> ServiceAccountInfo {
        guard let account = Self.account(try await request("GET", "api/account/me", token: token)["account"]) else { throw ServiceError.badResponse }
        return account
    }

    /// Says whether the site may keep the account's questions and answers longer, to improve the
    /// answers. `notice` is the version of the terms the user was shown. Saying no also deletes
    /// what was kept for this; what every request leaves for the safety review is not touched.
    public func setImprovement(_ agree: Bool, notice: String, token: String) async throws -> ServiceImprovement {
        let json = try await request("POST", "api/account/improve", token: token, body: ["agree": agree, "notice": notice])
        let choice = Self.improvement(json)
        // Any other answer would have the switch say something the service does not hold to.
        guard choice == (agree ? .agreed : .declined), let choice else { throw ServiceError.badResponse }
        return choice
    }

    /// Ends this device's sign-in at the service.
    public func revoke(refreshToken: String) async throws {
        _ = try await request("POST", "api/account/token/revoke", body: ["refreshToken": refreshToken])
    }

    /// Deletes the signed-in account at once and for good, after the user typed its password
    /// again. The account belongs to the site's account pool, so every site and app sharing it
    /// loses it and every sign-in with it ends, this device's tokens included.
    public func deleteAccount(token: String, password: String) async throws {
        let json = try await request("POST", "api/account/delete", token: token, body: ["password": password])
        guard json["deleted"] as? Bool == true else { throw ServiceError.badResponse }
    }

    // MARK: AI

    /// Reads the periods the account is counted over. Nil when the answer lists none, as an
    /// older site's does not. A period this build does not know, or cannot read, is left out.
    static func windows(_ value: Any?) -> [ServiceAIWindow]? {
        guard let list = value as? [Any] else { return nil }
        let read = list.compactMap { item -> ServiceAIWindow? in
            guard let item = item as? [String: Any], let period = (item["period"] as? String).flatMap(ServiceAIPeriod.init(rawValue:)),
                  let limit = item["limit"] as? Int, let remaining = item["remaining"] as? Int else { return nil }
            return ServiceAIWindow(period: period, limit: limit, remaining: remaining, resetsAt: (item["resetsAt"] as? String).flatMap(date))
        }
        return ServiceAIPeriod.allCases.compactMap { period in read.first { $0.period == period } }
    }

    /// Reads `disclosure`, the site owner's words for the model notice. Both are null until they
    /// are filled in, and one without a model says nothing.
    static func modelNotice(_ value: Any?) -> ServiceAIModelNotice? {
        func line(_ value: Any?) -> String { (value as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines) }
        guard let json = value as? [String: Any] else { return nil }
        let notice = ServiceAIModelNotice(name: line(json["model"]), filing: line(json["filing"]))
        return notice.name.isEmpty ? nil : notice
    }

    /// The requests the signed-in account has left, and the model notice. A site whose AI is
    /// switched off answers 403. Whatever else the answer lists (older sites list their models)
    /// is not read.
    public func aiSession(token: String) async throws -> ServiceAISession {
        let json = try await request("GET", "api/ai/session", token: token)
        guard let signedIn = json["signedIn"] as? Bool, let limit = json["limit"] as? Int, let remaining = json["remaining"] as? Int
        else { throw ServiceError.badResponse }
        return ServiceAISession(signedIn: signedIn,
                                allowance: ServiceAIAllowance(limit: limit, remaining: remaining, windows: Self.windows(json["windows"])),
                                model: Self.modelNotice(json["disclosure"]))
    }

    /// Has the site delete the conversations it kept of this account to improve the answers. It
    /// is the AI route with this one word in place of a question. The account's choice stays as it
    /// is, and so does what the site keeps for the safety review.
    public func forgetConversations(token: String) async throws {
        let json = try await request("POST", "api/ai/v1/messages", token: token, body: ["conversation_consent": "withdrawn"])
        guard json["conversations"] as? String == "deleted" else { throw ServiceError.badResponse }
    }
}
