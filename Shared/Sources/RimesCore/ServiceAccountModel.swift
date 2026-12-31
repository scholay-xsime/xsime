import Foundation

/// Accounts are optional. Their entry points show in every build, App Store builds included;
/// setting this default to false by hand hides them again on that device.
public enum ServiceFeature {
    public static let defaultsKey = "ServiceAccountsEnabled"
    /// The service address the user set, for a server of their own. Unset for the official service.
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

    /// The service that counts as the official one. A practice service named in the launch
    /// arguments (`-ServiceAccountAddress`) plays it, as the tests and the tools for trying the
    /// app on a developer's machine do; an address the user set in the app never does.
    public static func official(defaults: UserDefaults = .standard) -> String {
        let named = defaults.volatileDomain(forName: UserDefaults.argumentDomain)[addressKey] as? String
        return named.flatMap { try? ServiceAddress.normalize($0) } ?? ServiceAddress.official
    }

    /// Keeps the address for the next start. Nil, and the official address, keep nothing.
    public static func setAddress(_ address: String?, defaults: UserDefaults = .standard) {
        if let address, !ServiceAddress.isOfficial(address) { defaults.set(address, forKey: addressKey) } else { defaults.removeObject(forKey: addressKey) }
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

    /// The service a sign-in from here goes to: the official one, or the user's own server.
    @Published public private(set) var address: String
    private let saveAddress: (String?) -> Void
    private let plainHTTP: ServiceAddress.PlainHTTP
    private let official: String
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
    /// `saveAddress` keeps an address the user changed to, nil for the official one. `official`
    /// is the official service's address: another only where a stand-in plays its part.
    /// `plainHTTP` is where an address the user types may be plain HTTP: on the Apple platforms
    /// this device only, because the system turns plain HTTP to other machines away.
    public init(account: ServiceAccount, address: String = ServiceFeature.address(), deviceName: String?,
                official: String = ServiceFeature.official(), plainHTTP: ServiceAddress.PlainHTTP = .thisDevice,
                saveAddress: @escaping (String?) -> Void = { ServiceFeature.setAddress($0) },
                now: @escaping () -> Date = Date.init) {
        self.account = account
        self.address = address
        self.official = (try? ServiceAddress.normalize(official)) ?? official
        self.plainHTTP = plainHTTP
        self.saveAddress = saveAddress
        self.deviceName = deviceName
        self.now = now
    }

    /// The account's membership while it lasts, or nil for an ordinary account. One that has
    /// ended is an ordinary account again, whether or not the service has been asked since.
    /// A server of the user's own has no memberships, whatever it answers: nothing is shown or
    /// asked for there.
    public var membership: ServiceMembership? {
        guard isOfficial else { return nil }
        return credentials?.membership.flatMap { $0.isActive(at: now()) ? $0 : nil }
    }

    /// Whether the service in use is the official one: the one signed in at, or else the one a
    /// sign-in would go to.
    public var isOfficial: Bool { isOfficial(credentials?.address ?? address) }

    /// The address the texts about the server are made from (`ServiceText.serverValue`,
    /// `signedOutNote`): the official one for whatever plays the official service, a practice
    /// service too, so that a page never says two things about one server.
    public var shownAddress: String { isOfficial ? ServiceAddress.official : credentials?.address ?? address }

    private func isOfficial(_ address: String) -> Bool { (try? ServiceAddress.normalize(address)) == official }

    /// Moves this device to another service: the user's own server, or the official service for
    /// an empty text. Whoever is signed in is signed out first, at the service they signed in
    /// at, and `onLeave` clears what this device kept as one of that account's devices. Returns
    /// true when `address` is the one asked for; otherwise `error` says why and nothing changed.
    @discardableResult
    public func useServer(_ text: String) async -> Bool {
        guard !busy else { return false }
        let next: String
        do {
            next = text.unicodeScalars.allSatisfy(ServiceAddress.isSpace) ? official : try ServiceAddress.normalize(text, plainHTTP: plainHTTP)
        } catch {
            self.error = error as? ServiceError ?? .invalidAddress
            return false
        }
        error = nil
        guard next != address else { return true }
        // While the store cannot be read (the device is locked) a sign-in may be there unseen,
        // and it would come back later as a session at the old address.
        guard await account.isReadable() else {
            error = ServiceError(status: 0, code: "store_locked", message: "")
            return false
        }
        if phase != .signedOut { await signOut() } else if await account.credentials() != nil {
            await account.signOut()
            await onLeave?()
        }
        guard phase == .signedOut, !busy else { return false }
        saveAddress(isOfficial(next) ? nil : next)
        address = next
        accountDeleted = false
        return true
    }

    /// Whether the service may use the account's conversations to improve the answers, for the
    /// switch on the account screen. Nil where the service does not offer the choice: then there
    /// is no switch.
    public var improvement: Bool? { isOfficial ? credentials?.improvement : nil }

    /// Where the account itself (its password) is managed, in a browser.
    public var accountPage: URL? {
        try? ServiceClient(address: credentials?.address ?? address).accountPage
    }

    /// The service's own privacy notice, which says what it keeps and for how long.
    public var privacyPage: URL? {
        try? ServiceClient(address: credentials?.address ?? address).privacyPage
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

    /// Trouble on this device, as with the keychain, is known by the system's code: it must not
    /// send anyone looking for a network.
    private static func failure(_ error: Error) -> ServiceError {
        if let error = error as? ServiceError { return error }
        let system = error as NSError
        return ServiceError(status: 0, code: error is URLError ? "network" : "\(system.domain) \(system.code)", message: system.localizedDescription)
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
            // 犀术AI is the official service's: a server of the user's own is not asked for it, and
            // need not know the question.
            let hasAI = isOfficial
            async let known = account.refreshAccount()
            async let offered = hasAI ? account.aiStatus() : ServiceAIStatus()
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
            // Whoever asked did not wait for the answer: a page was closed. Nothing has failed.
            guard ended || !Task.isCancelled else { return }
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

    /// Says for the account whether the service may use its conversations to improve the answers.
    /// Returns true when the service has it so; otherwise `error` says why. Saying no also has
    /// the service delete what it kept for this.
    @discardableResult
    public func setImprovement(_ agree: Bool) async -> Bool {
        var done = false
        await run {
            try await account.setImprovement(agree)
            credentials?.improvement = agree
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

    /// Does nothing while something else the user asked for is under way: it must not look done
    /// when the sign-in is still on this device.
    public func signOut() async {
        guard !busy else { return }
        await run { await account.signOut() }
        showSignedOut()
        await onLeave?()
    }
}

/// What the account screens say. Kept short on purpose: the user agrees once, on the sign-in page
/// of xsime.com, and the details stand in its privacy notice, which the screens link to.
public enum ServiceText {
    /// Under the button to sign in.
    public static func signedOutNote(chinese: Bool) -> String {
        chinese ? "不登录也能正常打字。登录和注册在 xsime.com 进行，犀术AI 的回答由阿里云生成。"
            : "Typing works without an account. You sign in or register on xsime.com. XSIME AI answers come from Alibaba Cloud."
    }

    /// The same for the service at `address`: a server of the user's own is named, and promises
    /// nothing of an AI.
    public static func signedOutNote(chinese: Bool, address: String) -> String {
        guard !ServiceAddress.isOfficial(address) else { return signedOutNote(chinese: chinese) }
        let host = ServiceAddress.shown(address)
        return chinese ? "不登录也能正常打字。登录和注册在你设置的服务器 \(host) 进行。"
            : "Typing works without an account. You sign in or register on the server you set, \(host)."
    }

    // MARK: The service address

    public static func serverTitle(chinese: Bool) -> String { chinese ? "服务器地址" : "Server address" }

    /// What the row shows for the address in use.
    public static func serverValue(_ address: String, chinese: Bool) -> String {
        guard !ServiceAddress.isOfficial(address) else { return chinese ? "官方服务" : "Official service" }
        return ServiceAddress.shown(address)
    }

    /// Under the field where the address is typed.
    public static func serverNote(chinese: Bool) -> String {
        chinese ? "默认用官方服务。自己搭了服务器的，在这里填它的地址：登录、设备间传文字和设置同步都走那台服务器，不需要会员。留空就是官方服务。"
            : "The official service is the default. If you run a server of your own, enter its address: sign-in, sending text between devices and settings sync then go through that server, and no membership is needed. Leave it empty for the official service."
    }

    public static func serverPlaceholder() -> String { "https://example.com" }

    /// Said for an address that cannot be used.
    public static func serverInvalid(chinese: Bool) -> String {
        chinese ? "这个地址不能用。请填 https:// 开头的地址，例如 https://example.com。"
            : "This address cannot be used. Enter one that begins with https://, such as https://example.com."
    }

    /// Said for an address on the user's own network where the platform reaches it only by HTTPS.
    public static func serverNeedsHTTPS(chinese: Bool) -> String {
        chinese ? "这台设备上只能连 https:// 开头的服务器，自己局域网里的也一样。"
            : "On this device a server has to be reached by https://, one on your own network too."
    }

    /// Asked before the address changes while someone is signed in.
    public static func serverChangeWarning(chinese: Bool) -> String {
        chinese ? "更换服务器会退出当前账号，并清除这台设备上的设备配对和同步状态。本机的词库和设置不受影响。"
            : "Changing the server signs this device out and clears its device pairing and sync state. Dictionaries and settings on this device stay."
    }

    public static func serverSave(chinese: Bool) -> String { chinese ? "使用这个地址" : "Use this address" }
    public static func serverReset(chinese: Bool) -> String { chinese ? "恢复官方服务" : "Use the official service" }

    /// What signing in gives on a server of the user's own, for the card that invites to sign in.
    public static func ownServerPitch(chinese: Bool) -> String {
        chinese ? "登录后可以在自己的手机和电脑之间传文字、同步设置。AI 请在 AI 设置里填自己的服务。"
            : "Signed in, you can send text between your own phones and computers and sync settings. For AI, enter a service of your own in the AI settings."
    }

    /// What deleting the account does, shown before the user confirms.
    public static func deleteConsequences(chinese: Bool) -> String {
        chinese ? "账号、会员、对话和同步的数据会永久删除，不能恢复，法律要求留存的记录除外。本机的词库和设置不受影响。"
            : "Your account, membership, conversations and synced data are deleted for good, except records the law requires us to keep. Dictionaries and settings on this device stay."
    }

    /// How an account without a password is deleted: there is nothing to type here, so the
    /// service does it on its own page, shortly after a fresh sign-in with the platform.
    public static func deleteOnSiteSteps(chinese: Bool) -> String {
        chinese ? "这个账号没有密码，要在账号页上注销：打开账号页，用原来的方式重新登录，十分钟内在页面上注销，再回到这里点“我已注销”。"
            : "This account has no password, so it is deleted on the account page: open it, sign in again the way you did before, and delete the account there within ten minutes. Then come back and choose \u{201C}I have deleted it\u{201D}."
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

    // MARK: Conversations at the service's AI

    /// The switch that lets the service use conversations to improve the answers. It is on until
    /// the account's owner turns it off.
    public static func improveName(chinese: Bool) -> String { chinese ? "帮助改进犀术AI" : "Help improve XSIME AI" }
    /// Under the switch. New words take a new `BuiltInAI.improveNotice`.
    public static func improveNote(chinese: Bool) -> String {
        chinese ? "关掉后，对话只为安全审核保留 30 天。" : "When off, conversations are kept for 30 days for safety review only."
    }

    /// The button for `forgetConversations()`, what it asks first, and what it says afterwards.
    public static func deleteConversations(chinese: Bool) -> String { chinese ? "删除我的对话" : "Delete my conversations" }
    public static func deleteConversationsQuestion(chinese: Bool) -> (title: String, text: String) {
        chinese ? ("删除服务器上保存的对话？", "删除后不能恢复。") : ("Delete the conversations kept on the server?", "This cannot be undone.")
    }
    public static func conversationsDeleted(chinese: Bool) -> (title: String, text: String) {
        chinese ? ("已删除", "安全审核的副本最迟 30 天后清除。") : ("Deleted", "Safety-review copies are cleared within 30 days.")
    }

    // MARK: The model behind it

    /// The model behind the service's AI, on one line.
    public static func modelNotice(_ notice: ServiceAIModelNotice, chinese: Bool) -> String {
        if notice.filing.isEmpty { return notice.name }
        return chinese ? "\(notice.name)，备案号 \(notice.filing)" : "\(notice.name), filing no. \(notice.filing)"
    }

    /// The label that has to stay beside whatever an AI wrote.
    public static func aiGenerated(chinese: Bool) -> String { chinese ? "内容由 AI 生成" : "AI-generated" }

    /// Shown when the service still knows the account after the user said it was deleted.
    public static func stillThere(chinese: Bool) -> String {
        chinese ? "这个账号还在，尚未注销。" : "The account is still there; it has not been deleted."
    }

    /// A message for the user. The service's own messages are not shown: they are in one language only.
    public static func message(for error: ServiceError, chinese: Bool) -> String {
        func pick(_ zh: String, _ en: String) -> String { chinese ? zh : en }
        if error.isDeviceRemoved { return pick("这台设备已从账号里移除，请重新登录。", "This device was removed from the account. Sign in again.") }
        switch error.code {
        case "invalid_address": return serverInvalid(chinese: chinese)
        case "address_needs_https": return serverNeedsHTTPS(chinese: chinese)
        case "store_locked": return pick("登录信息暂时读不出来，请稍后再试，或重新登录。", "The sign-in on this device cannot be read right now. Try again later, or sign in again.")
        case "bad_response": return pick("服务返回了无法识别的内容。", "The service sent an unexpected response.")
        case "sign_in_cancelled": return pick("已取消登录。", "Sign-in was cancelled.")
        case "sign_in_unavailable": return pick("登录页打不开，请再试一次。", "The sign-in page could not be opened. Try again.")
        case "sign_in_mismatch": return pick("登录页返回的内容与这次登录不符，已停止。请重新登录。", "The sign-in page answered for a different request. Sign in again.")
        case "account_client_unknown": return pick("这个服务还不接受本应用登录。", "This service does not accept sign-ins from this app yet.")
        case "account_wrong_password": return pick("密码不正确。", "The password is not correct.")
        case "account_reauth_required": return pick("这个账号没有密码，需要在账号页上重新登录后注销。", "This account has no password. Sign in again on the account page and delete it there.")
        case "account_rate_limited", "ai_rate_limited": return pick("请求太频繁，请稍后再试。", "Too many requests. Try again later.")
        case "service_unavailable": return pick("这个服务暂未开放账号功能。", "This service does not offer accounts right now.")
        case "account_token_invalid", "account_grant_invalid", "signed_out": return pick("登录已失效，请重新登录。", "You have been signed out. Sign in again.")
        case "refresh_busy": return pick("登录正在更新，请稍后再试。", "The sign-in is being renewed. Try again in a moment.")
        case "network": return pick("无法连接服务，请检查网络后再试。", "Could not reach the service. Check the network and try again.")
        default: return pick("操作失败（\(error.code)）。", "Something went wrong (\(error.code)).")
        }
    }
}
