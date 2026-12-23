import Foundation

/// Accounts are optional. Their entry points show in every build, App Store builds included;
/// setting this default to false by hand hides them again on that device.
public enum ServiceFeature {
    public static let defaultsKey = "ServiceAccountsEnabled"
    /// A development override of the service address (a local stand-in). Unset in normal use.
    public static let addressKey = "ServiceAccountAddress"

    public static func isEnabled(defaults: UserDefaults = .standard) -> Bool {
        defaults.object(forKey: defaultsKey) == nil || defaults.bool(forKey: defaultsKey)
    }

    /// A TestFlight install carries a sandbox receipt; an App Store install never does.
    public static func isTestFlight(receipt: URL? = Bundle.main.appStoreReceiptURL) -> Bool {
        receipt?.lastPathComponent == "sandboxReceipt"
    }

    public static func address(defaults: UserDefaults = .standard) -> String {
        defaults.string(forKey: addressKey).flatMap { $0.isEmpty ? nil : $0 } ?? ServiceClient.officialAddress
    }
}

/// Drives the service and account screen on every Apple platform. Views only render this.
@MainActor
public final class ServiceAccountModel: ObservableObject {
    public enum Phase: Equatable {
        case signedOut
        /// The sign-in page is open in the browser.
        case signingIn
        case signedIn
    }

    /// Opens the sign-in page and returns the address it answers with. `scheme` is the one
    /// the answer comes back on. Throws `ServiceError.signInCancelled` when the user closes it.
    public typealias Browser = @MainActor (_ page: URL, _ scheme: String) async throws -> URL

    @Published public private(set) var phase: Phase = .signedOut
    /// Something the user asked for is running. Asking the service again on its own is not:
    /// the screen stays usable meanwhile.
    @Published public private(set) var busy = false
    @Published public private(set) var error: ServiceError?
    @Published public private(set) var credentials: ServiceCredentials?
    /// The service's built-in AI, when it has one for this account, and the requests left.
    @Published public private(set) var ai: ServiceAIOffer?
    @Published public private(set) var aiAllowance: ServiceAIAllowance?
    /// What the service says of the model behind its AI. `BuiltInAI.modelNotice(from:)` is what to show.
    @Published public private(set) var aiModel: ServiceAIModelNotice?
    /// True once the service has been asked what it offers in this session.
    @Published public private(set) var aiChecked = false
    /// True once the stored session has been read: until then `phase` is a guess.
    @Published public private(set) var loaded = false
    /// The account was deleted from this screen. Cleared by the next sign-in.
    @Published public private(set) var accountDeleted = false
    /// Called when the user has given the account up on this device, by signing out or deleting
    /// it: `DeviceLink.signedOut()` belongs here. Not called for a sign-in that the service
    /// ended by itself, which signing in again goes on from.
    public var onLeave: (@MainActor () async -> Void)?

    public let address: String
    private let account: ServiceAccount
    private let deviceName: String?
    private let now: () -> Date
    /// When the service last answered for this account.
    private var checkedAt: Date?
    /// Counts sign-ins and sign-outs, so an answer about the session before one is dropped.
    private var session = 0
    /// The session a refresh is asking about now.
    private var refreshing: Int?
    /// The error the last refresh left, cleared by the next one that succeeds.
    private var refreshFailure: ServiceError?

    /// `deviceName` is sent at sign-in so the account's owner can tell its devices apart; nil sends none.
    public init(account: ServiceAccount, address: String = ServiceFeature.address(), deviceName: String?,
                now: @escaping () -> Date = Date.init) {
        self.account = account
        self.address = address
        self.deviceName = deviceName
        self.now = now
    }

    /// The account's membership while it lasts, or nil for an ordinary account. One that has
    /// ended is an ordinary account again, whether or not the service has been asked since.
    public var membership: ServiceMembership? {
        credentials?.membership.flatMap { $0.isActive(at: now()) ? $0 : nil }
    }

    /// Whether the account lets the service keep conversations to improve the answers. Nil where
    /// the service does not offer the choice: then nothing is said of it.
    public var improvement: ServiceImprovement? { credentials?.improvement }

    /// Whether to show the choice: where there is an AI to improve, and wherever the account has
    /// agreed, so it can be taken back even when the AI is off or allows it no requests.
    public var offersImprovement: Bool { improvement == .agreed || (improvement != nil && ai != nil) }

