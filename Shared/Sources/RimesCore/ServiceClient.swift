import Foundation

/// An error the service reported, or a response the client refuses to trust.
public struct ServiceError: Error, Equatable {
    public var status: Int
    public var code: String
    public var message: String

    public init(status: Int, code: String, message: String) {
        self.status = status
        self.code = code
        self.message = message
    }

    public static let invalidAddress = ServiceError(status: 0, code: "invalid_address", message: "The service address must be an HTTPS address.")
    public static let originMismatch = ServiceError(status: 0, code: "origin_mismatch", message: "The service reports a different address than the one entered.")
    public static let unsupported = ServiceError(status: 0, code: "unsupported", message: "This service does not offer accounts.")
    public static let badResponse = ServiceError(status: 0, code: "bad_response", message: "The service sent an unexpected response.")

    public var isUnauthorized: Bool { status == 401 }
}

public struct ServiceDiscovery: Decodable, Equatable {
    public struct Module: Decodable, Equatable {
        public var enabled: Bool
        public var methods: [String]?
        /// Built-in AI: an OpenAI-compatible base path under the origin, and the models offered.
        public var basePath: String?
        public var models: [String]?
        enum CodingKeys: String, CodingKey { case enabled, methods, basePath = "base_path", models }
    }
    public var `protocol`: Int
    public var version: String
    public var origin: String
    public var modules: [String: Module]

    public func isEnabled(_ module: String) -> Bool { modules[module]?.enabled == true }
}

public struct ServiceLoginChallenge: Equatable {
    public var id: String
    public var challenge: Data
    /// The address as the service normalised it; this exact string is signed.
    public var email: String
    public var expiresIn: Int
}

public struct ServiceTokens: Equatable {
    public var accessToken: String
    public var accessExpiresIn: Int
    public var refreshToken: String
    public var refreshExpiresIn: Int
}

public struct ServiceLogin: Equatable {
    public var accountID: String
    public var deviceID: String
    public var tokens: ServiceTokens
    public var deletionPendingUntil: Date?
}

public struct ServiceAccountInfo: Equatable {
    public var accountID: String
    public var email: String
    public var deviceID: String
    public var deletionPendingUntil: Date?
}

public struct ServiceDevice: Equatable, Identifiable {
    public var id: String
    public var name: String
    public var platform: String
    public var createdAt: Date
    public var lastSeenAt: Date
    public var isCurrent: Bool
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

/// Stateless client for the xsime-server API (server/README.md).
public struct ServiceClient: Sendable {
    public let baseURL: URL
    let transport: ServiceTransport

    /// `address` must be an HTTPS origin. Plain HTTP is accepted only for loopback, for development.
    public init(address: String, transport: ServiceTransport = URLSessionServiceTransport()) throws {
        baseURL = try Self.normalize(address)
        self.transport = transport
    }

