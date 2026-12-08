import Foundation

/// What a service's built-in AI offers: an OpenAI-compatible base URL and its models.
public struct ServiceAIOffer: Equatable, Sendable {
    public var baseURL: String
    public var models: [String]
    public init(baseURL: String, models: [String]) { self.baseURL = baseURL; self.models = models }
}

public struct ServiceAIUsage: Equatable, Sendable {
    public var usedTokens: Int
    /// 0 means the service sets no limit.
    public var limitTokens: Int
    public var resetsAt: Date
    public init(usedTokens: Int, limitTokens: Int, resetsAt: Date) {
        self.usedTokens = usedTokens; self.limitTokens = limitTokens; self.resetsAt = resetsAt
    }
}

/// The signed-in service's built-in AI, kept in the provider list next to the user's own
/// providers. It has no API key: requests carry the account's access token instead.
public enum BuiltInAI {
    public static let providerID = UUID(uuidString: "58494D45-0A1A-4B1D-8E00-000000000001")!

    /// The provider entry for an offer. `current` is the existing entry, whose model is kept
    /// while the service still offers it.
    public static func provider(for offer: ServiceAIOffer, current: ProviderConfiguration?, name: String) -> ProviderConfiguration {
        let model = current.map(\.model).flatMap { offer.models.contains($0) ? $0 : nil } ?? offer.models[0]
        return ProviderConfiguration(id: providerID, name: name, baseURL: offer.baseURL, model: model)
    }

    /// Brings a provider list in line with what the service offers now. Returns true when the
    /// list changed. A consent given to the old address does not carry over to a new one.
    @discardableResult
    public static func sync(offer: ServiceAIOffer?, name: String, providers: inout [ProviderConfiguration],
                            selected: inout UUID?, consents: inout [String]) -> Bool {
        let index = providers.firstIndex { $0.id == providerID }
        let old = index.map { providers[$0] }
        guard let offer else {
            guard let index, let old else { return false }
            providers.remove(at: index)
            consents.removeAll { $0 == old.consentIdentity }
            if selected == providerID { selected = providers.first?.id }
            return true
        }
        let next = provider(for: offer, current: old, name: name)
        if next == old { return false }
        if let index, let old {
            providers[index] = next
            if old.consentIdentity != next.consentIdentity { consents.removeAll { $0 == old.consentIdentity } }
        } else {
            providers.append(next)
            if selected == nil { selected = providerID }
        }
        return true
    }

    /// What to tell the user when a built-in AI request fails with this HTTP status.
    public static func message(status: Int, chinese: Bool) -> String? {
        func pick(_ zh: String, _ en: String) -> String { chinese ? zh : en }
        switch status {
        case 401: return pick("登录已失效，请在 App 里重新登录", "Signed out. Sign in again in the app")
        case 429: return pick("犀术AI 本月额度已用完，或请求太频繁；可稍后再试或改用自己的 AI 服务",
                              "XSIME AI allowance used up, or too many requests. Try later or use your own AI service")
        case 502, 503: return pick("犀术AI 暂时不可用，请稍后再试", "XSIME AI is unavailable right now. Try again shortly")
        default: return nil
        }
    }
}
