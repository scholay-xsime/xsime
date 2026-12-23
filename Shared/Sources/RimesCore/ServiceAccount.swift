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
    public var email: String
    public var accessToken: String
    public var accessExpiresAt: Date
    public var refreshToken: String
    /// The platforms the account is linked to. Absent in sessions stored before these existed.
    public var identities: [ServiceIdentity]?
    /// What the service's owner has granted the account, as the service last said. Absent for
    /// an ordinary account and in sessions stored before memberships existed.
    public var membership: ServiceMembership?
    /// Whether its owner lets the service keep conversations to improve the answers. Absent where
    /// the service does not offer the choice.
    public var improvement: ServiceImprovement?

    /// An account without an address has no password either: its owner signs in through a
    /// platform, and the service deletes it only from its own page.
    public var hasPassword: Bool { !email.isEmpty }

    /// What to call the account on screen: its address, or who it is on its platform.
    public var displayName: String {
        if !email.isEmpty { return email }
        guard let identity = identities?.first else { return "" }
        return identity.label.isEmpty ? identity.platformName : "\(identity.platformName) · \(identity.label)"
    }
}

/// What the signed-in service's AI offers the account now.
public struct ServiceAIStatus: Equatable, Sendable {
    /// Nil when the service has no AI for this account: it is switched off, or it allows the
    /// account no requests at all.
    public var offer: ServiceAIOffer?
    public var allowance: ServiceAIAllowance?
    public var model: ServiceAIModelNotice?
}

