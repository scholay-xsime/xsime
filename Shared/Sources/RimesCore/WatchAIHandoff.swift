import Foundation

/// How the watch app gets to use 犀术AI. The watch asks the paired iPhone; the phone checks
/// that the built-in AI is on offer and that the user already agreed to send text to it, then
/// hands over the service address and a current access token. The watch calls the service
/// itself with them. The refresh token never leaves the phone, so a grant ends with the token.
public enum WatchAIHandoff {
    public static let version = 1
    /// The message the watch sends.
    public static let request: [String: Any] = ["kind": "builtInAI", "version": version]

    /// Why the phone said no. The raw values travel between the devices.
    public enum Refusal: String, Error, Equatable, Sendable {
        /// No 犀术AI on the phone: not signed in, or the service offers no AI.
        case noAI
        /// Signed in, but the user has not yet agreed to send text to 犀术AI.
        case noConsent
        /// The session ended; sign in again on the phone.
        case signedOut
        /// The phone is locked, so its keychain and settings cannot be read.
        case locked
        /// The phone could not be reached.
        case unreachable
        /// Anything else, including an answer this version does not understand.
        case failed
    }

    /// What the watch needs for its requests, valid until `expiresAt`.
    public struct Grant: Equatable, Sendable {
        public var baseURL: String
        public var token: String
        public var expiresAt: Date
        /// The model notice for the watch to show, when the phone has one.
        public var model: ServiceAIModelNotice?
        public init(baseURL: String, token: String, expiresAt: Date, model: ServiceAIModelNotice? = nil) {
            self.baseURL = baseURL; self.token = token; self.expiresAt = expiresAt; self.model = model
        }
        /// The provider entry the watch builds its requests with.
        public func provider(name: String) -> ProviderConfiguration {
            BuiltInAI.provider(for: ServiceAIOffer(baseURL: baseURL), name: name)
        }
        /// Still worth using: a request may take a while, so keep a margin.
        public func usable(at now: Date = Date()) -> Bool { expiresAt.timeIntervalSince(now) > 90 }
        /// The requests the account has left, to say when a used-up period starts again. Nil
        /// when the service cannot be asked.
        public func allowance(transport: ServiceTransport = URLSessionServiceTransport()) async -> ServiceAIAllowance? {
            guard let parts = URLComponents(string: baseURL), let scheme = parts.scheme, let host = parts.host else { return nil }
            let origin = "\(scheme)://\(host)" + (parts.port.map { ":\($0)" } ?? "")
            return try? await ServiceClient(address: origin, transport: transport).aiSession(token: token).allowance
        }
    }

    public static func isRequest(_ message: [String: Any]) -> Bool {
        message["kind"] as? String == "builtInAI" && message["version"] as? Int == version
    }

    /// The phone's decision before it fetches a token: the built-in provider, or why not.
    public static func decide(providers: [ProviderConfiguration], consents: [String],
                              serviceEnabled: Bool) -> Result<ProviderConfiguration, Refusal> {
        guard serviceEnabled, let provider = providers.first(where: { $0.id == BuiltInAI.providerID }) else { return .failure(.noAI) }
        guard consents.contains(provider.consentIdentity) else { return .failure(.noConsent) }
        return .success(provider)
    }

    public static func reply(_ grant: Grant) -> [String: Any] {
        var reply: [String: Any] = ["version": version, "baseURL": grant.baseURL, "token": grant.token,
                                    "expiresAt": grant.expiresAt.timeIntervalSince1970]
        // Left out when there is none. A watch app from before the notice reads neither.
        if let model = grant.model { reply["modelName"] = model.name; reply["modelFiling"] = model.filing }
        return reply
    }
    public static func reply(_ refusal: Refusal) -> [String: Any] { ["version": version, "refusal": refusal.rawValue] }

    /// Reads the phone's answer. Only an HTTPS address and a nonempty, current token count.
    public static func decode(_ reply: [String: Any], now: Date = Date()) -> Result<Grant, Refusal> {
        guard reply["version"] as? Int == version else { return .failure(.failed) }
        if let raw = reply["refusal"] as? String { return .failure(Refusal(rawValue: raw) ?? .failed) }
        guard let base = reply["baseURL"] as? String, let url = URL(string: base), url.scheme == "https", url.host != nil,
              let token = reply["token"] as? String, !token.isEmpty, token.count <= 4096,
              let seconds = reply["expiresAt"] as? Double else { return .failure(.failed) }
        let model = (reply["modelName"] as? String).flatMap { $0.isEmpty ? nil : ServiceAIModelNotice(name: $0, filing: reply["modelFiling"] as? String ?? "") }
        let grant = Grant(baseURL: base, token: token, expiresAt: Date(timeIntervalSince1970: seconds), model: model)
        return grant.usable(at: now) ? .success(grant) : .failure(.failed)
    }

    /// What the watch shows for a refusal.
    public static func message(_ refusal: Refusal, chinese: Bool) -> String {
        func pick(_ zh: String, _ en: String) -> String { chinese ? zh : en }
        switch refusal {
        case .noAI: return pick("请先在 iPhone 上的犀术 App 里登录犀术账号", "Sign in to your XSIME account in the iPhone app first")
        case .noConsent: return pick("请在 iPhone 的犀术 App 里打开“我的 → 服务与账号”，允许把文字发给犀术AI", "In the XSIME app on your iPhone, open Me → Service & account and allow sending text to XSIME AI")
        case .signedOut: return pick("登录已失效，请在 iPhone 上重新登录", "Signed out. Sign in again on your iPhone")
        case .locked: return pick("请先解锁 iPhone 再试", "Unlock your iPhone and try again")
        case .unreachable: return pick("连不上 iPhone，请让手机在附近再试", "Can't reach your iPhone. Keep it nearby and try again")
        case .failed: return pick("暂时用不了犀术AI，请稍后再试", "XSIME AI is unavailable right now. Try again shortly")
        }
    }

    /// The instruction every watch question carries: answers are read on a small screen.
    public static func instruction(chinese: Bool) -> String {
        chinese
            ? "你在 Apple Watch 上回答。用提问者的语言，简短直接，通常不超过三句话；不要用 Markdown、表格或代码块。"
            : "You are answering on an Apple Watch. Use the asker's language, be brief and direct, usually three sentences at most, with no Markdown, tables or code blocks."
    }
}
