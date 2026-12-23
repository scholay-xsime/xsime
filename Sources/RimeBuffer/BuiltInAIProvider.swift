import Foundation
import RimesCore

/// 犀术AI on macOS: the signed-in service's built-in AI, kept in the Provider catalog as one
/// profile with a single route. It stores no API key; a request takes the
/// account's access token at the moment it starts.
enum MacBuiltInAI {
    static let displayName = "犀术AI"
    /// Under the choice of who guesses in 意识流输入, the one function that sends text by itself.
    static let typingNote = "打的字会自动发给犀术AI，正常内容不保存。"

    /// The service session, shared by the input method and the `service-account` window,
    /// which are separate processes. The lock file keeps them from refreshing together.
    static let account: ServiceAccount = {
        let place = MacServicePlace.current
        try? FileManager.default.createDirectory(at: place.directory, withIntermediateDirectories: true)
        return ServiceAccount(store: MacServiceStore(KeychainServiceSecretStore(service: place.accountItem)), refreshLock: place.refreshLock)
    }()

    /// The one route of the 犀术AI profile. Its ID never changes, so a selection made once
    /// still points at it after the catalog entry is rebuilt.
    static let routeID = UUID(uuidString: "58494D45-0A1A-4B1D-8E00-000000000002")!

    /// The profile shows only the name 犀术AI: which model answers is the service's choice.
    static func profile(for offer: ServiceAIOffer) -> AIProviderProfile {
        AIProviderProfile(
            id: BuiltInAI.providerID,
            displayName: displayName,
            baseURL: offer.baseURL,
            routes: [AIModelRoute(id: routeID, displayName: displayName, modelID: BuiltInAI.model,
                                  adapter: .openAIChatCompletions, capabilities: [.textGeneration, .streamingText])],
            requiresAPIKey: false
        )
    }

    /// Brings the catalog in line with what the service offers now: adds or updates the
    /// profile, or removes it when signed out or no longer offered. Returns true when the
    /// catalog changed. Nothing is selected here: `MacAccount` does that.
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

extension AITextConnectorSelectionStore {
    /// Whether the connector for AI services asks 犀术AI. It need not be the connector in use.
    func asksBuiltInAI(catalogStore: AIProviderProfileCatalogStore = .shared) -> Bool {
        (try? selectedProviderRouteReference(catalogStore: catalogStore))?.profileID == BuiltInAI.providerID
    }
}

/// Cancels a request that is still waiting for its access token, or the request itself once
/// it has started.
final class BuiltInAIDeferredRequest: AITextCancellable {
    private let lock = NSLock()
    private var cancelled = false
    private var inner: (any AITextCancellable)?
    private var task: Task<Void, Never>?

