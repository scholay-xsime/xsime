import Foundation

/// Accounts are optional and not yet announced. Until the official service opens the entry
/// points are shown only in debug builds, TestFlight builds, or when this default is set by hand.
/// An App Store build does not show them.
public enum ServiceFeature {
    public static let defaultsKey = "ServiceAccountsEnabled"
    /// A development override of the service address (a local stand-in). Unset in normal use.
    public static let addressKey = "ServiceAccountAddress"

    public static func isEnabled(defaults: UserDefaults = .standard,
                                 receipt: URL? = Bundle.main.appStoreReceiptURL) -> Bool {
        #if DEBUG
        return true
        #else
        return defaults.bool(forKey: defaultsKey) || isTestFlight(receipt: receipt)
        #endif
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
    @Published public private(set) var busy = false
    @Published public private(set) var error: ServiceError?
    @Published public private(set) var credentials: ServiceCredentials?
    /// The service's built-in AI, when it has one, and today's allowance.
    @Published public private(set) var ai: ServiceAIOffer?
    @Published public private(set) var aiAllowance: ServiceAIAllowance?
    /// True once the service has been asked what it offers in this session.
    @Published public private(set) var aiChecked = false
    /// The account was deleted from this screen. Cleared by the next sign-in.
    @Published public private(set) var accountDeleted = false

    public let address: String
    private let account: ServiceAccount
    private let deviceName: String?
    private let now: () -> Date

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
        } catch let failure as ServiceError {
            // Closing the sign-in page is a choice, not something to report.
            if failure != .signInCancelled { error = failure }
            if failure.isUnauthorized, await account.credentials() == nil { showSignedOut() }
        } catch {
            self.error = ServiceError(status: 0, code: "network", message: error.localizedDescription)
        }
        busy = false
    }

    private func showSignedOut() {
        credentials = nil
        ai = nil
        aiAllowance = nil
        aiChecked = true
        phase = .signedOut
    }

    /// Shows the stored session, if any, and refreshes it from the service.
    public func load() async {
        guard let stored = await account.credentials() else {
            showSignedOut()
            return
        }
        credentials = stored
        phase = .signedIn
        await refresh()
    }

    /// Asks the service how it knows this account and what it offers it now. While it cannot
    /// be reached, what was known before stays as it is.
    public func refresh() async {
        await run {
            // Asked together: neither answer waits for the other, and the screen waits for both.
            async let known = account.refreshAccount()
            async let offered = account.aiStatus()
            credentials = try await known
            let status = try await offered
            credentials = await account.credentials()
            ai = status.offer
            aiAllowance = status.allowance
            aiChecked = true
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
            accountDeleted = false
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
        error = nil
        accountDeleted = true
        return true
    }

    public func signOut() async {
        await run { await account.signOut() }
        showSignedOut()
    }
}

public enum ServiceText {
    /// What deleting the account does, shown before the user confirms with the password.
    public static func deleteConsequences(email: String, host: String, chinese: Bool) -> String {
        chinese
            ? "将永久注销账号 \(email)，无法恢复。\n\n这个账号属于 \(host) 的账号体系：注销后，所有使用这个账号的网站和应用都不能再用它登录，所有设备上的登录立即失效，犀术AI 随之移除。同一个邮箱以后可以重新注册，但那是一个新账号。\n\n本机的输入法数据（词库、设置、短语等）不受影响。\n\n请输入这个账号的密码确认。密码只用于这一次确认，不会保存。"
            : "The account \(email) will be deleted for good. This cannot be undone.\n\nThe account belongs to the account system of \(host): once deleted, no site or app that uses it can sign in with it, every sign-in on every device ends at once, and XSIME AI is removed. The same email can register again later, as a new account.\n\nInput method data on this device (dictionaries, settings, phrases) is not affected.\n\nEnter the account's password to confirm. It is used for this confirmation only and is not stored."
    }

    /// The same, for an account that has no password: there is nothing to type here, so the
    /// service deletes it on its own page, shortly after a fresh sign-in with the platform.
    public static func deleteOnSiteConsequences(account: String, host: String, chinese: Bool) -> String {
        chinese
            ? "将永久注销账号 \(account)，无法恢复。\n\n这个账号属于 \(host) 的账号体系：注销后，所有使用这个账号的网站和应用都不能再用它登录，所有设备上的登录立即失效，犀术AI 随之移除。\n\n本机的输入法数据（词库、设置、短语等）不受影响。\n\n这个账号没有密码，注销要在 \(host) 的账号页上完成：打开账号页，用原来的方式重新登录一次，十分钟内在页面上注销。完成后回到这里点「我已注销」。"
            : "The account \(account) will be deleted for good. This cannot be undone.\n\nThe account belongs to the account system of \(host): once deleted, no site or app that uses it can sign in with it, every sign-in on every device ends at once, and XSIME AI is removed.\n\nInput method data on this device (dictionaries, settings, phrases) is not affected.\n\nThis account has no password, so it is deleted on the account page of \(host): open the page, sign in again the way you did before, and delete the account there within ten minutes. Then come back and choose \u{201C}I have deleted it\u{201D}."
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
        return chinese ? "会员每天可用的犀术AI 次数更多。" : "Members get more XSIME AI requests a day."
    }

    /// Shown when the service still knows the account after the user said it was deleted.
    public static func stillThere(chinese: Bool) -> String {
        chinese ? "这个账号还在，尚未注销。" : "The account is still there; it has not been deleted."
    }

    /// A message for the user. The service's own messages are not shown: they are in one language only.
    public static func message(for error: ServiceError, chinese: Bool) -> String {
        func pick(_ zh: String, _ en: String) -> String { chinese ? zh : en }
        switch error.code {
        case "invalid_address": return pick("服务地址需要是 HTTPS 地址。", "The service address must be an HTTPS address.")
        case "bad_response": return pick("服务返回了无法识别的内容。", "The service sent an unexpected response.")
        case "sign_in_cancelled": return pick("已取消登录。", "Sign-in was cancelled.")
        case "sign_in_mismatch": return pick("登录页返回的内容与这次登录不符，已停止。请重新登录。", "The sign-in page answered for a different request. Sign in again.")
        case "account_client_unknown": return pick("这个服务还不接受本应用登录。", "This service does not accept sign-ins from this app yet.")
        case "account_grant_invalid": return pick("这次登录已过期或已用过，请重新登录。", "This sign-in has expired or was already used. Sign in again.")
        case "account_wrong_password": return pick("密码不正确。", "The password is not correct.")
        case "account_reauth_required": return pick("这个账号没有密码，需要在账号页上重新登录后注销。", "This account has no password. Sign in again on the account page and delete it there.")
        case "account_rate_limited": return pick("请求太频繁，请稍后再试。", "Too many requests. Try again later.")
        case "service_unavailable": return pick("这个服务暂未开放账号功能。", "This service does not offer accounts right now.")
        case "account_token_invalid", "signed_out": return pick("登录已失效，请重新登录。", "You have been signed out. Sign in again.")
        case "network": return pick("无法连接服务：", "Could not reach the service: ") + error.message
        default: return pick("操作失败（\(error.code)）。", "Something went wrong (\(error.code)).")
        }
    }
}