    /// Where the account itself (its password) is managed, in a browser.
    public var accountPage: URL? {
        try? ServiceClient(address: credentials?.address ?? address).accountPage
    }

    /// Runs one user action, recording its error and clearing the session when it has ended.
    private func run(_ action: () async throws -> Void) async {
        guard !busy else { return }
        busy = true
        error = nil
        do {
            try await action()
        } catch {
            let failure = await explained(Self.failure(error))
            // Closing the sign-in page is a choice, not something to report.
            if failure != .signInCancelled { self.error = failure }
            if await hasEnded(failure) { showSignedOut() }
        }
        busy = false
    }

    private static func failure(_ error: Error) -> ServiceError {
        error as? ServiceError ?? ServiceError(status: 0, code: "network", message: error.localizedDescription)
    }

    /// A session that is gone may have been ended by the service while the keyboard was asking,
    /// or another part of the app. That is what to say then, not only that nobody is signed in.
    private func explained(_ failure: ServiceError) async -> ServiceError {
        guard failure.code == ServiceError.signedOut.code else { return failure }
        return await account.ending() ?? failure
    }

    /// The service has ended the sign-in. A session that only cannot be read now has not ended.
    private func hasEnded(_ failure: ServiceError) async -> Bool {
        guard failure.isUnauthorized, await account.credentials() == nil else { return false }
        return await account.isReadable()
    }

    private func showSignedOut() {
        session += 1
        credentials = nil
        ai = nil
        aiAllowance = nil
        aiModel = nil
        aiChecked = true
        checkedAt = nil
        loaded = true
        phase = .signedOut
    }

    /// Shows the stored session, if any, and refreshes it from the service. While the store
    /// cannot be read (the device is locked) nothing changes.
    public func load() async {
        guard let stored = await account.credentials() else {
            guard await account.isReadable() else { return }
            let ending = await account.ending()
            loaded = true
            // A sign-in that has begun meanwhile says by itself how it goes.
            guard !busy else { return }
            showSignedOut()
            if let ending { error = ending }
            return
        }
        credentials = stored
        phase = .signedIn
        loaded = true
        await refresh()
    }

    /// Refreshes only when the service was last asked longer ago than this, for a screen that
    /// comes back into view.
    public func refresh(ifOlderThan age: TimeInterval) async {
        guard phase == .signedIn, checkedAt.map({ now().timeIntervalSince($0) > age }) ?? true else { return }
        await refresh()
    }

    /// Asks the service how it knows this account and what it offers it now. While it cannot
    /// be reached, what was known before stays as it is. What the user does meanwhile comes
    /// first: an answer that arrives after a sign-out or another sign-in is dropped.
    public func refresh() async {
        guard refreshing != session, !busy else { return }
        let asked = session
        refreshing = asked
        defer { if refreshing == asked { refreshing = nil } }
        do {
            // Asked together: neither answer waits for the other, and the screen shows both at once.
            async let known = account.refreshAccount()
            async let offered = account.aiStatus()
            _ = try await known
            let status = try await offered
            let stored = await account.credentials()
            guard asked == session else { return }
            if let stored { credentials = stored }
            ai = status.offer
            aiAllowance = status.allowance
            aiModel = status.model
            aiChecked = true
            checkedAt = now()
            if let old = refreshFailure, error == old { error = nil }
            refreshFailure = nil
        } catch {
            let failure = await explained(Self.failure(error))
            let ended = await hasEnded(failure)
            guard asked == session else { return }
            self.error = failure
            refreshFailure = failure
            if ended { showSignedOut() }
        }
    }

    /// Signs in through the service's own page: the password is typed there, never here.
    public func signIn(browser: Browser) async {
        await run {
            let request = try await account.beginSignIn(address: address)
            phase = .signingIn
            defer { if phase == .signingIn { phase = .signedOut } }
            let callback = try await browser(request.url, ServiceClient.callbackScheme)
            credentials = try await account.completeSignIn(request, callback: callback, deviceName: deviceName)
            session += 1
            accountDeleted = false
            loaded = true
            phase = .signedIn
        }
        if phase == .signedIn { await refresh() }
    }

    /// Forgets the last error, so a new dialog does not open on an old message.
    public func clearError() { error = nil }