    /// Fetches a token, then calls `start` with it on the main thread, and with whether the
    /// service can be told where a text comes from. `fail` gets the message when no token can
    /// be had or `start` throws.
    init(account: ServiceAccount = MacBuiltInAI.account,
         start: @escaping (_ token: String, _ takesSource: Bool) throws -> any AITextCancellable,
         fail: @escaping (String) -> Void) {
        // The task keeps this object alive until the request has started or failed: callers
        // are free to drop the cancellable they get back.
        task = Task {
            let outcome: Result<String, Error>
            do { outcome = .success(try await account.accessToken().token) } catch { outcome = .failure(error) }
            // That came with the choice to improve the answers. A service from before it would
            // hand the word on to its model.
            let takesSource = await account.credentials()?.improvement != nil
            await MainActor.run {
                guard !self.isCancelled else { return }
                switch outcome {
                case .success(let token):
                    do { self.adopt(try start(token, takesSource)) }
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

extension AITextProviderBlock {
    /// What stands in a block whose text was taken back.
    static let takenBack = "…"
}

extension DerivedBufferWorkspace {
    /// The rail as the workbench shows it. Of an answer that was taken back only the reason is
    /// left, which the rail then has room for.
    var shownSnapshot: TranslationRailSnapshot {
        let rail = railSnapshot
        func isGone(_ block: TranslationOutputBlock) -> Bool { block.text == AITextProviderBlock.takenBack }
        guard rail.phase == .failed, rail.outputBlocks.contains(where: isGone) else { return rail }
        let rows = rail.outputRows.filter { !$0.blocks.allSatisfy(isGone) }
        return TranslationRailSnapshot(
            sourceText: rail.sourceText, sourceSelected: rail.sourceSelected, showsSourceRail: rail.showsSourceRail, sourceRailPinned: rail.sourceRailPinned,
            outputBlocks: rail.outputBlocks.filter { !isGone($0) }, outputRows: rows.isEmpty ? nil : rows, outputRowsAreIndependent: rail.outputRowsAreIndependent,
            phase: rail.phase, message: rail.message, transientThought: rail.transientThought, sourceRole: rail.sourceRole, targetRole: rail.targetRole,
            sourceEmptyText: rail.sourceEmptyText, targetEmptyText: rail.targetEmptyText, waitingText: rail.waitingText,
            processingText: rail.processingText, updatingText: rail.updatingText)
    }
}

/// One 犀术AI request. The service is asked in the messages format: the request is built as
/// for any provider, then turned into that format, and the answer is read with RimesCore's
/// decoder for it. Events and the result are the same as any provider's.
final class BuiltInAIMessagesOperation: AITextCancellable {
    private let lock = NSLock()
    private var settled = false
    /// The blocks of the answer that have been shown while it was arriving.
    private var shown = Set<Int>()
    private var task: Task<Void, Never>?
    private let onEvent: (AITextProviderEvent) -> Void
    private let completion: (Result<[AITextProviderBlock], AITextProviderError>) -> Void
    /// Words a refusal of the service, which can take one more question to it.
    typealias Explain = @Sendable (ServiceError) async -> String

    /// `chatRequest` is what the chat-format builder made for this request. With `whileTyping` the
    /// service is told that the text was sent by itself: then it does not keep it.
    static func request(from chatRequest: URLRequest, whileTyping: Bool) throws -> URLRequest {
        guard let data = chatRequest.httpBody,
              let chat = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let url = chatRequest.url, url.path.hasSuffix("/chat/completions") else {
            throw AITextProviderError.invalidConfiguration("犀术AI 的请求无法生成")
        }
        var request = chatRequest
        request.url = url.deletingLastPathComponent().deletingLastPathComponent()
            .appendingPathComponent(AIWireFormat.messages.resource)
        var body = AIMessagesFormat.body(fromChat: chat)
        if whileTyping { body["request_source"] = "typing" }
        request.httpBody = try JSONSerialization.data(withJSONObject: body)
        return request
    }

    init(request: URLRequest,
         outputContract: AITextProviderOutputContract,
         maximumAlternativeGuessCount: Int,
         sessionConfiguration: URLSessionConfiguration,
         explain: @escaping Explain,
         onEvent: @escaping (AITextProviderEvent) -> Void,
         completion: @escaping (Result<[AITextProviderBlock], AITextProviderError>) -> Void) {
        self.onEvent = onEvent
        self.completion = completion
        let limit = min(max(maximumAlternativeGuessCount, 1), AITextProviderRequest.maximumSupportedAlternativeGuessCount)
        nonisolated(unsafe) let configuration = sessionConfiguration
        let client = AIClient(configuration: { configuration })
        // The task keeps this operation alive until it settles.
        task = Task {
            self.emit(.activity(AITextProviderActivity(kind: .launching, message: "正在连接犀术AI")))
            do {
                let text = try await client.generate(request, explained: true) { text, reasoning in
                    self.progress(text: text, reasoning: reasoning, outputContract: outputContract, limit: limit)
                }
                self.emit(.activity(AITextProviderActivity(kind: .validating, message: "模型已完成，正在校验")))
                switch outputContract {
                case .semanticBlocks:
                    self.settle(.success(try AITextResultDecoder.decodeFinalText(text)))
                case .alternativeGuesses:
                    self.settle(.success(try AITextResultDecoder.decodeAlternativeGuesses(text, maximumCount: limit)))
                }
            } catch let refusal as ServiceError {
                if refusal.isContentRefused { self.takeBack() }
                self.settle(.failure(.invalidConfiguration(await explain(refusal))))
            } catch {
                self.settle(.failure(Self.failure(error)))
            }
        }
    }

    private func progress(text: String, reasoning: String, outputContract: AITextProviderOutputContract, limit: Int) {
        guard !text.isEmpty else {
            if !reasoning.isEmpty { emit(.activity(AITextProviderActivity(kind: .reasoning, message: "模型正在思考"))) }
            return
        }
        emit(.activity(AITextProviderActivity(kind: .composing, message: "犀术AI 正在流式返回")))
        for block in AITextProviderStreamingOutput.blocks(from: text, outputContract: outputContract,
                                                         maximumAlternativeGuessCount: limit) {
            _ = lock.withLock { shown.insert(block.index) }
            emit(.blockSnapshot(block))
        }
    }

    /// The service's review can stop an answer on its way. What was shown of it must not stay.
    /// Most of the Mac clears an answer that failed; consciousness-stream input leaves it standing
    /// and goes on from it. A block cannot be removed by its connector, only be overwritten.
    private func takeBack() {
        for index in lock.withLock({ shown }).sorted() {
            emit(.blockSnapshot(AITextProviderBlock(index: index, text: AITextProviderBlock.takenBack, title: nil)))
        }
    }

    private static func failure(_ error: Error) -> AITextProviderError {
        switch error {
        case let error as AITextProviderError: return error
        case is CancellationError: return .cancelled
        case let error as URLError where error.code == .cancelled: return .cancelled
        case let error as URLError where error.code == .timedOut: return .timedOut
        case CoreError.tooLarge: return .resultTooLarge
        case CoreError.incomplete: return .invalidResult
        default: return .failed
        }
    }

    private var isSettled: Bool { lock.withLock { settled } }

    private func emit(_ event: AITextProviderEvent) {
        guard !isSettled else { return }
        onEvent(event)
    }

    private func settle(_ result: Result<[AITextProviderBlock], AITextProviderError>) {
        let first = lock.withLock { () -> Bool in
            defer { settled = true }
            return !settled
        }
        if first { completion(result) }
    }

    func cancel() {
        task?.cancel()
        settle(.failure(.cancelled))
    }
}
