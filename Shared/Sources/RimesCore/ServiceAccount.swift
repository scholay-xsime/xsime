import Foundation
import Security

/// Where device keys and session tokens are kept. Nothing stored here is synced or exported.
public protocol ServiceSecretStore: Sendable {
    func read(_ key: String) throws -> Data?
    func write(_ data: Data, key: String) throws
    func delete(_ key: String) throws
}

/// Keychain-backed store. Items stay on this device and are readable only while it is unlocked.
public struct KeychainServiceSecretStore: ServiceSecretStore {
    let service: String
    let accessGroup: String?

    /// `accessGroup` shares the items between an app and its extensions (iOS).
    public init(service: String = "org.scholay.rimes.service", accessGroup: String? = nil) {
        self.service = service
        self.accessGroup = accessGroup
    }

    private func query(_ key: String) -> [String: Any] {
        var q: [String: Any] = [kSecClass as String: kSecClassGenericPassword,
                                kSecAttrService as String: service, kSecAttrAccount as String: key]
        if let accessGroup { q[kSecAttrAccessGroup as String] = accessGroup }
        return q
    }

    private func check(_ status: OSStatus) throws {
        guard status == errSecSuccess else { throw NSError(domain: NSOSStatusErrorDomain, code: Int(status)) }
    }

    public func read(_ key: String) throws -> Data? {
        var q = query(key)
        q[kSecReturnData as String] = true
        q[kSecMatchLimit as String] = kSecMatchLimitOne
        var out: CFTypeRef?
        let status = SecItemCopyMatching(q as CFDictionary, &out)
        if status == errSecItemNotFound { return nil }
        try check(status)
        return out as? Data
    }

    public func write(_ data: Data, key: String) throws {
        let status = SecItemUpdate(query(key) as CFDictionary, [kSecValueData as String: data] as CFDictionary)
        if status == errSecItemNotFound {
            var q = query(key)
            q[kSecValueData as String] = data
            q[kSecAttrAccessible as String] = kSecAttrAccessibleWhenUnlockedThisDeviceOnly
            try check(SecItemAdd(q as CFDictionary, nil))
        } else {
            try check(status)
        }
    }

    public func delete(_ key: String) throws {
        let status = SecItemDelete(query(key) as CFDictionary)
        if status != errSecItemNotFound { try check(status) }
    }
}

/// A signed-in session as persisted on the device.
public struct ServiceCredentials: Codable, Equatable, Sendable {
    public var address: String
    public var accountID: String
    public var deviceID: String
    public var email: String
    public var accessToken: String
    public var accessExpiresAt: Date
    public var refreshToken: String
    public var refreshExpiresAt: Date
}

struct StoredDevice: Codable {
    var keys: Data
    var seq: UInt64
    var name: String
}

