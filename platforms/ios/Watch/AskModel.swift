import Foundation
import RimesCore

/// Asks 犀术AI with a grant borrowed from the iPhone. The grant is kept in memory only, and
/// asked for again when it is near its end or the service no longer accepts it.
@MainActor final class AskModel: ObservableObject {
    @Published private(set) var question = ""
    @Published private(set) var answer = ""
    @Published private(set) var problem: String?
    @Published private(set) var busy = false

    private let phone = PhoneLink()
    private var grant: WatchAIHandoff.Grant?
    private var task: Task<Void, Never>?
    private var chinese: Bool { L("zh", "en") == "zh" }

    func ask(_ text: String) {
        task?.cancel()
        question = text; answer = ""; problem = nil; busy = true
        task = Task { [weak self] in
            await self?.run(text, retry: true)
            self?.busy = false
        }
    }

    func cancel() { task?.cancel(); task = nil; busy = false }

    private func run(_ text: String, retry: Bool) async {
        do {
            let grant = try await currentGrant()
            let provider = grant.provider(name: L("犀术AI", "XSIME AI"))
            let request = try AIRequest.make(provider: provider, key: grant.token, source: text,
                                             instruction: WatchAIHandoff.instruction(chinese: chinese),
                                             consent: provider.consentIdentity)
            _ = try await AIClient().generate(request) { [weak self] text, _ in
                await MainActor.run { self?.answer = text }
            }
        } catch is CancellationError {
        } catch let refusal as WatchAIHandoff.Refusal {
            problem = WatchAIHandoff.message(refusal, chinese: chinese)
        } catch CoreError.response(let status) {
            // A token the service no longer takes: ask the phone once for a fresh one.
            if status == 401, retry { grant = nil; await run(text, retry: false); return }
            problem = BuiltInAI.message(status: status, chinese: chinese) ?? WatchAIHandoff.message(.failed, chinese: chinese)
        } catch {
            if Task.isCancelled { return }
            problem = L("连不上犀术AI，请检查手表网络后再试", "Can't reach XSIME AI. Check the watch's connection and try again")
        }
    }

    private func currentGrant() async throws -> WatchAIHandoff.Grant {
        if let grant, grant.usable() { return grant }
        let fresh = try await phone.grant()
        grant = fresh
        return fresh
    }
}