    /// Deletes the account for good after the user typed its password again. Returns true when
    /// it is gone; on a wrong password or a failure `error` says why and the session stays.
    @discardableResult
    public func deleteAccount(password: String) async -> Bool {
        guard !password.isEmpty else { return false }
        var deleted = false
        await run {
            try await account.deleteAccount(password: password)
            deleted = true
        }
        if deleted {
            showSignedOut()
            accountDeleted = true
            await onLeave?()
        }
        return deleted
    }

    /// An account without a password is deleted on the service's own page, after signing in
    /// with its platform again. Call this when the user comes back from there: it asks the
    /// service, and returns true when the account is gone and this device has been signed out.
    @discardableResult
    public func confirmDeletedOnSite() async -> Bool {
        guard phase == .signedIn else { return false }
        await run {
            try await account.checkSession()
            credentials = await account.credentials()
        }
        guard phase == .signedOut else { return false }
        await account.forget()
        error = nil
        accountDeleted = true
        await onLeave?()
        return true
    }

    /// Says for the account whether the service may keep conversations to improve the answers.
    /// Returns true when the service has it so; otherwise `error` says why. Taking it back also
    /// has the service delete what it kept for this.
    @discardableResult
    public func setImprovement(_ agree: Bool) async -> Bool {
        var done = false
        await run {
            let choice = try await account.setImprovement(agree)
            credentials?.improvement = choice
            done = true
        }
        // An answer that was lost says nothing of the choice: the service may have it all the same.
        // What is shown is to be what the service holds to, so it is asked.
        if !done, phase == .signedIn { Task { await refresh() } }
        return done
    }

    /// Has the service delete the questions and answers it kept of this account to improve the
    /// answers. Returns true when they are gone; otherwise `error` says why.
    @discardableResult
    public func forgetConversations() async -> Bool {
        var gone = false
        await run {
            try await account.forgetConversations()
            gone = true
        }
        return gone
    }

    public func signOut() async {
        await run { await account.signOut() }
        showSignedOut()
        await onLeave?()
    }
}

public enum ServiceText {
    /// What deleting the account does, shown before the user confirms with the password.
    public static func deleteConsequences(email: String, host: String, chinese: Bool) -> String {
        chinese
            ? "将永久注销账号 \(email)，无法恢复。\n\n这个账号属于 \(host) 的账号体系：注销后，所有使用这个账号的网站和应用都不能再用它登录，所有设备上的登录立即失效。会员、保存的犀术AI 对话、设备列表、还没取走的文字和同步的设置会一起删除，只留下不含邮箱的操作记录和用量计数。同一个邮箱以后可以重新注册，但那是一个新账号，会员不会跟过去。\n\n本机的输入法数据（词库、设置、短语等）不受影响。\n\n请输入这个账号的密码确认。密码只用于这一次确认，不会保存。"
            : "The account \(email) will be deleted for good. This cannot be undone.\n\nThe account belongs to the account system of \(host): once deleted, no site or app that uses it can sign in with it, and every sign-in on every device ends at once. The membership, the kept XSIME AI conversations, your device list, text still waiting to be fetched and the synced settings are deleted with it. Only a log of account actions and usage counts, without your email address, remain. The same email can register again later, as a new account without the membership.\n\nInput method data on this device (dictionaries, settings, phrases) is not affected.\n\nEnter the account's password to confirm. It is used for this confirmation only and is not stored."
    }

    /// The same, for an account that has no password: there is nothing to type here, so the
    /// service deletes it on its own page, shortly after a fresh sign-in with the platform.
    public static func deleteOnSiteConsequences(account: String, host: String, chinese: Bool) -> String {
        chinese
            ? "将永久注销账号 \(account)，无法恢复。\n\n这个账号属于 \(host) 的账号体系：注销后，所有使用这个账号的网站和应用都不能再用它登录，所有设备上的登录立即失效。会员、保存的犀术AI 对话、设备列表、还没取走的文字和同步的设置会一起删除，只留下不含邮箱的操作记录和用量计数。\n\n本机的输入法数据（词库、设置、短语等）不受影响。\n\n这个账号没有密码，注销要在 \(host) 的账号页上完成：打开账号页，用原来的方式重新登录一次，十分钟内在页面上注销。完成后回到这里点“我已注销”。"
            : "The account \(account) will be deleted for good. This cannot be undone.\n\nThe account belongs to the account system of \(host): once deleted, no site or app that uses it can sign in with it, and every sign-in on every device ends at once. The membership, the kept XSIME AI conversations, your device list, text still waiting to be fetched and the synced settings are deleted with it. Only a log of account actions and usage counts, without your email address, remain.\n\nInput method data on this device (dictionaries, settings, phrases) is not affected.\n\nThis account has no password, so it is deleted on the account page of \(host): open the page, sign in again the way you did before, and delete the account there within ten minutes. Then come back and choose \u{201C}I have deleted it\u{201D}."
    }