/// Owns this device's session with one service: sign-in, token refresh and sign-out.
/// Accounts are optional; nothing here runs unless the user signs in.
public actor ServiceAccount {
    static let credentialsKey = "site-credentials"
    /// Why the service ended the last sign-in on this device.
    static let endingKey = "site-ending"
    /// Refresh this long before the access token expires.
    static let refreshMargin: TimeInterval = 60

    private let store: ServiceSecretStore
    private let transport: ServiceTransport
    let now: @Sendable () -> Date
    private var cached: ServiceCredentials?
    private var refreshing: Task<ServiceCredentials, Error>?
    /// How often the account's choice was changed from here, to tell an older answer by.
    private var choices = 0
    private let refreshLock: URL?
    private let patience: TimeInterval
    private let backgroundTime: BackgroundTime

    /// `refreshLock` is a file both the app and the keyboard extension can open. Holding a lock
    /// on it while refreshing keeps the two from presenting the same refresh token at once,
    /// which the service treats as theft and answers by ending the session. `patience` is how
    /// long to wait for the other one. `backgroundTime` is how this process asks not to be
    /// suspended meanwhile.
    public init(store: ServiceSecretStore,
                transport: ServiceTransport = URLSessionServiceTransport(),
                refreshLock: URL? = nil,
                patience: TimeInterval = 10,
                backgroundTime: BackgroundTime = .unlimited,
                now: @escaping @Sendable () -> Date = Date.init) {
        self.refreshLock = refreshLock
        self.patience = patience
        self.backgroundTime = backgroundTime
        self.store = store
        self.transport = transport
        self.now = now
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

    /// False when the store itself cannot be read now, as while the device is locked. Nothing
    /// is known of the session then, and it must not be taken for a signed-out one.
    public func isReadable() -> Bool {
        do { _ = try store.read(Self.credentialsKey); return true } catch { return false }
    }

    private func save(_ credentials: ServiceCredentials?) throws {
        if let credentials {
            try store.write(try JSONEncoder().encode(credentials), key: Self.credentialsKey)
        } else {
            try store.delete(Self.credentialsKey)
        }
        cached = credentials
    }

    private func credentials(_ tokens: ServiceTokens, address: String) -> ServiceCredentials {
        ServiceCredentials(address: address, email: tokens.account.email, accessToken: tokens.accessToken,
                           accessExpiresAt: now().addingTimeInterval(TimeInterval(tokens.expiresIn)),
                           refreshToken: tokens.refreshToken,
                           identities: tokens.account.identities.isEmpty ? nil : tokens.account.identities,
                           membership: tokens.account.membership, improvement: tokens.account.improvement)
    }

    // MARK: Sign-in

    /// Starts a sign-in: the caller opens `url` in the system browser and brings back the
    /// address the page answers with. Nothing is sent or stored yet.
    public func beginSignIn(address: String) throws -> ServiceSignInRequest {
        try ServiceClient(address: address, transport: transport).signInRequest()
    }

    /// Finishes a sign-in with the address the browser came back with, and stores the session.
    @discardableResult
    public func completeSignIn(_ request: ServiceSignInRequest, callback: URL, deviceName: String?) async throws -> ServiceCredentials {
        let code = try ServiceClient.code(from: callback, for: request)
        let client = try ServiceClient(address: request.address, transport: transport)
        let next = credentials(try await client.exchange(code: code, for: request, deviceName: deviceName), address: client.origin)
        try save(next)
        try? store.delete(Self.endingKey)
        return next
    }

    /// Why the service ended the sign-in that was here, until there is a new one or the user
    /// signs out. The keyboard is often the one that is told, and the app has the page to say it on.
    public func ending() -> ServiceError? {
        guard let data = try? store.read(Self.endingKey), let ending = try? JSONDecoder().decode(Ending.self, from: data) else { return nil }
        return ServiceError(status: 401, code: ending.code, message: "", reason: ending.reason)
    }

    private struct Ending: Codable {
        var code: String
        var reason: String?
    }

    // MARK: Authorized calls

    private func refreshed(from stale: ServiceCredentials) async throws -> ServiceCredentials {
        if let refreshing { return try await refreshing.value }
        let task = Task { () throws -> ServiceCredentials in
            do {
                return try await self.inTurn("Refresh the sign-in") { _ in try await self.trade(stale) }
            } catch let error as ServiceError where error == .refreshBusy {
                // The other process may have stored its answer by now.
                guard let stored = self.credentials(), stored.refreshToken != stale.refreshToken else { throw error }
                return stored
            }
        }
        refreshing = task
        defer { refreshing = nil }
        return try await task.value
    }

    /// Trades the refresh token for a new pair and stores it. Only ever run in turn.
    private func trade(_ stale: ServiceCredentials) async throws -> ServiceCredentials {
        // Another process may already have rotated the tokens. Reusing a rotated refresh
        // token ends the session on the server, so adopt the stored ones instead.
        guard let stored = credentials() else { throw ServiceError.signedOut }
        if stored.refreshToken != stale.refreshToken { return stored }
        let client = try ServiceClient(address: stale.address, transport: transport)
        let tokens: ServiceTokens
        do {
            tokens = try await client.refresh(refreshToken: stale.refreshToken)
        } catch let error as ServiceError where error.endsSession {
            // The service has ended this sign-in. A failure of any other kind (no network,
            // too many requests, a fault at the service) leaves the session in place.
            if credentials()?.refreshToken == stale.refreshToken {
                try? save(nil)
                try? store.write(JSONEncoder().encode(Ending(code: error.code, reason: error.reason)), key: Self.endingKey)
            }
            throw ServiceError(status: 401, code: error.code, message: error.message, reason: error.reason)
        }
        // Signing out, or in again, waits for no turn. What it left meanwhile stands.
        guard let current = credentials() else { throw ServiceError.signedOut }
        guard current.refreshToken == stale.refreshToken else { return current }
        var next = credentials(tokens, address: stale.address)
        // An answer that leaves the choice out does not take it back: `me` says whether it is still offered.
        if next.improvement == nil { next.improvement = current.improvement }
        try save(next)
        return next
    }

    /// Whose turn it is to change the stored session.
    private enum Turn {
        /// This process has the lock on the shared file.
        case held(Int32)
        /// No file was given: there is no other process.
        case alone
        /// The file cannot be opened, as by a keyboard without Full Access.
        case unguarded

        func end() {
            guard case .held(let file) = self else { return }
            flock(file, LOCK_UN)
            close(file)
        }
    }

    /// Waits until no other process is changing the session. Going ahead when that takes too long
    /// would show the service one refresh token twice and end the sign-in, so it throws instead.
    private func turn() async throws -> Turn {
        guard let refreshLock else { return .alone }
        let file = open(refreshLock.path, O_CREAT | O_RDWR | O_CLOEXEC, 0o600)
        guard file >= 0 else { return .unguarded }
        for attempt in 0...Int(max(patience, 0) * 10) {
            if attempt > 0 {
                do { try await Task.sleep(nanoseconds: 100_000_000) } catch { close(file); throw error }
            }
            if flock(file, LOCK_EX | LOCK_NB) == 0 { return .held(file) }
        }
        close(file)
        throw ServiceError.refreshBusy
    }

    /// Runs `work` while no other process changes the session, and in time asked of the system: it
    /// is not suspended with the lock, nor between an answer and storing it. `isGuarded` is
    /// false when another process might be at it all the same. Throws `ServiceError.refreshBusy`
    /// when there was no turn to have or the time ran out; the session is then as it was.
    private func inTurn<T: Sendable>(_ reason: String, _ work: @escaping @Sendable (_ isGuarded: Bool) async throws -> T) async throws -> T {
        do {
            return try await backgroundTime.run(reason) {
                let turn = try await self.turn()
                defer { turn.end() }
                // Nothing is asked of the service when there is no time to store its answer.
                try Task.checkCancellation()
                if case .unguarded = turn { return try await work(false) }
                return try await work(true)
            }
        } catch where error is CancellationError || (error as? URLError)?.code == .cancelled {
            throw ServiceError.refreshBusy
        }
    }

    /// A valid access token for a request made outside `ServiceClient`, refreshed first when
    /// it is about to expire.
    public func accessToken() async throws -> (token: String, expiresAt: Date) {
        guard var current = credentials() else { throw ServiceError.signedOut }
        if current.accessExpiresAt.timeIntervalSince(now()) < Self.refreshMargin {
            current = try await refreshed(from: current)
        }
        return (current.accessToken, current.accessExpiresAt)
    }

    /// Runs `operation` with a valid access token, refreshing it first when it is about to
    /// expire and once more if the service rejects it. Throws a 401 `ServiceError` when the
    /// session is gone; the stored session is cleared in that case.
    public func authorized<T: Sendable>(_ operation: @Sendable (ServiceClient, String) async throws -> T) async throws -> T {
        guard var current = credentials() else { throw ServiceError.signedOut }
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

    /// The built-in AI the signed-in service offers this account, and the requests it has left.
    /// A service whose AI is switched off answers 403: that is "no AI", not a failure.
    public func aiStatus() async throws -> ServiceAIStatus {
        do {
            return try await authorized { client, token in
                let session = try await client.aiSession(token: token)
                guard session.signedIn else { return ServiceAIStatus() }
                // An allowance of nothing is kept, so the account page can say why there is no AI.
                return ServiceAIStatus(offer: session.allowance.limit > 0 ? ServiceAIOffer(baseURL: client.aiBaseURL) : nil,
                                       allowance: session.allowance, model: session.model)
            }
        } catch let error as ServiceError where error.status == 403 || error.status == 404 {
            return ServiceAIStatus()
        }
    }

    /// Asks the service how it knows the account now and stores the answer: an address, a
    /// platform or a membership can come or go at the service without this device trading
    /// tokens. Returns the session as stored afterwards.
    ///
    /// A site that does not serve the route, or answers it with something this build cannot
    /// read, changes nothing and is not an error: what the last token answer said stands. A
    /// sign-in the service has ended throws a 401 `ServiceError`. Being unable to reach the
    /// service throws what the transport reports.
    @discardableResult
    public func refreshAccount() async throws -> ServiceCredentials {
        let asked = choices
        var answer: ServiceAccountInfo
        do {
            answer = try await authorized { client, token in try await client.account(token: token) }
        } catch let error as ServiceError where !error.isUnauthorized {
            guard let known = credentials() else { throw ServiceError.signedOut }
            return known
        }
        guard let known = credentials() else { throw ServiceError.signedOut }
        // Chosen here while this answer was on its way: it may be from before.
        if asked != choices { answer.improvement = known.improvement }
        let info = answer
        func differs(_ stored: ServiceCredentials) -> Bool {
            stored.email != info.email || (stored.identities ?? []) != info.identities || stored.membership != info.membership
                || stored.improvement != info.improvement
        }
        guard differs(known) else { return known }
        return try await amend { current in
            current.email = info.email
            current.identities = info.identities.isEmpty ? nil : info.identities
            current.membership = info.membership
            current.improvement = info.improvement
        }
    }

    /// Writes something the service said of the account into the stored session, and returns the
    /// session as it is stored then.
    private func amend(_ change: @escaping @Sendable (inout ServiceCredentials) -> Void) async throws -> ServiceCredentials {
        do {
            return try await inTurn("Store the account") { isGuarded in try await self.adopt(change, isGuarded: isGuarded) }
        } catch let error as ServiceError where error == .refreshBusy {
            // Not written this time. The service is asked again before long.
            guard let current = credentials() else { throw ServiceError.signedOut }
            return current
        }
    }

    /// Read again in turn, and written only then: tokens another process has just traded must not
    /// be put back as they were before.
    private func adopt(_ change: @Sendable (inout ServiceCredentials) -> Void, isGuarded: Bool) throws -> ServiceCredentials {
        guard var current = credentials() else { throw ServiceError.signedOut }
        guard isGuarded else { return current }
        change(&current)
        try save(current)
        return current
    }

    /// Says for the account whether the service may keep conversations to improve the answers, and
    /// stores the choice. Taking it back also has the service delete what it kept for this. A
    /// failure to reach the service leaves the choice as it was here; whether it was made there
    /// all the same, `refreshAccount` tells.
    public func setImprovement(_ agree: Bool) async throws -> ServiceImprovement {
        let choice = try await authorized { client, token in
            try await client.setImprovement(agree, notice: BuiltInAI.consentTerms, token: token)
        }
        choices += 1
        // The service has it. Where it cannot be written here now, the next look at the account brings it.
        _ = try? await amend { $0.improvement = choice }
        return choice
    }

    /// Asks the service whether this sign-in still stands, by trading the refresh token for a
    /// new pair. Throws a 401 `ServiceError`, with the stored session cleared, when the service
    /// has ended it (the account was deleted on the site's page, say). Any other failure
    /// leaves the session as it was.
    public func checkSession() async throws {
        guard let current = credentials() else { throw ServiceError.signedOut }
        _ = try await refreshed(from: current)
    }

    // MARK: Deleting the account

    /// Deletes the account at the service, then forgets the session here. A wrong password
    /// (`account_wrong_password`) or a failure to reach the service leaves everything as it was.
    /// Data on this device is not touched.
    public func deleteAccount(password: String) async throws {
        try await authorized { client, token in try await client.deleteAccount(token: token, password: password) }
        forget()
    }

    /// Forgets the sign-in because the user is done with it, not because the service ended it.
    func forget() {
        try? save(nil)
        try? store.delete(Self.endingKey)
    }

    // MARK: Sign-out

    /// Signs this device out. The local session is cleared even if the service is unreachable.
    public func signOut() async {
        if let current = credentials(), let client = try? ServiceClient(address: current.address, transport: transport) {
            try? await client.revoke(refreshToken: current.refreshToken)
        }
        forget()
    }
}