/// Owns this device's identity and its session with one service: sign-in, token refresh and
/// sign-out. Accounts are optional; nothing here runs unless the user signs in.
public actor ServiceAccount {
    static let deviceKey = "device"
    static let credentialsKey = "credentials"
    /// Refresh this long before the access token expires.
    static let refreshMargin: TimeInterval = 60

    private let store: ServiceSecretStore
    private let transport: ServiceTransport
    private let platform: String
    private let now: @Sendable () -> Date
    private var cached: ServiceCredentials?
    private var refreshing: Task<ServiceCredentials, Error>?
    private let refreshLock: URL?

    /// `refreshLock` is a file both the app and the keyboard extension can open. Holding a lock
    /// on it while refreshing keeps the two from presenting the same refresh token at once,
    /// which the service treats as theft and answers by ending the session.
    public init(store: ServiceSecretStore, platform: String,
                transport: ServiceTransport = URLSessionServiceTransport(),
                refreshLock: URL? = nil,
                now: @escaping @Sendable () -> Date = Date.init) {
        self.refreshLock = refreshLock
        self.store = store
        self.platform = platform
        self.transport = transport
        self.now = now
    }

    // MARK: Device identity

    /// Loads this device's keys, creating them on first use. A changed name bumps the record's
    /// sequence number, as receivers reject records that go backwards.
    func device(named name: String) throws -> (DeviceKeys, DeviceRecord) {
        var stored: StoredDevice
        if let data = try store.read(Self.deviceKey) {
            stored = try JSONDecoder().decode(StoredDevice.self, from: data)
        } else {
            stored = StoredDevice(keys: DeviceKeys().serialized, seq: 1, name: name)
            try store.write(try JSONEncoder().encode(stored), key: Self.deviceKey)
        }
        if stored.name != name {
            stored.seq += 1
            stored.name = name
            try store.write(try JSONEncoder().encode(stored), key: Self.deviceKey)
        }
        let keys = try DeviceKeys(serialized: stored.keys)
        return (keys, keys.record(seq: stored.seq, platform: platform, name: name))
    }

    /// This device's ID, or nil if it has never created keys.
    public func deviceID() -> String? {
        guard let data = try? store.read(Self.deviceKey),
              let stored = try? JSONDecoder().decode(StoredDevice.self, from: data),
              let keys = try? DeviceKeys(serialized: stored.keys) else { return nil }
        return keys.deviceID
    }

    // MARK: Session state

    /// The stored session, or nil when signed out. Always re-read: another process sharing the
    /// store (the keyboard extension, or the app) may have refreshed or signed out.
    public func credentials() -> ServiceCredentials? {
        guard let data = try? store.read(Self.credentialsKey) else {
            cached = nil
            return nil
        }
        cached = try? JSONDecoder().decode(ServiceCredentials.self, from: data)
        return cached
    }

    private func save(_ credentials: ServiceCredentials?) throws {
        if let credentials {
            try store.write(try JSONEncoder().encode(credentials), key: Self.credentialsKey)
        } else {
            try store.delete(Self.credentialsKey)
        }
        cached = credentials
    }

    private func apply(_ tokens: ServiceTokens, to base: ServiceCredentials) -> ServiceCredentials {
        var out = base
        let at = now()
        out.accessToken = tokens.accessToken
        out.accessExpiresAt = at.addingTimeInterval(TimeInterval(tokens.accessExpiresIn))
        out.refreshToken = tokens.refreshToken
        out.refreshExpiresAt = at.addingTimeInterval(TimeInterval(tokens.refreshExpiresIn))
        return out
    }

    // MARK: Sign-in

    /// Checks the service and emails a sign-in code.
    public func startSignIn(address: String, email: String) async throws -> ServiceLoginChallenge {
        let client = try ServiceClient(address: address, transport: transport)
        guard try await client.discovery().isEnabled("account") else { throw ServiceError.unsupported }
        return try await client.startLogin(email: email)
    }

    /// Finishes sign-in with the emailed code and stores the session.
    @discardableResult
    public func completeSignIn(address: String, challenge: ServiceLoginChallenge, code: String, deviceName: String) async throws -> ServiceLogin {
        let client = try ServiceClient(address: address, transport: transport)
        let (keys, record) = try device(named: deviceName)
        let login = try await client.completeLogin(challenge, code: code.trimmingCharacters(in: .whitespaces), keys: keys, record: record)
        let empty = ServiceCredentials(address: client.origin, accountID: login.accountID, deviceID: login.deviceID,
                                       email: challenge.email, accessToken: "", accessExpiresAt: now(),
                                       refreshToken: "", refreshExpiresAt: now())
        try save(apply(login.tokens, to: empty))
        return login
    }

    // MARK: Authorized calls

    private func refreshed(from stale: ServiceCredentials) async throws -> ServiceCredentials {
        if let refreshing { return try await refreshing.value }
        let task = Task { () throws -> ServiceCredentials in
            let lock = await Self.acquire(self.refreshLock)
            defer { if let lock { flock(lock, LOCK_UN); close(lock) } }
            // Another process may already have rotated the tokens. Reusing a rotated refresh
            // token ends the session on the server, so adopt the stored ones instead.
            if let stored = self.credentials(), stored.refreshToken != stale.refreshToken { return stored }
            let client = try ServiceClient(address: stale.address, transport: self.transport)
            do {
                let next = self.apply(try await client.refresh(refreshToken: stale.refreshToken), to: stale)
                try self.save(next)
                return next
            } catch let error as ServiceError where error.isUnauthorized {
                try? self.save(nil)
                throw error
            }
        }
        refreshing = task
        defer { refreshing = nil }
        return try await task.value
    }

    /// Waits for the cross-process refresh lock. Best effort: when the file cannot be opened
    /// (a keyboard without Full Access) or the wait runs out, the refresh goes ahead unlocked.
    private static func acquire(_ url: URL?) async -> Int32? {
        guard let url else { return nil }
        let fd = open(url.path, O_CREAT | O_RDWR, 0o600)
        guard fd >= 0 else { return nil }
        for _ in 0..<100 {
            if flock(fd, LOCK_EX | LOCK_NB) == 0 { return fd }
            try? await Task.sleep(nanoseconds: 100_000_000)
        }
        close(fd)
        return nil
    }

    /// A valid access token for a request made outside `ServiceClient`, refreshed first when
    /// it is about to expire.
    public func accessToken() async throws -> (token: String, expiresAt: Date) {
        guard var current = credentials() else {
            throw ServiceError(status: 401, code: "signed_out", message: "")
        }
        if current.accessExpiresAt.timeIntervalSince(now()) < Self.refreshMargin {
            current = try await refreshed(from: current)
        }
        return (current.accessToken, current.accessExpiresAt)
    }

    /// The built-in AI the signed-in service offers, or nil when it has none.
    public func builtInAI() async throws -> ServiceAIOffer? {
        guard let current = credentials() else { return nil }
        let client = try ServiceClient(address: current.address, transport: transport)
        guard let module = try await client.discovery().modules["ai"], module.enabled,
              let path = module.basePath, path.hasPrefix("/"), let models = module.models, !models.isEmpty
        else { return nil }
        return ServiceAIOffer(baseURL: client.origin + path, models: models)
    }

    /// Runs `operation` with a valid access token, refreshing it first when it is about to
    /// expire and once more if the service rejects it. Throws a 401 `ServiceError` when the
    /// session is gone; the stored session is cleared in that case.
    public func authorized<T: Sendable>(_ operation: @Sendable (ServiceClient, String) async throws -> T) async throws -> T {
        guard var current = credentials() else {
            throw ServiceError(status: 401, code: "signed_out", message: "")
        }
        if current.accessExpiresAt.timeIntervalSince(now()) < Self.refreshMargin {
            current = try await refreshed(from: current)
        }
        let client = try ServiceClient(address: current.address, transport: transport)
        do {
            return try await operation(client, current.accessToken)
        } catch let error as ServiceError where error.isUnauthorized {
            current = try await refreshed(from: current)
            return try await operation(client, current.accessToken)
        }
    }

    // MARK: Sign-out and deletion

    /// Signs this device out. The local session is cleared even if the service is unreachable.
    public func signOut() async {
        if let current = credentials(), let client = try? ServiceClient(address: current.address, transport: transport) {
            try? await client.logout(token: current.accessToken)
        }
        try? save(nil)
    }

    /// Confirms account deletion. The service signs every device out, so the local session is cleared.
    public func confirmDeletion(challengeID: String, code: String) async throws -> Date {
        let at = try await authorized { client, token in
            try await client.confirmDeletion(challengeID: challengeID, code: code.trimmingCharacters(in: .whitespaces), token: token)
        }
        try? save(nil)
        return at
    }
}
