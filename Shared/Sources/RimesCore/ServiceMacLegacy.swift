// What the Mac app still calls until it does as the iPhone does: signing in on xsime.com is the
// consent to 犀术AI, and the account texts are the short ones of `ServiceText`. Nothing else uses
// these. This file goes together with the Mac's `BuiltInAIConsent`.

extension BuiltInAI {
    /// The version of the terms the Mac's own consent is given to.
    public static let consentTerms = "2026-12-23"
}

extension ServiceText {
    /// Who receives the text a user submits to the built-in AI.
    public static func aiRecipients(host: String, model: ServiceAIModelNotice, chinese: Bool) -> String {
        let known = model.name == BuiltInAI.bundledModelNotice.name
        if chinese {
            return "你提交给犀术AI 的文字会发到 \(host)，再由它交给\(known ? "阿里云百炼" : "第三方 AI 服务")，由\(model.name)"
                + (model.filing.isEmpty ? "" : "（备案号 \(model.filing)）") + "生成回答。"
        }
        let filing = model.filing.isEmpty ? "" : "filing no. \(model.filing)"
        return "Text you submit to XSIME AI goes to \(host), which passes it to "
            + (known ? "Alibaba Cloud Model Studio. Its Qwen model (\(model.name)\(filing.isEmpty ? "" : ", " + filing)) writes the answer."
                     : "a third-party AI service. The model \(model.name)\(filing.isEmpty ? "" : " (\(filing))") writes the answer.")
    }

    public static func deleteConsequences(email: String, host: String, chinese: Bool) -> String { deleteConsequences(chinese: chinese) }

    public static func deleteOnSiteConsequences(account: String, host: String, chinese: Bool) -> String {
        deleteConsequences(chinese: chinese) + "\n\n" + deleteOnSiteSteps(chinese: chinese)
    }
}
