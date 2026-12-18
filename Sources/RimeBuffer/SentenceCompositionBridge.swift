import Foundation

/// A sentence draft owned by an extension. It previews text in its own private
/// librime session; the host owns marked text, candidates and delivery, and
/// commits `preview` only through its normal direct-text path.
protocol SentenceCompositionDraft: AnyObject {
    var schemaID: String { get }
    /// Raw keys typed so far (lower-case Latin letters and `'`).
    var raw: String { get }
    /// Text the host shows as marked text and commits on submit.
    var preview: String { get }
    /// UTF-16 range of the character being corrected, if any.
    var focusedRange: NSRange? { get }
    var candidates: [String] { get }
    var candidatePage: Int { get }
    var candidatePageCount: Int { get }
    var hasCorrectablePositions: Bool { get }
    func append(_ text: String) -> Bool
    @discardableResult func backspace() -> Bool
    @discardableResult func moveFocus(_ delta: Int) -> Bool
    @discardableResult func moveCandidatePage(_ delta: Int) -> Bool
    @discardableResult func selectCandidate(at index: Int) -> Bool
}

/// The extension point behind 整句盲打. The host routes keys to a draft only
/// while a provider is registered, so the built-in extension that implements
/// it (builtin.sentence-typing) can be disabled or removed like any plug-in.
protocol SentenceCompositionProvider: AnyObject {
    func supports(schemaID: String) -> Bool
    func makeDraft(engine: RimeEngine, schemaID: String, sourceSession: UInt64) -> SentenceCompositionDraft?
    /// One-line hint shown with the draft, e.g. which keys correct or commit.
    func hint(for draft: SentenceCompositionDraft) -> String
}

final class SentenceCompositionBridge {
    static let shared = SentenceCompositionBridge()

    private(set) var provider: SentenceCompositionProvider?

    var isActive: Bool { provider != nil }

    func register(_ provider: SentenceCompositionProvider) {
        dispatchPrecondition(condition: .onQueue(.main))
        self.provider = provider
    }

    func unregister(_ provider: SentenceCompositionProvider) {
        dispatchPrecondition(condition: .onQueue(.main))
        guard self.provider === provider else { return }
        self.provider = nil
        // A draft in progress goes to its own still-current field, as when
        // the former opt-in switch was turned off mid-sentence.
        RIMESController.finishActiveSentenceAfterSwitchOff()
    }

    func supports(schemaID: String) -> Bool {
        provider?.supports(schemaID: schemaID) ?? false
    }

    func makeDraft(engine: RimeEngine, schemaID: String, sourceSession: UInt64) -> SentenceCompositionDraft? {
        guard let provider, provider.supports(schemaID: schemaID) else { return nil }
        return provider.makeDraft(engine: engine, schemaID: schemaID, sourceSession: sourceSession)
    }

    func hint(for draft: SentenceCompositionDraft) -> String {
        provider?.hint(for: draft) ?? ""
    }
}
