import Foundation
import RimesCore

/// The user's agreement to have text sent to 犀术AI. It is given to one service and to one
/// version of the terms, and asked for again when either changes. Nothing is sent without it:
/// `BuiltInAIDeferredRequest`, which every 犀术AI request on the Mac goes through, checks it.
struct BuiltInAIConsent {
    static let shared = BuiltInAIConsent()
    static let key = "builtInAI.consent.v1"
    /// `kept` and `streamInput` below are the Mac's own words. A change of either needs a new number.
    private static let terms = BuiltInAI.consentTerms + "/mac-1"

    var defaults: UserDefaults = .standard

    private static func identity(_ address: String) -> String { "\(address)#\(terms)" }

    func isGiven(to address: String?) -> Bool {
        address.map { defaults.string(forKey: Self.key) == Self.identity($0) } ?? false
    }

    func give(to address: String) { defaults.set(Self.identity(address), forKey: Self.key) }
    func withdraw() { defaults.removeObject(forKey: Self.key) }

    // MARK: What is agreed to

    static let title = "使用犀术AI 之前"

    /// On the Mac a request carries more than the user's words, and that is what is kept.
    private static let kept = "提交的内容和回答会保存最长 6 个月，用来查找故障和改进回答，只有运营者能看。提交的内容包括你的文字和操作指令；续聊时还有前面的对话，网页插件会带上页面内容。"
    private static let streamInput = "使用意识流输入时，你写的内容会随着输入自动发送，不用点执行。其他功能都要你操作后才发送。"

    static func text(host: String, model: ServiceAIModelNotice) -> String {
        [ServiceText.aiRecipients(host: host, model: model, chinese: true), kept, streamInput].joined(separator: "\n\n")
    }

    /// What a request says when it was held back for want of an agreement.
    static let missing = "使用犀术AI 前要先看过说明并同意，请到设置的“账号”页"
}