    /// How long a membership lasts, for the account screen. The day named is the last one it
    /// covers: a membership that ends as a day begins is good until the day before.
    public static func membershipValidity(_ membership: ServiceMembership, chinese: Bool, timeZone: TimeZone = .current) -> String {
        guard let until = membership.until else { return chinese ? "长期有效" : "No end date" }
        let formatter = DateFormatter()
        formatter.locale = Locale(identifier: chinese ? "zh_CN" : "en_US")
        formatter.timeZone = timeZone
        formatter.dateStyle = .long
        formatter.timeStyle = .none
        let day = formatter.string(from: until.addingTimeInterval(-1))
        return chinese ? "有效期至 \(day)" : "Until \(day)"
    }

    /// What a membership adds at the service's AI, as a sentence for the account screen. Nil
    /// for an ordinary account and for a membership that adds nothing there.
    public static func membershipAIBenefit(_ membership: ServiceMembership?, chinese: Bool) -> String? {
        guard let membership, membership.entitlements.contains(ServiceMembership.ai) else { return nil }
        return chinese ? "会员可用的犀术AI 次数更多。" : "Members get more XSIME AI requests."
    }

    // MARK: Requests left at the service's AI

    /// What a period's requests are counted over, as the name of a row.
    public static func allowanceTitle(_ period: ServiceAIPeriod, chinese: Bool) -> String {
        switch period {
        case .fiveHours: return chinese ? "5 小时内" : "In 5 hours"
        case .day: return chinese ? "今天" : "Today"
        case .week: return chinese ? "7 天内" : "In 7 days"
        case .month: return chinese ? "30 天内" : "In 30 days"
        }
    }

    public static func allowanceCount(limit: Int, remaining: Int, chinese: Bool) -> String {
        chinese ? "还剩 \(remaining) 次，共 \(limit) 次" : "\(remaining) of \(limit) left"
    }

    /// When the whole number is back. A period other than the day begins with its first
    /// request, so before that there is no time to name and this is nil. It is nil too once the
    /// time has passed: what is shown is then older than the period, and the service has to be
    /// asked again.
    public static func allowanceReset(_ window: ServiceAIWindow, now: Date = Date(), chinese: Bool, timeZone: TimeZone = .current) -> String? {
        guard let time = window.resetsAt else {
            guard window.period == .day else { return nil }
            return chinese ? "每天恢复" : "Back every day"
        }
        guard time > now else { return nil }
        let back = moment(time, now: now, chinese: chinese, timeZone: timeZone)
        return chinese ? "\(back) 恢复" : "Back \(back)"
    }

    /// How the periods run, said once for all of them. Nil when only days are counted.
    public static func allowanceNote(_ allowance: ServiceAIAllowance, chinese: Bool) -> String? {
        guard allowance.windows.contains(where: { $0.period != .day }) else { return nil }
        return chinese ? "每段时间从其中第一次使用开始计时，到时恢复。" : "Each period starts with the first request in it."
    }

    /// Shown in place of the numbers when the service allows this account no requests.
    public static func noAllowance(member: Bool, chinese: Bool) -> String {
        if member { return chinese ? "这个账号现在没有犀术AI 的次数。" : "This account has no XSIME AI requests right now." }
        return chinese ? "犀术AI 现在是会员功能，这个账号没有次数。" : "XSIME AI is a member feature right now; this account has no requests."
    }

    /// A time still to come, as short as it can be said: the hour alone for today, "明天" for
    /// tomorrow, otherwise the date, with the year only when it is more than half a year away.
    static func moment(_ time: Date, now: Date, chinese: Bool, timeZone: TimeZone) -> String {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = timeZone
        func text(_ template: String) -> String {
            let formatter = DateFormatter()
            formatter.locale = Locale(identifier: chinese ? "zh_CN" : "en_US")
            formatter.timeZone = timeZone
            formatter.setLocalizedDateFormatFromTemplate(template)
            // The system writes a narrow space before AM and PM; an ordinary one wraps and searches as expected.
            return formatter.string(from: time).replacingOccurrences(of: "\u{202F}", with: " ")
        }
        let clock = text("jmm")
        let days = calendar.dateComponents([.day], from: calendar.startOfDay(for: now), to: calendar.startOfDay(for: time)).day ?? 0
        if days == 0 { return chinese ? clock : "at \(clock)" }
        if days == 1 { return chinese ? "明天 \(clock)" : "tomorrow at \(clock)" }
        let date = text(days > 180 ? "yMMMd" : "MMMd")
        return chinese ? "\(date) \(clock)" : "on \(date) at \(clock)"
    }

