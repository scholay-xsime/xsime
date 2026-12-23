import Foundation
#if KEYBOARD_LAYOUT_TESTS
@testable import RIMES
#endif
import RimesCore

/// 犀术AI in the Buffer: one request per explicit Run tap, like `AITextPlugin`, but made as the
/// signed-in account. There is no key to pass in: the account's token is fetched, and replaced
/// when the service no longer takes it, as part of the run. When the service turns the request
/// down the user is told its reason, not only that it failed.
@MainActor final class BuiltInAIPlugin: BufferPlugin {
    let descriptor: BufferPluginDescriptor
    private let account: ServiceAccount
    private let provider: ProviderConfiguration
    private let consent: String
    private let instruction: String
    private let thinking: AIThinking
    /// Turns the finished reply into the blocks to send (e.g. one fixed-width row per line).
    private let shape: ((String) -> [String])?

    init(id: String, title: String, account: ServiceAccount, provider: ProviderConfiguration, consent: String, instruction: String,
         thinking: AIThinking = .minimal, shape: ((String) -> [String])? = nil) {
        self.account = account; self.provider = provider; self.consent = consent
        self.instruction = instruction; self.thinking = thinking; self.shape = shape
        descriptor = .init(id: id, title: title, realtime: false)
    }

    func availability(for request: BufferPluginRequest) async -> BufferPluginAvailability { .ready }

    func execute(_ request: BufferPluginRequest, preview: @escaping @MainActor (String) -> Void) async throws -> BufferPluginResult {
        let provider = provider, consent = consent, instruction = instruction, thinking = thinking, source = request.source
        // This level's spellings in order, starting from the one the service accepted before.
        let count = thinking.attempts(model: provider.model).count
        let memory = "ai.thinking.v2.\(consent)|\(provider.model)|\(thinking.rawValue)"
        let remembered = min(max(0, UserDefaults.standard.integer(forKey: memory)), count - 1)
        for index in remembered..<count {
            do {
                let text = try await account.askAI(request: { token in
                    try AIRequest.make(provider: provider, key: token, source: source, instruction: instruction, consent: consent,
                                       extra: thinking.attempts(model: provider.model)[index])
                }, progress: { text, reasoning in
                    // Thinking streams first (tagged, shown dimmed and unlabelled), then the answer.
                    if !text.isEmpty { await preview(text) }
                    else if !reasoning.isEmpty { await preview(ThinkingText.marker + reasoning) }
                })
                if index != remembered { UserDefaults.standard.set(index, forKey: memory) }
                let reply = text.trimmingCharacters(in: .whitespacesAndNewlines)
                guard let shape else { return .init(text: reply, revision: request.revision) }
                let blocks = shape(reply)
                return .init(text: blocks.joined(), revision: request.revision, blocks: blocks)
            } catch let refusal as ServiceError {
                if (refusal.status == 400 || refusal.status == 422) && index < count - 1 { continue }
                throw BufferPluginError.unavailable(await account.explain(refusal, chinese: L("zh", "en") == "zh"))
            } catch is URLError {
                try Task.checkCancellation()
                throw BufferPluginError.unavailable(L("无法连接犀术AI 的服务，请稍后再试", "Could not reach the XSIME AI service. Try again shortly"))
            }
        }
        throw CoreError.incomplete
    }

    func cancel() {} // Runner cancels the owning Task; URLSession transport observes it.
}
