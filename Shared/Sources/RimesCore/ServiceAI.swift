import Foundation

/// A service's built-in AI: the base URL its requests go to. Which model answers is the
/// service's choice; a request never names it.
public struct ServiceAIOffer: Equatable, Sendable {
    public var baseURL: String
    public init(baseURL: String) { self.baseURL = baseURL }
}

/// A span of time the service counts requests over, the shortest first. The raw values are
/// the service's own; one this build does not know is not shown.
public enum ServiceAIPeriod: String, CaseIterable, Sendable {
    case fiveHours, day, week, month

    /// The refusal that says the requests of this period are used up.
    public var limitCode: String {
        switch self {
        case .fiveHours: return "ai_five_hour_limit"
        case .day: return "ai_daily_limit"
        case .week: return "ai_weekly_limit"
        case .month: return "ai_monthly_limit"
        }
    }

    /// The period a refusal says is used up. Nil for a refusal of any other kind.
    public init?(refusal: ServiceError) {
        guard let period = Self.allCases.first(where: { $0.limitCode == refusal.code }) else { return nil }
        self = period
    }
}

/// How many requests one period allows, and how many of them are left.
public struct ServiceAIWindow: Equatable, Sendable {
    public var period: ServiceAIPeriod
    public var limit: Int
    public var remaining: Int
    /// When what was counted is forgotten and the whole number is back. Nil while nothing has
    /// been counted, and from a service that does not say.
    public var resetsAt: Date?

    public init(period: ServiceAIPeriod, limit: Int, remaining: Int, resetsAt: Date? = nil) {
        self.period = period
        self.limit = limit
        self.remaining = remaining
        self.resetsAt = resetsAt
    }
}

/// Requests the account may make. An account can be counted over several periods at once, and
/// a request has to fit in each of them.
public struct ServiceAIAllowance: Equatable, Sendable {
    /// The numbers of the period with the least left, so `remaining` is how many requests can
    /// be made now.
    public var limit: Int
    public var remaining: Int
    /// Every period this build knows, the shortest first. Empty when it knows none of them.
    public var windows: [ServiceAIWindow]

    /// Without `windows` the two numbers are the day's: that is how an older service counts.
    public init(limit: Int, remaining: Int, windows: [ServiceAIWindow]? = nil) {
        self.limit = limit
        self.remaining = remaining
        self.windows = windows ?? [ServiceAIWindow(period: .day, limit: limit, remaining: remaining)]
    }

    /// What is known of the period a refusal says is used up.
    public func window(for refusal: ServiceError) -> ServiceAIWindow? {
        ServiceAIPeriod(refusal: refusal).flatMap { period in windows.first { $0.period == period } }
    }
}

/// The filed model behind the service's AI, as the service's owner words it for the public
/// notice the rules ask for. It is text to show: nothing is chosen or requested by it.
public struct ServiceAIModelNotice: Codable, Equatable, Sendable {
    public var name: String
    /// The filing number. Empty when the service names the model alone.
    public var filing: String

    public init(name: String, filing: String = "") {
        self.name = name
        self.filing = filing
    }
}

/// The signed-in service's built-in AI, kept in the provider list next to the user's own
/// providers. It has no API key: requests carry the account's access token instead.
public enum BuiltInAI {
    public static let providerID = UUID(uuidString: "58494D45-0A1A-4B1D-8E00-000000000001")!
    /// The model name every request carries. The service answers it with the model it has
    /// chosen for its site, so no request and no stored setting names the real one.
    public static let model = "xsime-ai"
    /// The terms the user agrees to before text is sent: who receives it and what is kept, as
    /// `ServiceText.aiRecipients` and `aiKept` say it. A change of either needs a new date
    /// here, and then everyone is asked again.
    public static let consentTerms = "2026-12-23"

    /// The model notice to show while the service has not given one. Name and number are the
    /// public register's, checked on 2026-12-23 against the Cyberspace Administration's list
    /// (https://www.cac.gov.cn/2024-04/02/c_1713729983803145.htm) and the provider's own page
    /// (https://help.aliyun.com/zh/model-studio/model-filing-information-publicity).
    public static let bundledModelNotice = ServiceAIModelNotice(name: "通义千问大模型", filing: "ZheJiang-TongYiQianWen-20230901")

    /// The notice to show. The service's own words are never completed with the bundled ones:
    /// a number that belongs to another model would be worse than none.
    public static func modelNotice(from service: ServiceAIModelNotice?) -> ServiceAIModelNotice {
        service ?? bundledModelNotice
    }

    /// Where the service behind an entry says itself what it keeps, for how long, and how to have
    /// it deleted. To be linked wherever the user agrees to sending.
    public static func privacyPage(_ provider: ProviderConfiguration) -> URL? {
        guard provider.id == providerID, let base = URL(string: provider.baseURL), base.host != nil else { return nil }
        return URL(string: "/privacy/", relativeTo: base)?.absoluteURL
    }

    /// The provider entry for an offer.
    public static func provider(for offer: ServiceAIOffer, name: String) -> ProviderConfiguration {
        ProviderConfiguration(id: providerID, name: name, baseURL: offer.baseURL, model: model)
    }