    public var origin: String { baseURL.absoluteString }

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
        if let token { req.setValue("Bearer " + token, forHTTPHeaderField: "Authorization") }
        if let body {
            req.httpBody = try JSONSerialization.data(withJSONObject: body)
            req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        }
        let (data, response) = try await transport.send(req)
        let json = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] ?? [:]
        guard (200..<300).contains(response.statusCode) else {
            let error = json["error"] as? [String: Any]
            throw ServiceError(status: response.statusCode, code: error?["code"] as? String ?? "http_\(response.statusCode)",
                               message: error?["message"] as? String ?? "")
        }
        return json
    }

    /// This month's built-in AI usage for the signed-in account.
    public func aiUsage(token: String) async throws -> ServiceAIUsage {
        let json = try await request("GET", "v1/ai/usage", token: token)
        guard let used = json["used_tokens"] as? Int, let limit = json["limit_tokens"] as? Int,
              let resets = json["resets_at"] as? Double else { throw ServiceError.badResponse }
        return ServiceAIUsage(usedTokens: used, limitTokens: limit, resetsAt: Date(timeIntervalSince1970: resets))
    }

    /// Reads what this server offers and checks that it identifies as the address in use:
    /// devices sign the origin at login, so a mismatch would bind them to the wrong name.
    public func discovery() async throws -> ServiceDiscovery {
        var req = URLRequest(url: baseURL.appendingPathComponent(".well-known/xsime-server"))
        req.cachePolicy = .reloadIgnoringLocalAndRemoteCacheData
        let (data, response) = try await transport.send(req)
        guard response.statusCode == 200, let found = try? JSONDecoder().decode(ServiceDiscovery.self, from: data) else {
            throw ServiceError.badResponse
        }
        guard found.origin == origin else { throw ServiceError.originMismatch }
        return found
    }

    public func startLogin(email: String) async throws -> ServiceLoginChallenge {
        let json = try await request("POST", "v1/auth/email/start", body: ["email": email])
        guard let id = json["challenge_id"] as? String, let encoded = json["challenge"] as? String,
              let challenge = Data(base64URL: encoded), let normalized = json["email"] as? String
        else { throw ServiceError.badResponse }
        return ServiceLoginChallenge(id: id, challenge: challenge, email: normalized, expiresIn: json["expires_in"] as? Int ?? 0)
    }

    public func completeLogin(_ challenge: ServiceLoginChallenge, code: String, keys: DeviceKeys, record: DeviceRecord) async throws -> ServiceLogin {
        let json = try await request("POST", "v1/auth/email/verify", body: [
            "challenge_id": challenge.id,
            "code": code,
            "device_record": try keys.sign(record).base64URL,
            "signature": try keys.loginSignature(origin: origin, email: challenge.email, challenge: challenge.challenge).base64URL,
        ])
        guard let account = json["account_id"] as? String, let device = json["device_id"] as? String,
              device == keys.deviceID, let tokens = Self.tokens(json)
        else { throw ServiceError.badResponse }
        return ServiceLogin(accountID: account, deviceID: device, tokens: tokens, deletionPendingUntil: Self.date(json["deletion_pending_until"]))
    }

    public func refresh(refreshToken: String) async throws -> ServiceTokens {
        let json = try await request("POST", "v1/auth/refresh", body: ["refresh_token": refreshToken])
        guard let tokens = Self.tokens(json) else { throw ServiceError.badResponse }
        return tokens
    }

    public func logout(token: String) async throws { _ = try await request("POST", "v1/auth/logout", token: token) }
    public func logoutAll(token: String) async throws { _ = try await request("POST", "v1/auth/logout-all", token: token) }

    public func account(token: String) async throws -> ServiceAccountInfo {
        let json = try await request("GET", "v1/account", token: token)
        guard let id = json["account_id"] as? String, let email = json["email"] as? String,
              let device = json["device_id"] as? String else { throw ServiceError.badResponse }
        return ServiceAccountInfo(accountID: id, email: email, deviceID: device, deletionPendingUntil: Self.date(json["deletion_pending_until"]))
    }

    public func devices(token: String) async throws -> [ServiceDevice] {
        let json = try await request("GET", "v1/devices", token: token)
        guard let list = json["devices"] as? [[String: Any]] else { throw ServiceError.badResponse }
        return try list.map { item in
            guard let id = item["device_id"] as? String, let name = item["name"] as? String,
                  let platform = item["platform"] as? String, let created = Self.date(item["created_at"]),
                  let seen = Self.date(item["last_seen_at"]) else { throw ServiceError.badResponse }
            return ServiceDevice(id: id, name: name, platform: platform, createdAt: created, lastSeenAt: seen,
                                 isCurrent: item["current"] as? Bool ?? false)
        }
    }

    public func removeDevice(_ id: String, token: String) async throws {
        _ = try await request("DELETE", "v1/devices/" + id, token: token)
    }

    /// Emails a confirmation code and returns the challenge id to confirm with.
    public func startDeletion(token: String) async throws -> String {
        let json = try await request("POST", "v1/account/delete/start", token: token)
        guard let id = json["challenge_id"] as? String else { throw ServiceError.badResponse }
        return id
    }

    /// Schedules deletion and signs every device out. Returns when the account will be deleted.
    public func confirmDeletion(challengeID: String, code: String, token: String) async throws -> Date {
        let json = try await request("POST", "v1/account/delete/confirm", token: token, body: ["challenge_id": challengeID, "code": code])
        guard let at = Self.date(json["deletion_pending_until"]) else { throw ServiceError.badResponse }
        return at
    }

    public func cancelDeletion(token: String) async throws {
        _ = try await request("POST", "v1/account/delete/cancel", token: token)
    }

    private static func tokens(_ json: [String: Any]) -> ServiceTokens? {
        guard let access = json["access_token"] as? String, let accessTTL = json["access_expires_in"] as? Int,
              let refresh = json["refresh_token"] as? String, let refreshTTL = json["refresh_expires_in"] as? Int
        else { return nil }
        return ServiceTokens(accessToken: access, accessExpiresIn: accessTTL, refreshToken: refresh, refreshExpiresIn: refreshTTL)
    }

    private static func date(_ value: Any?) -> Date? {
        (value as? NSNumber).map { Date(timeIntervalSince1970: $0.doubleValue) }
    }
}
