import Foundation
import RimesCore

/// Where this Mac's sign-in is kept: in the login keychain, together with a digest of the
/// machine it was made on.
///
/// The login keychain is a file. Migration Assistant takes it to a new Mac, with a sign-in that
/// goes on being used on the old one. A refresh token is good once, so the first request of the
/// copy would end the sign-in on both. A copy is therefore deleted before anything reads it. The
/// service is not told: where it was made, the sign-in is still good.
final class MacServiceStore: ServiceSecretStore, @unchecked Sendable {
    /// This Mac cannot be told from another one now. What is stored may be its own or a copy, so
    /// it is neither used nor deleted.
    struct UnknownMachine: Error {}

    private static let hostKey = "site-host"
    /// What `ServiceAccount` keeps. The sign-in comes first.
    private static let accountKeys = ["site-credentials", "site-ending"]

    private let base: ServiceSecretStore
    private let host: @Sendable () -> Data?
    private let lock = NSLock()
    /// This Mac, once what is stored has been checked against it.
    private var machine: Data?

    init(_ base: ServiceSecretStore, host: @escaping @Sendable () -> Data? = { DeviceHost.digest() }) {
        self.base = base
        self.host = host
    }

    /// Once is enough: a process does not move to another machine.
    @discardableResult
    private func check() throws -> Data {
        if let machine { return machine }
        guard let host = host(), !host.isEmpty else { throw UnknownMachine() }
        if let made = try base.read(Self.hostKey) {
            if made != host {
                // The mark goes last. Should one of these fail, the rest is still known for a copy.
                for key in Self.accountKeys { try base.delete(key) }
                try base.delete(Self.hostKey)
            }
        } else if try base.read(Self.accountKeys[0]) != nil {
            // From a version that did not write it down.
            try base.write(host, key: Self.hostKey)
        }
        machine = host
        return host
    }

    func read(_ key: String) throws -> Data? {
        lock.lock()
        defer { lock.unlock() }
        try check()
        return try base.read(key)
    }

    func write(_ data: Data, key: String) throws {
        lock.lock()
        defer { lock.unlock() }
        let host = try check()
        // First, so that no sign-in is ever there without it.
        if try base.read(Self.hostKey) != host { try base.write(host, key: Self.hostKey) }
        try base.write(data, key: key)
    }

    func delete(_ key: String) throws {
        lock.lock()
        defer { lock.unlock() }
        try check()
        try base.delete(key)
        if key == Self.accountKeys[0] { try base.delete(Self.hostKey) }
    }
}