    /// Brings a provider list in line with what the service offers now. Returns true when
    /// anything changed. A consent given to an old address, or to earlier terms, does not
    /// carry over.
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
        let next = provider(for: offer, name: name)
        let given = consents.count
        if let address = next.consentIdentity.split(separator: "#").first.map(String.init) {
            consents.removeAll { $0 != next.consentIdentity && ($0 == address || $0.hasPrefix(address + "#")) }
        }
        if next == old { return consents.count != given }
        if let index, let old {
            providers[index] = next
            if old.consentIdentity != next.consentIdentity { consents.removeAll { $0 == old.consentIdentity } }
        } else {
            providers.append(next)
            if selected == nil { selected = providerID }
        }
        return true
    }

    /// What to tell the user when a built-in AI request fails with this HTTP status and nothing
    /// more is known. `message(for:)` says it better when the service's answer was read.
    public static func message(status: Int, chinese: Bool) -> String? {
        func pick(_ zh: String, _ en: String) -> String { chinese ? zh : en }
        switch status {
        case 401: return pick("登录已失效，请在 App 里重新登录", "Signed out. Sign in again in the app")
        case 403: return pick("犀术AI 暂未开放，可改用自己的 AI 服务", "XSIME AI is not available. Use your own AI service")
        case 429: return pick("犀术AI 的次数已用完，或请求太频繁；可稍后再试或改用自己的 AI 服务",
                              "XSIME AI requests are used up, or too many were made at once. Try later or use your own AI service")
        case 502, 503: return pick("犀术AI 暂时不可用，请稍后再试", "XSIME AI is unavailable right now. Try again shortly")
        default: return nil
        }
    }

    /// What to tell the user when the service turned a built-in AI request down. The refusal
    /// names the period that is used up but not when it starts again; `allowance`, asked for
    /// after the refusal, adds that. Where the safety review stopped an answer half way, the words
    /// say that the part shown was removed: whoever shows them removes it.
    public static func message(for refusal: ServiceError, allowance: ServiceAIAllowance? = nil, now: Date = Date(),
                               chinese: Bool, timeZone: TimeZone = .current) -> String {
        func pick(_ zh: String, _ en: String) -> String { chinese ? zh : en }
        if refusal.isDeviceRemoved { return pick("这台设备已从账号里移除，请在 App 里重新登录", "This device was removed from the account. Sign in again in the app") }
        if let period = ServiceAIPeriod(refusal: refusal) {
            let used: String
            switch period {
            case .fiveHours: used = pick("犀术AI 5 小时内的次数已用完", "XSIME AI requests for these 5 hours are used up")
            case .day: used = pick("犀术AI 今天的次数已用完", "XSIME AI requests for today are used up")
            case .week: used = pick("犀术AI 7 天内的次数已用完", "XSIME AI requests for these 7 days are used up")
            case .month: used = pick("犀术AI 30 天内的次数已用完", "XSIME AI requests for these 30 days are used up")
            }
            if let time = allowance?.window(for: refusal)?.resetsAt, time > now {
                let moment = ServiceText.moment(time, now: now, chinese: chinese, timeZone: timeZone)
                return used + pick("，\(moment) 恢复", ". They are back \(moment)")
            }
            return used + (period == .day ? pick("，请明天再试", ". Try again tomorrow") : pick("，请稍后再试", ". Try again later"))
        }
        if refusal.isContentRefused {
            return refusal.isMidAnswer
                ? pick("回答没有通过安全审核，已经停止，前面的部分也已移除。",
                       "The answer did not pass the safety review. It was stopped, and the part already written was removed.")
                : pick("这次的内容没有通过安全审核，没有生成回答。请修改后再试。",
                       "This text did not pass the safety review, so there is no answer. Change it and try again.")
        }
        switch refusal.code {
        case "ai_rate_limited": return pick("请求太频繁，请等一分钟再试", "Too many requests. Wait a minute and try again")
        case "ai_request_too_large": return pick("内容太长，请减少后再试", "The text is too long. Shorten it and try again")
        case "ai_invalid_request", "ai_request_rejected":
            return pick("犀术AI 没有接受这次的内容，请修改后再试", "XSIME AI did not accept this text. Change it and try again")
        case "ai_busy": return pick("现在使用的人较多，请稍后再试", "XSIME AI is busy. Try again shortly")
        // The service's own budget, not this account's: waiting for a new period does not help.
        case "ai_site_budget": return pick("犀术AI 暂时不可用，请稍后再试", "XSIME AI is unavailable right now. Try again shortly")
        case "ai_sign_in_required", "ai_session_required":
            return pick("请先在 App 里登录犀术账号", "Sign in to your XSIME account in the app first")
        default: return message(status: refusal.status, chinese: chinese)
            ?? pick("犀术AI 没有完成这次请求，请稍后再试", "XSIME AI could not finish this request. Try again shortly")
        }
    }
}

extension ServiceAccount {
    /// Asks the built-in AI as the signed-in account and returns the whole answer. `request`
    /// builds the request for an access token. A token the service no longer takes is replaced
    /// once, and a sign-in the service has ended is cleared, as for any other call.
    ///
    /// Throws the service's refusal as a `ServiceError`; `BuiltInAI.message(for:)` words it.
    public func askAI(using client: AIClient = AIClient(), request: @escaping @Sendable (_ token: String) throws -> URLRequest,
                      progress: @escaping @Sendable (_ text: String, _ reasoning: String) async -> Void) async throws -> String {
        try await authorized { _, token in
            try await client.generate(try request(token), explained: true, progress: progress)
        }
    }

    /// Has the service delete the questions and answers it kept of this account to improve the
    /// answers. It asks the model nothing and uses up no request. The account's choice stands:
    /// `setImprovement(false)` takes that back, and deletes them too.
    public func forgetConversations() async throws {
        try await authorized { client, token in try await client.forgetConversations(token: token) }
    }

    /// Words a refusal of `askAI`. When a period is used up the service is asked once more for
    /// the time it starts again, which the refusal itself does not carry.
    public func explain(_ refusal: ServiceError, chinese: Bool) async -> String {
        let allowance = ServiceAIPeriod(refusal: refusal) == nil ? nil : try? await aiStatus().allowance
        return BuiltInAI.message(for: refusal, allowance: allowance, now: now(), chinese: chinese)
    }
}