    // MARK: Where the text goes

    /// The model behind the service's AI, on one line.
    public static func modelNotice(_ notice: ServiceAIModelNotice, chinese: Bool) -> String {
        if notice.filing.isEmpty { return notice.name }
        return chinese ? "\(notice.name)，备案号 \(notice.filing)" : "\(notice.name), filing no. \(notice.filing)"
    }

    /// Who receives the text a user submits to the built-in AI. Shown before anything is sent
    /// and wherever the permission can be given or taken back: the service passes the text on
    /// to another company's AI, and that company has to be named and agreed to first. It is
    /// known for the bundled model only; another one takes a new version of this text and of
    /// `BuiltInAI.consentTerms`.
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

    /// What the service keeps of a question and its answer. Shown with `aiRecipients`.
    public static func aiKept(chinese: Bool) -> String {
        chinese ? "这段文字和回答会保存最长 6 个月，用来查找故障和改进回答，只有运营者能看。"
            : "The text and the answer are kept for up to six months, to find faults and improve the answers. Only the operator can read them."
    }

    /// The label that has to stay beside whatever an AI wrote.
    public static func aiGenerated(chinese: Bool) -> String { chinese ? "内容由 AI 生成" : "AI-generated" }

    /// What is never sent, whatever has been agreed to. True of the iPhone keyboard and the watch;
    /// on the Mac 意识流输入 sends what is typed into it, so the Mac words its own.
    public static func aiNeverSent(chinese: Bool) -> String {
        chinese ? "只发送你主动提交的内容，不发送打字记录、其他 App 里的文字或剪贴板。"
            : "Only what you submit is sent: never your typing history, text in other apps or the clipboard."
    }

    /// Shown when the service still knows the account after the user said it was deleted.
    public static func stillThere(chinese: Bool) -> String {
        chinese ? "这个账号还在，尚未注销。" : "The account is still there; it has not been deleted."
    }

    /// A message for the user. The service's own messages are not shown: they are in one language only.
    public static func message(for error: ServiceError, chinese: Bool) -> String {
        func pick(_ zh: String, _ en: String) -> String { chinese ? zh : en }
        if error.isDeviceRemoved { return pick("这台设备已从账号里移除，请重新登录。", "This device was removed from the account. Sign in again.") }
        switch error.code {
        case "invalid_address": return pick("服务地址需要是 HTTPS 地址。", "The service address must be an HTTPS address.")
        case "bad_response": return pick("服务返回了无法识别的内容。", "The service sent an unexpected response.")
        case "sign_in_cancelled": return pick("已取消登录。", "Sign-in was cancelled.")
        case "sign_in_mismatch": return pick("登录页返回的内容与这次登录不符，已停止。请重新登录。", "The sign-in page answered for a different request. Sign in again.")
        case "account_client_unknown": return pick("这个服务还不接受本应用登录。", "This service does not accept sign-ins from this app yet.")
        case "account_wrong_password": return pick("密码不正确。", "The password is not correct.")
        case "account_reauth_required": return pick("这个账号没有密码，需要在账号页上重新登录后注销。", "This account has no password. Sign in again on the account page and delete it there.")
        case "account_rate_limited", "ai_rate_limited": return pick("请求太频繁，请稍后再试。", "Too many requests. Try again later.")
        case "service_unavailable": return pick("这个服务暂未开放账号功能。", "This service does not offer accounts right now.")
        case "account_token_invalid", "account_grant_invalid", "signed_out": return pick("登录已失效，请重新登录。", "You have been signed out. Sign in again.")
        case "refresh_busy": return pick("登录正在更新，请稍后再试。", "The sign-in is being renewed. Try again in a moment.")
        case "network": return pick("无法连接服务：", "Could not reach the service: ") + error.message
        default: return pick("操作失败（\(error.code)）。", "Something went wrong (\(error.code)).")
        }
    }
}
