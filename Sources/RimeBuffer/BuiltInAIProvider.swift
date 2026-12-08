import CryptoKit
import Foundation
import RimesCore

/// 犀术AI on macOS: the signed-in service's built-in AI, kept in the Provider catalog as one
/// profile with a route per offered model. It stores no API key; a request takes the
/// account's access token at the moment it starts.
enum MacBuiltInAI {
    static let displayName = "犀术AI"

    /// The service session, shared by the input method and the `service-account` window,
    /// which are separate processes. The lock file keeps them from refreshing together.
    static let account: ServiceAccount = {
        let root = FileManager.default.homeDirectoryForCurrentUser
            .appendingPathComponent("Library/\(RimesPaths.directoryName)", isDirectory: true)
        try? FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        return ServiceAccount(store: KeychainServiceSecretStore(), platform: "macos",
                              refreshLock: root.appendingPathComponent("service-refresh.lock"))
    }()

    /// A model keeps the same route ID across launches and sign-ins, so a selection made
    /// once still points at it after the catalog entry is rebuilt.
    static func routeID(for model: String) -> UUID {
        var bytes = Array(SHA256.hash(data: Data("xsime-built-in-ai-route\u{0}\(model)".utf8)).prefix(16))
        bytes[6] = (bytes[6] & 0x0F) | 0x50 // a name-based UUID
        bytes[8] = (bytes[8] & 0x3F) | 0x80
        return UUID(uuid: (bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7],
                           bytes[8], bytes[9], bytes[10], bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]))
    }

    static func profile(for offer: ServiceAIOffer) -> AIProviderProfile {
        AIProviderProfile(
            id: BuiltInAI.providerID,
            displayName: displayName,
            baseURL: offer.baseURL,
            routes: offer.models.map { model in
                AIModelRoute(id: routeID(for: model), displayName: model, modelID: model,
                             adapter: .openAIChatCompletions, capabilities: [.textGeneration, .streamingText])
            },
            requiresAPIKey: false
        )
    }

    /// Brings the catalog in line with what the service offers now: adds or updates the
    /// profile, or removes it when signed out or no longer offered. Returns true when the
    /// catalog changed. Nothing is selected here; using it is the user's choice.
    @discardableResult
    static func sync(offer: ServiceAIOffer?,
                     catalogStore: AIProviderProfileCatalogStore = .shared) throws -> Bool {
        let existing = try catalogStore.loadMigratingLegacyOpenAICompatibleIfNeeded()
            .profile(id: BuiltInAI.providerID)
        guard let offer else {
            guard existing != nil else { return false }
            try catalogStore.removeProfile(id: BuiltInAI.providerID)
            return true
        }
        var wanted = try profile(for: offer).validated()
        if let existing {
            wanted.revision = existing.revision
            wanted.isEnabled = existing.isEnabled
            if wanted == existing { return false } // an upsert would bump the revision for nothing
        }
        _ = try catalogStore.upsert(wanted, secretUpdate: .clear)
        return true
    }

    /// What to show when the token for a request cannot be had.
    static func message(for error: Error) -> String {
        if let failure = error as? ServiceError, failure.isUnauthorized {
            return BuiltInAI.message(status: 401, chinese: true) ?? "登录已失效"
        }
        return "无法连接犀术AI 的服务，请稍后再试"
    }
}

/// Cancels a request that is still waiting for its access token, or the request itself once
/// it has started.
final class BuiltInAIDeferredRequest: AITextCancellable {
    private let lock = NSLock()
    private var cancelled = false
    private var inner: (any AITextCancellable)?
    private var task: Task<Void, Never>?

    /// Fetches a token, then calls `start` with it on the main thread. `fail` gets the
    /// message when no token can be had or `start` throws.
    init(account: ServiceAccount = MacBuiltInAI.account,
         start: @escaping (String) throws -> any AITextCancellable,
         fail: @escaping (String) -> Void) {
        // The task keeps this object alive until the request has started or failed: callers
        // are free to drop the cancellable they get back.
        task = Task {
            let outcome: Result<String, Error>
            do { outcome = .success(try await account.accessToken().token) } catch { outcome = .failure(error) }
            await MainActor.run {
                guard !self.isCancelled else { return }
                switch outcome {
                case .success(let token):
                    do { self.adopt(try start(token)) }
                    catch let error as AITextProviderError { fail(error.userFacingMessage) }
                    catch let error as AIProviderProfileStoreError { fail(error.localizedDescription) }
                    catch { fail("Provider 配置不可用") }
                case .failure(let error):
                    fail(MacBuiltInAI.message(for: error))
                }
            }
        }
    }

    private var isCancelled: Bool { lock.withLock { cancelled } }

    private func adopt(_ operation: any AITextCancellable) {
        let stop = lock.withLock { () -> Bool in
            inner = operation
            return cancelled
        }
        if stop { operation.cancel() }
    }

    func cancel() {
        let running = lock.withLock { () -> (any AITextCancellable)? in
            cancelled = true
            return inner
        }
        task?.cancel()
        running?.cancel()
    }
}
