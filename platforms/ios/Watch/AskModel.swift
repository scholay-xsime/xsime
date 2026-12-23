import Foundation
import RimesCore

/// Asks 犀术AI with a grant borrowed from the iPhone. The grant is kept in memory only, and
/// asked for again when it is near its end or the service no longer accepts it.
@MainActor final class AskModel: ObservableObject {
    @Published private(set) var question = ""
    @Published private(set) var answer = ""
    @Published private(set) var problem: String?
    /// Asking the same question again may help. It does not where the safety review refused it.
    @Published private(set) var canAskAgain = true
    @Published private(set) var busy = false
    /// The filed model behind 犀术AI, once the iPhone has handed it over.
    @Published private(set) var model: ServiceAIModelNotice?

    private let phone = PhoneLink()
    private var grant: WatchAIHandoff.Grant?
    private var task: Task<Void, Never>?
    private var chinese: Bool { L("zh", "en") == "zh" }

    func ask(_ text: String) {
        task?.cancel()
        question = text; answer = ""; problem = nil; canAskAgain = true; busy = true
        task = Task { [weak self] in
            await self?.run(text, retry: true)
            self?.busy = false
        }
    }

    func cancel() { task?.cancel(); task = nil; busy = false }

    /// Asks the last question again, so it need not be spoken twice after signing in on the iPhone.
    func again() { if !question.isEmpty { ask(question) } }

    private func run(_ text: String, retry: Bool) async {
        do {
            let grant = try await currentGrant()
            let provider = grant.provider(name: L("犀术AI", "XSIME AI"))
            let request = try AIRequest.make(provider: provider, key: grant.token, source: text,
                                             instruction: WatchAIHandoff.instruction(chinese: chinese),
                                             consent: provider.consentIdentity)
            _ = try await AIClient().generate(request, explained: true) { [weak self] text, _ in
                await MainActor.run { self?.answer = text }
            }
        } catch is CancellationError {
        } catch let refusal as WatchAIHandoff.Refusal {
            problem = WatchAIHandoff.message(refusal, chinese: chinese)
        } catch let refusal as ServiceError {
            // A token the service no longer takes: ask the phone once for a fresh one.
            if refusal.isUnauthorized, retry { grant = nil; await run(text, retry: false); return }
            // A used-up period: the service is asked when it starts again.
            let allowance = ServiceAIPeriod(refusal: refusal) == nil ? nil : await grant?.allowance()
            if Task.isCancelled { return }
            // What was written before the review stopped it is not to be read on either.
            if refusal.isContentRefused { answer = ""; canAskAgain = false }
            problem = BuiltInAI.message(for: refusal, allowance: allowance, chinese: chinese)
        } catch {
            if Task.isCancelled { return }
            problem = L("连不上犀术AI，请检查手表网络后再试", "Can't reach XSIME AI. Check the watch's connection and try again")
        }
    }

    private func currentGrant() async throws -> WatchAIHandoff.Grant {
        if let grant, grant.usable() { return grant }
        let fresh = try await phone.grant()
        grant = fresh
        model = fresh.model
        return fresh
    }
}
