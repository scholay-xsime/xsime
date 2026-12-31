import AppKit
import Carbon.HIToolbox
import RimesCore

/// The account's pages and this Mac as a device, driven the way the user drives them: with
/// the pages' own actions, a made-up service and a second device in place of the phone.
@MainActor
func runAccountSmokeTest() async -> Bool {
    let checks: [(String, @MainActor () async throws -> String?)] = [
        ("place", checkAccountPlace), ("machine", checkMachine), ("account", checkAccountPage), ("server", checkServerAddress), ("text AI", checkTextAI),
        ("improvement", checkImprovement), ("questions", checkQuestions), ("devices", checkAccountDevices),
        ("question", checkPairingQuestion), ("ended", checkEndedSignIn),
        ("inbox", checkDeviceInbox), ("settings", checkSyncedSettings), ("sync", checkAccountSync), ("sync-key", checkSyncKey),
    ]
    var isFine = true
    // Side by side: each has an account and stores of its own, and most of the time is waiting.
    // Not all at once, because a slow machine does not keep up with that.
    for group in [checks, typingChecks] {
        let running = group.map { name, check in
            Task { @MainActor () -> String? in
                do { return try await check().map { "\(name): \($0)" } } catch { return "\(name): threw \(error)" }
            }
        }
        for task in running {
            guard let problem = await task.value else { continue }
            print("FAILED: account \(problem)")
            isFine = false
        }
    }
    // Alone: it goes through the Buffer, the Capsule and the Mailbox as the user does.
    var problem: String?
    do { problem = try await checkPhoneSending() } catch { problem = "threw \(error)" }
    if let problem { print("FAILED: account sending: \(problem)") }
    isFine = isFine && problem == nil
    if isFine { print("account smoke: OK") }
    return isFine
}

// MARK: Reading a page

private extension AccountPageItem {
    var texts: [String] {
        switch self {
        case .heading(let title): return [title]
        case .row(let row): return [row.title, row.value, row.detail] + buttons.map(\.title)
        case .card(let title, let text, _, _): return [title, text] + buttons.map(\.title)
        case .code: return []
        }
    }
}

@MainActor
private struct AccountReader {
    let source: MacAccount
    func items(_ page: AccountPage) -> [AccountPageItem] { page.items(source) }
    func row(_ page: AccountPage, _ title: String) -> AccountRow? {
        for case .row(let row) in items(page) where row.title == title { return row }
        return nil
    }
    func button(_ page: AccountPage, _ action: AccountAction) -> AccountButton? { items(page).flatMap(\.buttons).first { $0.action == action } }
    func shows(_ page: AccountPage, _ text: String) -> Bool { items(page).flatMap(\.texts).contains { $0.contains(text) } }

    /// Words no page may use: a membership is granted, never bought, and a text is no message.
    var forbidden: String? {
        for page in AccountPage.allCases {
            if let word = Self.forbidden(in: items(page).flatMap(\.texts)) { return "\(page.rawValue) says \(word)" }
        }
        return nil
    }

    static func forbidden(in texts: [String]) -> String? {
        ["购买", "开通", "升级", "续费", "订阅", "兑换", "价格", "消息", "聊天"].first { word in texts.contains { $0.contains(word) } }
    }
}

/// Answers a page's questions and keeps them.
@MainActor
private final class AccountAnswers {
    var answer: String?
    private(set) var asked: [AccountQuestion] = []
    init(_ answer: String?) { self.answer = answer }
    func ask(_ question: AccountQuestion) async -> String? {
        asked.append(question)
        return answer
    }
}

// MARK: Checks

@MainActor
private func checkAccountPlace() async throws -> String? {
    let usual = MacServicePlace(environment: [:])
    guard usual.accountItem == MacServicePlace.usualAccountItem, usual.devicesItem == MacServicePlace.usualDevicesItem else { return "the usual place changed" }
    let places = [["RIMEBUFFER_USER_DIR": "/tmp/one"], ["RIMEBUFFER_LOCAL_DATA_ROOT": "/tmp/one"],
                  ["RIMEBUFFER_USER_DIR": "/tmp/one", "RIMEBUFFER_LOCAL_DATA_ROOT": "/tmp/two"]].map { MacServicePlace(environment: $0) }
    guard Set((places + [usual, .current]).map(\.accountItem)).count == 5, Set((places + [usual, .current]).map(\.devicesItem)).count == 5
    else { return "a process with its own data shares the keychain items of another" }
    return nil
}

/// The keychain of a Mac may be carried to another one, with the sign-in in it.
@MainActor
private func checkMachine() async throws -> String? {
    let site = AccountPreviewSite(), old = Data("the old Mac".utf8), new = Data("the new Mac".utf8)
    func account(_ host: Data?) -> ServiceAccount { ServiceAccount(store: MacServiceStore(site, host: { host }), transport: site) }
    // A sign-in from before this was written down belongs to the Mac it is found on.
    try site.signIn()
    guard await account(old).credentials() != nil, site.stored.count == 2 else { return "an older sign-in is not used, or not marked" }
    guard await account(old).credentials() != nil else { return "a sign-in is not found again on the same Mac" }
    // Which Mac this is cannot be told: nothing is used, and nothing is lost.
    let before = site.stored
    for unknown in [Data(), nil] {
        let unsure = account(unknown)
        guard await unsure.credentials() == nil, await !unsure.isReadable() else { return "a sign-in was used without knowing whose it is" }
        await unsure.signOut()
    }
    guard site.stored == before else { return "a sign-in was changed without knowing whose it is" }
    // On another Mac. The first look comes from what would have asked the service with it.
    let copy = account(new)
    do {
        _ = try await copy.accessToken()
        return "a copied sign-in gave out a token"
    } catch {}
    guard await copy.credentials() == nil, await copy.isReadable(), site.stored.isEmpty else { return "a copied sign-in is still there" }
    guard site.requestCount == 0 else { return "the service heard of a copied sign-in" }

    // Signing in there works as anywhere, and signing out leaves nothing.
    let model = ServiceAccountModel(account: copy, address: AccountPreviewSite.address, deviceName: "新的 Mac", saveAddress: { _ in })
    await model.signIn { page, _ in
        let state = URLComponents(url: page, resolvingAgainstBaseURL: false)?.queryItems?.first { $0.name == "state" }?.value ?? ""
        return URL(string: "xsime://sign-in?code=preview&state=\(state)")!
    }
    // Looked at before anything reads it, which would write down what is missing.
    guard site.stored.values.contains(new), await account(new).credentials()?.email == "user@example.com" else { return "a new sign-in is not bound to the Mac" }
    await model.signOut()
    guard site.stored.isEmpty else { return "signing out left \(site.stored.keys.sorted())" }
    return nil
}

@MainActor
private func checkAccountPage() async throws -> String? {
    let preview = AccountPreview(isMember: false)
    defer { preview.remove() }
    let source = preview.source, page = AccountReader(source: source), no = AccountAnswers(nil), yes = AccountAnswers("")
    guard AccountPage.allCases.allSatisfy({ page.items($0).isEmpty }) else { return "a page claims something before it is known" }
    // Not known is not signed out.
    preview.site.setLocked(true)
    await source.load()
    guard AccountPage.allCases.allSatisfy({ page.button($0, .signIn) == nil && page.shows($0, "读不到这台 Mac 上保存的登录") }) else { return "a locked keychain looks like something else" }
    preview.site.setLocked(false)
    await source.perform(.retry, ask: no.ask)
    for each in AccountPage.allCases {
        // The account page also says which service it is.
        guard page.items(each).count == (each == .account ? 3 : 1), page.button(each, .signIn)?.isEnabled == true,
              page.shows(each, "不登录也能正常打字。登录和注册在 xsime.com 进行，犀术AI 的回答由阿里云生成。")
        else { return "\(each.rawValue) does not offer to sign in" }
    }
    if let word = page.forbidden { return "signed out, \(word)" }

    // Signed in, and no member.
    await source.perform(.signIn, ask: no.ask)
    guard source.account.phase == .signedIn, page.row(.account, "邮箱")?.value == "user@example.com" else { return "signing in did not arrive" }
    guard page.row(.account, "会员") == nil else { return "an ordinary account is told about a membership" }
    guard page.row(.account, "今天")?.value.hasPrefix("还剩 20 次，共 20 次") == true, page.shows(.account, "ZheJiang-TongYiQianWen-20230901")
    else { return "the allowance or the model is missing" }
    guard await AccountPreview.wait(until: { source.devices.state.isSignedIn }) else { return "the device does not know of the sign-in" }
    guard page.row(.devices, "配对手机")?.value == "这是会员功能。", page.button(.devices, .pair)?.isEnabled == false,
          let sync = page.row(.sync, "在我的设备之间同步设置"), sync.value == "这是会员功能。", sync.control == .toggle(isOn: false, action: .setSync(true), isEnabled: false)
    else { return "a member's function is not marked as one" }
    if let word = page.forbidden { return "signed in, \(word)" }

    // Where the text goes and what is kept can be read. Nothing more is asked for: the user
    // agreed where they signed in.
    let outside = preview.surroundings
    guard page.button(.account, .showPrivacyNotice)?.title == "《隐私说明》" else { return "the privacy notice is not linked" }
    await source.perform(.showPrivacyNotice, ask: no.ask)
    guard outside.opened == [URL(string: "https://xsime.com/privacy/")!], no.asked.isEmpty else { return "the privacy notice opens \(outside.opened)" }

    // Kept conversations go only when the user says so.
    await source.perform(.forgetConversations, ask: no.ask)
    guard preview.site.timesForgotten == 0, let question = no.asked.last, question.title == "删除服务器上保存的对话？",
          question.text == "删除后不能恢复。", question.action == "删除", question.cancel != nil else { return "conversations were deleted without a yes" }
    preview.site.setRefused("/api/ai/v1/messages")
    await source.perform(.forgetConversations, ask: yes.ask)
    guard preview.site.timesForgotten == 0, let sorry = yes.asked.last, sorry.title == "没有删除", !sorry.text.isEmpty, sorry.cancel == nil,
          source.account.error == nil else { return "nobody was told that the conversations are still there" }
    preview.site.setRefused(nil)
    await source.perform(.forgetConversations, ask: yes.ask)
    guard preview.site.timesForgotten == 1, yes.asked.last == AccountQuestion(title: "已删除", text: "安全审核的副本最迟 30 天后清除。", cancel: nil)
    else { return "conversations were not deleted" }

    // A bad answer is reported in a mail the user writes: nothing of it is filled in.
    await source.perform(.reportAnswer, ask: no.ask)
    guard no.asked.count == 1, let mail = outside.opened.last.flatMap({ URLComponents(url: $0, resolvingAgainstBaseURL: false) }), mail.scheme == "mailto",
          mail.path == MacAccount.contact, mail.queryItems == [URLQueryItem(name: "subject", value: "举报犀术AI 的回答")]
    else { return "the mail to report an answer is \(String(describing: outside.opened.last))" }
    outside.canOpen = false
    await source.perform(.reportAnswer, ask: no.ask)
    guard no.asked.last?.title == "没有可用的邮件 App", no.asked.last?.text.contains(MacAccount.contact) == true else { return "without a mail app nobody learns where to write" }

    // A membership the service's owner grants shows by itself, with every period.
    preview.site.setMember(true)
    await source.account.refresh()
    guard page.row(.account, "会员")?.value.hasPrefix("有效期至") == true, page.row(.account, "5 小时内")?.value.contains("恢复") == true,
          page.row(.account, "7 天内") != nil, page.row(.account, "今天") == nil else { return "the membership or its periods are missing" }
    if let word = page.forbidden { return "as a member, \(word)" }

    // Without a connection what is known stays, with a way to try again.
    preview.site.setDown(true)
    await source.account.refresh()
    guard page.button(.account, .retry) != nil, page.row(.account, "会员") != nil else { return "a lost connection changed the page" }
    preview.site.setDown(false)
    await source.perform(.retry, ask: no.ask)
    guard page.button(.account, .retry) == nil else { return "a retry did not clear the problem" }

    await source.perform(.signOut, ask: no.ask)
    guard source.account.phase == .signedIn else { return "signed out without a yes" }
    await source.perform(.signOut, ask: yes.ask)
    guard source.account.phase == .signedOut, yes.asked.last?.text == "退出后会解除配对，还没收到的文字会丢失。词库和设置不受影响。" else { return "signing out left something" }
    guard await AccountPreview.wait(until: { !source.usesBuiltInAI }) else { return "犀术AI is in use without an account" }
    if let word = AccountReader.forbidden(in: (yes.asked + no.asked).flatMap { [$0.title, $0.text, $0.action] }) { return "a question says \(word)" }
    return nil
}

/// Signing in is all it takes to use 犀术AI. Whoever uses another text AI keeps that one.
/// 服务器地址: the official service by default, the user's own server when they set one.
@MainActor
private func checkServerAddress() async throws -> String? {
    let preview = AccountPreview(isMember: true)
    defer { preview.remove() }
    let source = preview.source, page = AccountReader(source: source), no = AccountAnswers(nil), kept = { preview.surroundings.keptAddresses }
    await source.load()
    guard page.row(.account, "服务器地址")?.value == "官方服务", page.button(.account, .changeServer)?.isEnabled == true else { return "signed out, the service is not named" }
    guard page.button(.devices, .changeServer) == nil, page.button(.sync, .changeServer) == nil else { return "the address is on a page it does not belong to" }
    await source.perform(.signIn, ask: no.ask)
    guard source.account.phase == .signedIn, page.row(.account, "会员") != nil, page.row(.account, "服务器地址")?.value == "官方服务" else { return "signed in at the official service, the page is not as before" }

    // Nothing changes without a yes, and whoever is signed in is told what a change does.
    await source.perform(.changeServer, ask: no.ask)
    guard source.account.phase == .signedIn, kept().isEmpty, no.asked.last?.field == "", no.asked.last?.text.contains(ServiceText.serverChangeWarning(chinese: true)) == true
    else { return "the question is \(String(describing: no.asked.last))" }
    // An address that cannot be used changes nothing either, and says why.
    let bad = AccountAnswers("http://example.org")
    await source.perform(.changeServer, ask: bad.ask)
    guard source.account.phase == .signedIn, kept().isEmpty, source.account.error == nil,
          bad.asked.last?.title == "没有更改", bad.asked.last?.text == ServiceText.serverInvalid(chinese: true), bad.asked.last?.cancel == nil
    else { return "an address that cannot be used: \(String(describing: bad.asked.last))" }

    let own = AccountAnswers("192.168.1.20:8443")
    await source.perform(.changeServer, ask: own.ask)
    guard source.account.phase == .signedOut, kept() == ["https://192.168.1.20:8443"], preview.site.stored.isEmpty else { return "the old sign-in is still there, or the address was not kept" }
    guard await AccountPreview.wait(until: { !source.devices.state.isSignedIn }) else { return "this Mac is still a device of the old account" }
    guard page.row(.account, "服务器地址")?.value == "192.168.1.20:8443", page.shows(.account, "你设置的服务器 192.168.1.20:8443"),
          !page.shows(.account, "犀术AI"), !page.shows(.account, "阿里云") else { return "the page does not say whose server it is" }
    if let word = page.forbidden { return "on the user's own server, \(word)" }

    // There nobody is called a member, whatever the server answers.
    await source.perform(.signIn, ask: no.ask)
    guard source.account.phase == .signedIn, source.account.credentials?.address == "https://192.168.1.20:8443" else { return "signing in did not go to the user's server" }
    guard source.account.credentials?.membership != nil, page.row(.account, "会员") == nil else { return "a membership shows on the user's own server" }
    guard page.row(.account, "服务器地址")?.value == "192.168.1.20:8443" else { return "signed in, the server is not named" }
    // Nor is there 犀术AI there: nothing of it on the page, and nothing that types with it.
    await source.account.refresh()
    guard source.account.error == nil, !page.shows(.account, "犀术AI"), !page.shows(.account, "备案号"), !page.shows(.account, ServiceText.improveName(chinese: true)), !source.usesBuiltInAI
    else { return "犀术AI shows on the user's own server" }
    // The field holds the address in use, for a change of one digit.
    await source.perform(.changeServer, ask: no.ask)
    guard no.asked.last?.field == "https://192.168.1.20:8443" else { return "the field is \(String(describing: no.asked.last?.field))" }

    // An empty field is the official service again.
    await source.perform(.changeServer, ask: AccountAnswers("").ask)
    guard source.account.phase == .signedOut, kept() == ["https://192.168.1.20:8443", nil], page.row(.account, "服务器地址")?.value == "官方服务",
          page.shows(.account, "登录和注册在 xsime.com 进行") else { return "the official service did not come back" }
    return nil
}

@MainActor
private func checkTextAI() async throws -> String? {
    let answers = AccountAnswers(nil)
    func signedIn(_ prepare: (AccountPreview) -> Void) async -> AccountPreview? {
        let preview = AccountPreview(isMember: false)
        prepare(preview)
        await preview.source.load()
        await preview.source.perform(.signIn, ask: answers.ask)
        // The Provider list follows the account, and with it what is in use.
        await AccountPreview.settle()
        return AccountReader(source: preview.source).row(.account, "文本 AI") == nil ? nil : preview
    }

    guard let first = await signedIn({ _ in }) else { return "犀术AI is not on the page" }
    defer { first.remove() }
    let page = AccountReader(source: first.source)
    guard first.source.usesBuiltInAI, page.row(.account, "文本 AI")?.value == "正在使用", page.button(.account, .useBuiltInAI) == nil
    else { return "犀术AI is not in use after signing in" }
    // Another one, chosen later: the next look at the account must not undo that.
    first.selection.select(.codexCLI)
    await first.source.account.refresh()
    await AccountPreview.settle()
    guard !first.source.usesBuiltInAI, page.button(.account, .useBuiltInAI)?.title == "用作文本 AI" else { return "the user's choice was undone" }
    // 意识流输入 has a choice of its own, which goes by the AI service, not by the text AI in use.
    guard first.selection.asksBuiltInAI(catalogStore: first.catalog), first.selection.isBuiltInAIChosen else { return "意识流输入 does not ask 犀术AI any more" }

    let others: [(String, (AccountPreview) -> Void)] = [
        ("a chosen one", { $0.selection.select(.codexCLI) }),
        ("a chosen service of the user's own", {
            let route = AIModelRoute(displayName: "Mine", modelID: "mine", adapter: .openAIChatCompletions, capabilities: [.textGeneration])
            let own = AIProviderProfile(displayName: "Mine", baseURL: "https://api.example.com/v1", routes: [route], requiresAPIKey: true)
            guard (try? $0.catalog.upsert(own, secretUpdate: .set("synthetic-own-key"))) != nil else { return }
            $0.selection.selectProviderRoute(profileID: own.id, routeID: route.id)
        }),
        ("a chosen service that is gone", { $0.selection.selectProviderRoute(profileID: UUID(), routeID: UUID()) }),
        ("the one this Mac starts with", { $0.surroundings.usesDefaultAI = true }),
    ]
    for (what, prepare) in others {
        guard let preview = await signedIn(prepare) else { return "\(what): 犀术AI is not on the page" }
        defer { preview.remove() }
        let page = AccountReader(source: preview.source)
        guard !preview.source.usesBuiltInAI, !preview.selection.isBuiltInAIChosen, page.row(.account, "文本 AI")?.value == "",
              page.button(.account, .useBuiltInAI)?.title == "用作文本 AI" else { return "\(what) was replaced by signing in" }
        await preview.source.perform(.useBuiltInAI, ask: answers.ask)
        guard preview.source.usesBuiltInAI, preview.selection.isBuiltInAIChosen, page.row(.account, "文本 AI")?.value == "正在使用"
        else { return "\(what): 犀术AI was not chosen" }
    }

    // Without an allowance there is nothing to use yet. It is there as soon as there is one.
    guard let empty = await signedIn({ $0.site.setAllowance([["period": "day", "limit": 0, "remaining": 0]]) }) else { return "an account without an allowance hears nothing" }
    defer { empty.remove() }
    let without = AccountReader(source: empty.source)
    guard !empty.source.usesBuiltInAI, !empty.selection.isChosen, without.button(.account, .useBuiltInAI) == nil,
          without.row(.account, "文本 AI")?.value == ServiceText.noAllowance(member: false, chinese: true), without.button(.account, .showPrivacyNotice) != nil
    else { return "an account without an allowance is offered 犀术AI" }
    empty.site.setMember(true)
    await empty.source.account.refresh()
    await AccountPreview.settle()
    guard empty.source.usesBuiltInAI else { return "a new allowance is not used" }
    guard answers.asked.isEmpty else { return "something was asked: \(answers.asked[0].title)" }
    // It goes with the account, and comes back with it.
    await empty.source.perform(.signOut, ask: AccountAnswers("退出登录").ask)
    guard await AccountPreview.wait(until: { !empty.source.usesBuiltInAI }) else { return "犀术AI is in use after signing out" }
    await empty.source.perform(.signIn, ask: answers.ask)
    guard await AccountPreview.wait(until: { empty.source.usesBuiltInAI }), answers.asked.isEmpty else { return "犀术AI is not in use after signing in again" }
    return nil
}

/// The switch shows what the service holds to.
@MainActor
private func checkImprovement() async throws -> String? {
    let preview = AccountPreview(isMember: false)
    defer { preview.remove() }
    let source = preview.source, page = AccountReader(source: source), answers = AccountAnswers(nil)
    let title = "帮助改进犀术AI", note = "关掉后，对话只为安全审核保留 30 天。"
    func isOn(during action: AccountAction? = nil) -> Bool? {
        for case .row(let row) in AccountPage.account.items(source, during: action) where row.title == title {
            guard case .toggle(let isOn, let next, let isEnabled) = row.control, row.value == note, next == .setImprovement(!isOn),
                  isEnabled == (action == nil && !source.account.busy) else { return nil }
            return isOn
        }
        return nil
    }
    // The allowance is not known: the switch does not depend on it.
    preview.site.setRefused("/api/ai/session")
    await source.load()
    await source.perform(.signIn, ask: answers.ask)
    guard page.row(.account, "文本 AI") == nil, page.items(.account).contains(.heading("犀术AI")), isOn() == true else { return "the switch is missing, or not on" }
    preview.site.setRefused(nil)
    await source.account.refresh()
    guard page.row(.account, "文本 AI") != nil, isOn() == true, preview.site.choicesMade.isEmpty else { return "the switch is not on from the start" }

    // It stays where the user put it while the service is asked.
    guard isOn(during: .setImprovement(false)) == false, isOn(during: .retry) == true else { return "the switch jumps back while the service is asked" }
    await source.perform(.setImprovement(false), ask: answers.ask)
    guard isOn() == false, preview.site.choicesMade == [.init(agree: false, notice: BuiltInAI.improveNotice)] else { return "the switch was not turned off" }
    // Turned on again somewhere else.
    preview.site.setImprovement(true)
    await source.account.refresh()
    guard isOn() == true, answers.asked.isEmpty else { return "the switch does not follow the service" }

    preview.site.setRefused("/api/account/improve")
    await source.perform(.setImprovement(false), ask: answers.ask)
    guard isOn() == true, answers.asked.last?.title == "没有关掉", answers.asked.last?.cancel == nil, answers.asked.last?.text.isEmpty == false,
          source.account.error == nil else { return "nobody was told that the switch is still on" }
    preview.site.setRefused(nil)
    await source.perform(.setImprovement(false), ask: answers.ask)
    preview.site.setRefused("/api/account/improve")
    await source.perform(.setImprovement(true), ask: answers.ask)
    guard isOn() == false, answers.asked.count == 2, answers.asked.last?.title == "没有打开" else { return "nobody was told that the switch is still off" }
    preview.site.setRefused(nil)

    // On the page itself, pressed as the user does it.
    let view = AccountSettingsPage(.account, source: source)
    func shown() -> AccountRow.Control? {
        for case .row(let row) in view.items where row.title == title { return row.control }
        return nil
    }
    func press() {
        func find(_ view: NSView) -> RimeFixedAccentSwitch? { view as? RimeFixedAccentSwitch ?? view.subviews.lazy.compactMap(find).first }
        if let control = find(view) { control.sendAction(control.action, to: control.target) }
    }
    preview.site.setHeld("/api/account/improve")
    press()
    guard await AccountPreview.wait(until: { shown() == .toggle(isOn: true, action: .setImprovement(false), isEnabled: false) }), isOn() == false
    else { return "the page does not show what was just asked for" }
    // Going to another page and back makes a new one, which knows nothing of what the old one asked for.
    guard await AccountPreview.wait(until: { source.account.busy }), page.button(.account, .signOut)?.isEnabled == false,
          page.button(.account, .forgetConversations)?.isEnabled == false else { return "a page opened meanwhile offers what would not be done" }
    preview.site.setRefused("/api/account/improve")
    preview.site.setHeld(nil)
    guard await AccountPreview.wait(until: { shown() == .toggle(isOn: false, action: .setImprovement(true), isEnabled: true) }) else { return "the page keeps what did not happen" }
    preview.site.setRefused(nil)
    press()
    guard await AccountPreview.wait(until: { shown() == .toggle(isOn: true, action: .setImprovement(false), isEnabled: true) }), isOn() == true
    else { return "the page's switch does nothing" }
    guard page.button(.account, .signOut)?.isEnabled == true else { return "signing out stays impossible" }

    // A service that does not offer the choice. Asked until it has said so: after a choice that
    // failed the account asks by itself, and while that goes on nobody else does.
    preview.site.setImprovement(nil)
    guard await AccountPreview.wait(until: {
        await source.account.refresh()
        return page.row(.account, title) == nil && shown() == nil
    }), page.row(.account, "删除我的对话") != nil else { return "a switch without a service behind it" }
    return nil
}

/// What the page itself draws and does: the link, the questions, and one thing at a time.
@MainActor
private func checkQuestions() async throws -> String? {
    let preview = AccountPreview(isMember: true)
    defer { preview.remove() }
    let source = preview.source, site = preview.site
    try site.signIn()
    await source.account.load()
    await AccountPreview.settle()
    let page = AccountSettingsPage(.account, source: source)
    let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 700, height: 900), styleMask: [.titled], backing: .buffered, defer: true)
    window.isReleasedWhenClosed = false
    window.contentView = page

    var open: (alert: NSAlert, reply: CheckedContinuation<NSApplication.ModalResponse, Never>)?
    page.present = { alert, _ in await withCheckedContinuation { open = (alert, $0) } }
    func isAsked(_ title: String) async -> Bool { await AccountPreview.wait { open?.alert.messageText == title } }
    func answer(_ title: String) -> Bool {
        guard let (alert, reply) = open, let number = alert.buttons.firstIndex(where: { $0.title == title }) else { return false }
        open = nil
        reply.resume(returning: NSApplication.ModalResponse(rawValue: NSApplication.ModalResponse.alertFirstButtonReturn.rawValue + number))
        return true
    }
    func all(_ view: NSView) -> [NSView] { [view] + view.subviews.flatMap(all) }
    func press(_ title: String) -> Bool {
        guard let button = all(page).compactMap({ $0 as? NSButton }).first(where: { $0.title == title }), button.isEnabled else { return false }
        button.performClick(nil)
        return true
    }
    func isFree() -> Bool { page.items.flatMap(\.buttons).allSatisfy(\.isEnabled) }

    guard press("《隐私说明》"), await AccountPreview.wait(until: { !preview.surroundings.opened.isEmpty }), preview.surroundings.opened == [source.account.privacyPage]
    else { return "the link opens \(preview.surroundings.opened)" }
    guard await AccountPreview.wait(until: isFree), press("删除…"), await isAsked("删除服务器上保存的对话？"), !isFree(), !press("写邮件…"), answer("取消")
    else { return "nobody is asked before conversations go" }
    guard await AccountPreview.wait(until: isFree), open == nil, site.timesForgotten == 0 else { return "conversations were deleted after a no" }
    guard press("删除…"), await isAsked("删除服务器上保存的对话？"), answer("删除"), await isAsked("已删除"), site.timesForgotten == 1 else { return "conversations were not deleted" }
    // The page behind the last word shows how things stand now.
    guard isFree(), open?.alert.buttons.map(\.title) == ["好"], answer("好") else { return "the page is still at work behind the last word" }

    // Once pressed, a switch is taken at its word: a second press has nothing to add.
    guard let control = all(page).compactMap({ $0 as? RimeFixedAccentSwitch }).first else { return "there is no switch" }
    control.sendAction(control.action, to: control.target)
    control.sendAction(control.action, to: control.target)
    guard await AccountPreview.wait(until: { isFree() && source.account.improvement == false }), site.choicesMade.map(\.agree) == [false] else { return "two presses gave \(site.choicesMade.map(\.agree))" }
    return nil
}

@MainActor
private func checkAccountDevices() async throws -> String? {
    let preview = AccountPreview(isMember: true)
    defer { preview.remove() }
    let source = preview.source, page = AccountReader(source: source), yes = AccountAnswers(""), phone = preview.demo.phone
    try preview.site.signIn()
    await source.account.load()
    await source.link.loadDevices()
    guard await AccountPreview.wait(until: { source.devices.state.canSend && phone.state.canSend }) else { return "the devices did not start" }

    func code() -> String? {
        for case .code(let code, let until) in page.items(.devices) where until > Date() { return code }
        return nil
    }
    // The user says no.
    await source.perform(.pair, ask: yes.ask)
    guard await AccountPreview.wait(until: { code() != nil }), let first = code() else { return "no code is shown" }
    guard AccountSettingsPage.picture(of: first) != nil else { return "the code cannot be drawn" }
    await phone.link.scan(first)
    guard await AccountPreview.wait(until: { page.button(.devices, .allowPairing) != nil }) else { return "the Mac does not ask" }
    guard page.shows(.devices, "我的 iPhone"), source.devices.state.phones.isEmpty else { return "a phone was paired before it was allowed" }
    await source.perform(.declinePairing, ask: yes.ask)
    guard await AccountPreview.wait(until: { page.button(.devices, .pair) != nil }), source.devices.state.phones.isEmpty,
          await AccountPreview.wait(until: { phone.state.pairing == .failed(.declined) }) else { return "declining did not stop the pairing" }
    await phone.link.closePairing()

    // And yes.
    await source.perform(.pair, ask: yes.ask)
    guard await AccountPreview.wait(until: { code() != nil }), let second = code(), second != first else { return "a code is used twice" }
    await phone.link.scan(second)
    guard await AccountPreview.wait(until: { page.button(.devices, .allowPairing) != nil }) else { return "the Mac does not ask again" }
    await source.perform(.allowPairing, ask: yes.ask)
    guard await AccountPreview.wait(until: { !source.devices.state.phones.isEmpty }), page.row(.devices, "我的 iPhone")?.value == "已配对" else { return "the phone is not listed" }
    await source.perform(.closePairing, ask: yes.ask)
    if let word = page.forbidden { return word }

    // This Mac gets another name, which the phone sees.
    let name = AccountAnswers("客厅的 Mac")
    await source.perform(.rename, ask: name.ask)
    guard name.asked.first?.field == "书房的 Mac", await AccountPreview.wait(until: { page.row(.devices, "客厅的 Mac") != nil }) else { return "the name did not change" }

    // A clock that is days behind: what the phone has to hear cannot go out, and both pages say why.
    let late = "这台设备的时间不对，请设为自动。"
    guard !page.shows(.devices, late), !page.shows(.sync, late) else { return "the time is called wrong" }
    guard await preview.fallBehind() else { return "a clock that is behind goes unnoticed" }
    guard page.shows(.devices, late), page.shows(.sync, late) else { return "a clock that is behind is not told" }

    // Removing asks first and says what it does.
    guard let device = source.devices.state.phones.first else { return "the phone is gone" }
    let no = AccountAnswers(nil)
    await source.perform(.remove(device.id, name: device.name), ask: no.ask)
    guard no.asked.first?.text.contains("需要重新登录并配对") == true, !source.devices.state.phones.isEmpty else { return "removed without a yes" }
    await source.perform(.remove(device.id, name: device.name), ask: yes.ask)
    guard await AccountPreview.wait(until: { source.devices.state.phones.isEmpty }) else { return "the phone was not removed" }
    return nil
}

/// The question for a phone comes up by itself, maybe while the user is typing. And it goes
/// with the page it is on.
@MainActor
private func checkPairingQuestion() async throws -> String? {
    let preview = AccountPreview(isMember: true)
    defer { preview.remove() }
    let source = preview.source, phone = preview.demo.phone
    try preview.site.signIn()
    await source.account.load()
    let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 700, height: 700), styleMask: [.titled], backing: .buffered, defer: true)
    window.isReleasedWhenClosed = false
    window.contentView = AccountSettingsPage(.devices, source: source)
    guard await AccountPreview.wait(until: { source.devices.state.canSend && phone.state.canSend }) else { return "the devices did not start" }

    func button(_ title: String) -> NSButton? {
        func all(_ view: NSView) -> [NSView] { [view] + view.subviews.flatMap(all) }
        return window.contentView.map(all)?.compactMap { $0 as? NSButton }.first { $0.title == title }
    }
    func ask() async -> Bool {
        await source.link.showCode()
        guard case .showing(let code, _) = source.devices.state.pairing else { return false }
        await phone.link.scan(code)
        return await AccountPreview.wait(until: { button("允许") != nil })
    }
    guard await ask(), let allow = button("允许"), let decline = button("不允许") else { return "the page does not ask" }
    guard !allow.isEnabled else { return "it can be allowed the moment it appears" }
    guard decline.isEnabled else { return "it cannot be declined at once" }
    allow.performClick(nil)
    guard allow.keyEquivalent.isEmpty, decline.keyEquivalent.isEmpty, window.defaultButtonCell == nil else { return "a key can allow it" }
    guard await AccountPreview.wait(until: { button("允许")?.isEnabled == true }), source.devices.state.phones.isEmpty else { return "it can never be allowed, or was by a click that came too early" }
    // The page is drawn anew when something else on it changes. That is no new question.
    let before = button("允许")
    await source.link.rename("改了名字")
    guard await AccountPreview.wait(until: { button("允许") !== before }), let allow = button("允许"), allow.isEnabled else { return "a page drawn anew starts over" }
    allow.performClick(nil)
    guard await AccountPreview.wait(until: { source.devices.state.phones.first?.status == .paired }) else { return "the button does nothing" }
    await phone.link.closePairing()

    // Left with nothing on it, the page has no say in what begins after that.
    window.contentView = NSView()
    await source.link.showCode()
    guard case .showing(let code, _) = source.devices.state.pairing else { return "no code" }
    try await Task.sleep(nanoseconds: 600_000_000)
    guard case .showing(code, _) = source.devices.state.pairing else { return "a page that had nothing on it ended the pairing" }
    // Settings may put another page of the same kind in its place: the code stays good.
    window.contentView = AccountSettingsPage(.devices, source: source)
    window.contentView = AccountSettingsPage(.devices, source: source)
    try await Task.sleep(nanoseconds: 600_000_000)
    guard case .showing(code, _) = source.devices.state.pairing else { return "a new page ended the pairing" }
    // Gone from the screen, it is void.
    window.contentView = NSView()
    guard await AccountPreview.wait(until: { source.devices.state.pairing == .idle }) else { return "a code is good that nobody sees" }
    // And a phone that is asking hears no.
    window.contentView = AccountSettingsPage(.devices, source: source)
    guard await ask() else { return "the page does not ask again" }
    window.contentView = NSView()
    guard await AccountPreview.wait(until: { phone.state.pairing == .failed(.declined) }) else { return "a phone is left waiting" }

    // Signing out ends the pairing from before as well.
    guard source.devices.state.phones.count == 1 else { return "declining undid an earlier pairing" }
    await source.perform(.signOut, ask: AccountAnswers("").ask)
    guard await AccountPreview.wait(until: { source.devices.state.devices.isEmpty }) else { return "the pairing outlives signing out" }
    return nil
}

/// The connection hears first that the service has ended the sign-in. The page follows, and the
/// pairing stays for when the user signs in again.
@MainActor
private func checkEndedSignIn() async throws -> String? {
    let preview = AccountPreview(isMember: true)
    defer { preview.remove() }
    let source = preview.source
    try preview.site.signIn()
    await source.account.load()
    await preview.demo.pair()
    guard await AccountPreview.wait(until: { source.devices.state.phones.first?.status == .paired }) else { return "the devices are not paired" }
    try preview.site.delete("site-credentials")
    await preview.demo.cloud.endSignIns()
    guard await AccountPreview.wait(until: { source.account.phase == .signedOut }) else { return "the page goes on showing a sign-in that has ended" }
    guard source.devices.state.phones.count == 1 else { return "the service can undo a pairing by ending the sign-in" }

    // Found out while something else is asked for: the page says it, and nothing beside it.
    let other = AccountPreview(isMember: false), yes = AccountAnswers("")
    defer { other.remove() }
    try other.site.signIn()
    await other.source.account.load()
    try other.site.delete("site-credentials")
    await other.source.perform(.forgetConversations, ask: yes.ask)
    guard other.source.account.phase == .signedOut, other.source.account.error != nil, yes.asked.count == 1 else { return "a sign-in that has ended is told as a failure to delete" }
    return nil
}

@MainActor
private func checkDeviceInbox() async throws -> String? {
    let folder = FileManager.default.temporaryDirectory.appendingPathComponent("RIMES-device-inbox-\(UUID().uuidString)", isDirectory: true)
    defer { try? FileManager.default.removeItem(at: folder) }
    let mailbox = try MailboxStore(storageRoot: folder), bus = InboundBus(mailboxStore: mailbox), buffer = BufferModel.shared
    let wasEnabled = buffer.enabled
    defer { buffer.discardForPrivacy(); buffer.enabled = wasEnabled }
    buffer.enabled = true
    buffer.discardForPrivacy()

    let inbox = MacDeviceInbox(bus: { bus })
    let preview = AccountPreview(isMember: true, inbox: inbox)
    defer { preview.remove() }
    try preview.site.signIn()
    await preview.source.account.load()
    await preview.demo.pair()
    let phone = preview.demo.phone
    guard await AccountPreview.wait(until: { !phone.state.computers.isEmpty }), let mac = phone.state.computers.first else { return "the devices are not paired" }

    // A text waits for the user, in the Mailbox and nowhere else.
    _ = try await phone.link.send("会议改到三点", title: "备忘", to: mac.id)
    guard await AccountPreview.wait(until: { bus.pendingCount == 1 }), let item = bus.pending.first else { return "a text did not arrive" }
    guard item.text == "会议改到三点", item.title == "备忘", case .remotePeer(let device, let name) = item.origin, name == "我的 iPhone", !item.origin.allowsRemoteMirror
    else { return "a text does not say where it is from" }
    guard buffer.blocks.isEmpty else { return "a text went into the Buffer by itself" }
    guard let thread = mailbox.snapshot.threads.first, mailbox.snapshot.threads.count == 1, thread.source.deviceID == device, thread.source.displayName == "我的 iPhone",
          MailboxToastStateRules.completionLabel(threadID: thread.id, snapshot: mailbox.snapshot) == "收到来自“我的 iPhone”的文字 · 点击查看"
    else { return "the Mailbox does not show the device" }
    guard await AccountPreview.wait(until: { phone.state.transfers.first?.state == .delivered }) else { return "the phone does not hear that it arrived" }

    // The same text once more, as after a crash between storing and answering.
    let again = ReceivedDeviceText(id: "same", text: "同一段", title: "", device: mac.id, deviceName: "我的 iPhone", platform: .ios, sentAt: Date())
    guard await inbox.receive(again) == .accepted, await inbox.receive(again) == .accepted, bus.pendingCount == 2, mailbox.snapshot.threads.count == 2
    else { return "a text that came twice is there twice" }
    // Still the same after the user has dealt with it.
    guard let copy = bus.pending.last, bus.accept(copy.id) != nil, buffer.blocks.map(\.text) == ["同一段"], buffer.blocks.first?.origin.requiresExplicitDelivery == true
    else { return "accepting did not put the text into the Buffer" }
    guard await inbox.receive(again) == .accepted, bus.pendingCount == 1, mailbox.snapshot.threads.count == 2 else { return "a text that was dealt with came back" }

    // After a restart it is still from that device.
    let restarted = InboundBus(mailboxStore: mailbox, restorePendingReviews: true)
    guard restarted.pending.map(\.origin) == [.remotePeer(deviceID: device, name: "我的 iPhone")] else { return "a restart lost where a text is from" }

    // No room: the text stays at the service, and comes once there is some.
    while bus.pendingCount < InboundBus.maxPending { guard bus.submit(origin: .http(source: "x"), text: "占位 \(bus.pendingCount)") != nil else { return "the inbox could not be filled" } }
    bus.onRoom = { if inbox.roomWasMade() { Task { await preview.source.link.inboxHasRoom() } } }
    _ = try await phone.link.send("稍后再来", to: mac.id)
    guard await AccountPreview.wait(until: { inbox.isWaitingForRoom }), !bus.pending.contains(where: { $0.text == "稍后再来" }) else { return "a full inbox took a text" }
    guard let last = bus.pending.last, bus.reject(last.id) else { return "an item could not be turned down" }
    guard await AccountPreview.wait(until: { bus.pending.contains { $0.text == "稍后再来" } }) else { return "a text did not come once there was room" }
    return buffer.blocks.count == 1 ? nil : "a text went into the Buffer by itself"
}

@MainActor
private func checkPhoneSending() async throws -> String? {
    let folder = FileManager.default.temporaryDirectory.appendingPathComponent("RIMES-phone-sending-\(UUID().uuidString)", isDirectory: true)
    let inbox = AccountPreviewInbox(), preview = AccountPreview(isMember: true, phoneInbox: inbox)
    let buffer = BufferModel.shared, window = BufferWindowController.shared, wasEnabled = buffer.enabled, showToast = PhoneSending.showToast
    var told: [(text: String, isProblem: Bool)] = []
    PhoneSending.showToast = { text, isProblem, _ in told.append((text, isProblem)) }
    defer {
        PhoneSending.showToast = showToast
        buffer.discardForPrivacy()
        buffer.enabled = wasEnabled
        preview.remove()
        try? FileManager.default.removeItem(at: folder)
    }
    MacAccount.shared = preview.source
    try preview.site.signIn()
    await preview.source.account.load()
    await preview.source.link.loadDevices()

    // Every place a text can be sent from.
    buffer.enabled = true
    buffer.discardForPrivacy()
    buffer.append("缓冲区里的文字", origin: .rime)
    let button = window.sendToPhoneButtonForSmoke
    let clipboard = ClipboardHistoryModel(configuration: .init(), pasteboard: SilentPasteboard(), schedulesAutomaticPolling: false)
    clipboard.start()
    clipboard.update(windowVisible: true, captureEnabled: true, protection: [])
    _ = clipboard.ingest("https://xsime.com/ime")
    let note = CapsuleRailEntry(id: UUID(), kind: .note, title: "地址", preview: "", updatedAt: Date(), payload: "杭州市\n一号楼", searchText: "")
    let password = CapsuleRailEntry(id: UUID(), kind: .password, title: "GitHub", preview: "••••", updatedAt: Date(), payload: nil, searchText: "")
    let library = CapsuleRailLibrary(loader: { (.success([note]), .success([password])) })
    let capsule = ClipboardHistoryPaneView(model: clipboard, library: library)
    capsule.frame = NSRect(x: 0, y: 0, width: 1000, height: 300)
    library.reload()
    guard await AccountPreview.wait(until: { library.state(for: .note) == .loaded }) else { return "the Capsule did not load" }
    func item(_ tab: CapsuleRailTab) -> NSMenuItem? {
        capsule.selectTab(tab)
        capsule.layoutSubtreeIfNeeded()
        return capsule.actionsMenuForSmoke(at: 0)?.items.first { $0.title.hasPrefix("发送到手机") }
    }
    func pick(_ item: NSMenuItem?) { if let item, item.isEnabled, let action = item.action { NSApp.sendAction(action, to: item.target, from: item) } }
    let mailbox = try MailboxStore(storageRoot: folder), bus = InboundBus(mailboxStore: mailbox)
    func mailboxButton(_ device: String?) -> MailboxActionButton? {
        mailbox.snapshot.threads.first { $0.source.deviceID == device && $0.contentWorkspace == .inbox }.flatMap { mailboxButton($0.id) }
    }
    func mailboxButton(_ thread: UUID) -> MailboxActionButton? {
        let view = MailboxMessagesWorkspace(module: mailbox.thread(id: thread)?.contentWorkspace == .chat ? .chat : .inbox, store: mailbox)
        _ = view.view
        view.selectThread(thread)
        func all(_ view: NSView) -> [NSView] { [view] + view.subviews.flatMap(all) }
        return all(view.view).compactMap { $0 as? MailboxActionButton }.first { $0.title.hasPrefix("发送到手机") }
    }

    // Without a paired phone nobody hears of it.
    window.refresh()
    _ = bus.submit(origin: .http(source: "x"), text: "收件里的文字", title: "收件")
    guard PhoneSending.current == nil, button.isHidden, item(.recent) == nil, item(.saved(.note)) == nil, mailboxButton(nil) == nil
    else { return "it is offered without a phone" }

    await preview.demo.pair()
    guard await AccountPreview.wait(until: { PhoneSending.current != nil }), let phone = PhoneSending.current?.phones.first else { return "it is not offered with a phone" }
    func arrives(_ text: String, title: String = "") async -> Bool {
        if await AccountPreview.wait(until: { inbox.received.last?.text == text && inbox.received.last?.title == title }) { return true }
        // Secure input belongs to the whole Mac: somebody at a password field turns sending off.
        print("waited for “\(title)” \(text); the last to arrive was “\(inbox.received.last?.title ?? "-")” \(inbox.received.last?.text ?? "nothing").",
              "Button on: \(button.isEnabled), secure input: \(IsSecureEventInputEnabled()), told: \(told.map(\.text)), transfers: \(preview.source.devices.state.transfers.map(\.state))")
        return false
    }
    window.refresh()
    guard !button.isHidden, button.isEnabled, button.toolTip == "发送到“我的 iPhone”" else { return "the Buffer does not offer it" }
    button.performClick(nil)
    button.performClick(nil)
    guard await arrives("缓冲区里的文字"), await AccountPreview.wait(until: { told.count == 1 }), told.last?.isProblem == false else { return "the Buffer's text did not arrive" }
    guard inbox.received.count == 1 else { return "a double click sent the text twice" }
    guard buffer.blocks.map(\.text) == ["缓冲区里的文字"] else { return "sending changed the Buffer" }
    buffer.discardForPrivacy()
    window.refresh()
    guard !button.isHidden, !button.isEnabled else { return "an empty Buffer can be sent" }
    // What an AI wrote says so on the phone too, and nothing else does.
    buffer.append("对话里的回答", origin: .plugin(id: MailboxModuleID.chat.pluginKey.rawID))
    window.refresh()
    button.performClick(nil)
    guard await arrives("对话里的回答", title: "AI 生成") else { return "an AI's text arrives without saying so" }
    buffer.discardForPrivacy()
    buffer.append("自己写的原文", origin: .rime)
    defer { DerivedBufferWorkspaceRouter.standIn = nil }
    for (writesWithAI, result, sent, title) in [(true, "AI 的结果", "AI 的结果", "AI 生成"), (false, "本机的译文", "本机的译文", ""), (true, nil, "自己写的原文", "")] {
        DerivedBufferWorkspaceRouter.standIn = LabelSmokeWorkspace(AITextProviderKind.codexCLI.pluginKey, writesWithAI: writesWithAI, TranslationRailSnapshot(
            sourceText: "自己写的原文", outputBlocks: result.map { [TranslationOutputBlock(id: UUID(), text: $0)] } ?? [],
            phase: result == nil ? .translating : .ready, transientThought: result == nil ? "先想一想" : nil))
        window.refresh()
        button.performClick(nil)
        guard await arrives(sent, title: title) else { return "\(sent) arrives as \(inbox.received.last.map { "\($0.title)|\($0.text)" } ?? "nothing")" }
    }
    DerivedBufferWorkspaceRouter.standIn = nil
    buffer.discardForPrivacy()

    pick(item(.saved(.note)))
    guard await arrives("杭州市\n一号楼", title: "地址") else { return "a note did not arrive" }
    pick(item(.recent))
    guard await arrives("https://xsime.com/ime") else { return "a copied text did not arrive" }
    guard item(.saved(.password)) == nil else { return "a password can be sent" }
    mailboxButton(nil)?.performClick(nil)
    guard await arrives("收件里的文字", title: "收件") else { return "a text from the Mailbox did not arrive" }
    let asked = try mailbox.beginAIConversation(source: .codexCLI(), title: "问题", prompt: "问一句")
    _ = try mailbox.completeGeneration(asked, response: "回答一句")
    mailboxButton(asked.threadID)?.performClick(nil)
    guard await arrives("回答一句", title: "AI 生成 · 问题") else { return "an answer from the Mailbox arrives without saying what it is" }
    // Not back to where it came from.
    let own = ReceivedDeviceText(id: "own", text: "手机发来的", title: "", device: phone.id, deviceName: phone.name, platform: .ios, sentAt: Date())
    guard await MacDeviceInbox(bus: { bus }).receive(own) == .accepted, mailbox.snapshot.threads.contains(where: { $0.source.deviceID == phone.id.text }),
          mailboxButton(phone.id.text) == nil else { return "a phone's text is offered to the same phone" }

    // What cannot be sent says why.
    guard let sending = PhoneSending.current else { return "the phone is gone" }
    let tooLong = await sending.result(of: String(repeating: "字", count: DeviceLink.maximumCharacters + 1), subject: "", to: phone)
    guard tooLong.isProblem, tooLong.text.contains("太长") else { return "a long text is not refused" }
    await preview.demo.cloud.setOffline(true)
    let offline = await sending.result(of: "没有网络", subject: "", to: phone)
    guard !offline.isProblem, offline.text.contains("自动发送") else { return "without a connection: \(offline.text)" }
    await preview.demo.cloud.setOffline(false)
    await preview.source.link.refresh()
    guard await arrives("没有网络") else { return "a text was not sent once there was a connection" }
    await preview.demo.cloud.setClock(ahead: 8 * 86_400)
    let late = await sending.result(of: "时间慢了八天", subject: "", to: phone)
    guard late.isProblem, late.text.contains("时间不对") else { return "from a clock that is behind: \(late.text)" }
    await preview.demo.cloud.setClock(ahead: 0)

    // Once the membership has ended it says only that this is for members.
    buffer.append("再来一段", origin: .rime)
    await preview.demo.cloud.setMember(false)
    await preview.source.link.refresh()
    guard await AccountPreview.wait(until: { PhoneSending.current?.isAllowed == false }) else { return "the end of the membership went unnoticed" }
    window.refresh()
    guard !button.isEnabled, button.toolTip == "这是会员功能。", item(.recent)?.isEnabled == false, item(.recent)?.title == "发送到手机（会员功能）",
          mailboxButton(nil)?.isEnabled == false else { return "it can be used without a membership" }
    return nil
}

private final class SilentPasteboard: ClipboardHistoryPasteboardReading {
    var changeCount: Int { 0 }
    func readPlainText() -> String? { nil }
}

@MainActor
private func checkSyncedSettings() async throws -> String? {
    let folder = FileManager.default.temporaryDirectory.appendingPathComponent("RIMES-synced-settings-\(UUID().uuidString)", isDirectory: true)
    let suite = "synced-settings-smoke-\(UUID().uuidString)"
    let defaults = UserDefaults(suiteName: suite)!
    defer {
        defaults.removePersistentDomain(forName: suite)
        try? FileManager.default.removeItem(at: folder)
    }
    let habits = InputHabitsStore(root: folder)
    var reloads = 0
    let settings = MacSyncedSettings(habits: habits, defaults: defaults, notifications: NotificationCenter(), reloadHabits: { reloads += 1 })
    let fifth = SyncedSettings.habit(scheme: "wubi86", option: "rimes_wubi_fifth_code"), wide = SyncedSettings.habit(scheme: "lingxi_wubi", option: "full_shape")

    let untouched = try await settings.values()
    guard Set(untouched.keys) == SyncedSettings.names, untouched[fifth] == .standard, untouched[SyncedSettings.speakTranslation] == .flag(false),
          untouched[SyncedSettings.translationLanguages] == SyncedSettings.languages(source: "zh-Hans", target: "en")
    else { return "an untouched Mac does not report exactly what the page lists" }

    // What the user set for other schemes and options stays.
    try habits.set(true, schema: "builtin:ziranma", option: "simplification")
    try habits.set(true, schema: "imported:wubi86", option: "full_shape")
    try await settings.apply([fifth: .flag(true), wide: .flag(false), SyncedSettings.speakTranslation: .flag(true),
                              SyncedSettings.translationLanguages: SyncedSettings.languages(source: "ja", target: "zh-Hans")])
    let stored = habits.load()
    guard stored["builtin:wubi86", "rimes_wubi_fifth_code"] == true, stored["builtin:lingxi_wubi", "full_shape"] == false, reloads == 1,
          stored["builtin:ziranma", "simplification"] == true, stored["imported:wubi86", "full_shape"] == true,
          PluginConfigurationCatalog.realtimeTranslationSettings(defaults: defaults) == .init(sourceLanguageID: "ja", targetLanguageID: "zh-Hans"),
          BufferSpeechPreferences(defaults: defaults).isEnabled
    else { return "settings from another device were not taken over" }
    guard try await settings.values()[fifth] == .flag(true) else { return "a setting taken over reads differently" }
    try await settings.apply([fifth: .standard])
    guard habits.load()["builtin:wubi86", "rimes_wubi_fifth_code"] == nil else { return "a setting cannot go back to the scheme's own" }

    // A file that cannot be read must not pass for one without preferences.
    try Data("{".utf8).write(to: habits.file)
    guard (try? await settings.values()) == nil else { return "an unreadable file passed for an empty one" }
    return nil
}

/// The key of the settings comes from another device, and a reset is for when none is left. While
/// the clock is wrong neither is what the user has to know.
@MainActor
private func checkSyncKey() async throws -> String? {
    for isLate in [false, true] {
        let preview = AccountPreview(isMember: true, settings: AccountPreviewSettings(), phoneSettings: AccountPreviewSettings())
        defer { preview.remove() }
        let source = preview.source, page = AccountReader(source: source), phone = preview.demo.phone
        func isUpToDate(_ device: DeviceLinkModel) -> Bool { if case .upToDate = device.state.sync { return true } else { return false } }
        try preview.site.signIn()
        await source.account.load()
        await preview.demo.pair()
        await phone.link.setSync(true)
        guard await AccountPreview.wait(until: { isUpToDate(phone) }) else { return "the phone does not sync" }
        await phone.link.stop()
        if isLate { await preview.demo.cloud.setClock(ahead: 8 * 86_400) }
        await source.link.setSync(true)
        guard await AccountPreview.wait(until: { source.devices.state.sync == .waitingForKey && (source.devices.state.problem == .clockBehind) == isLate })
        else { return "the Mac does not wait for the key: \(source.devices.state.sync), \(String(describing: source.devices.state.problem))" }
        guard page.shows(.sync, "这台设备的时间不对") == isLate, page.shows(.sync, "正在等另一台设备交来密钥") != isLate, (page.button(.sync, .resetSync) != nil) != isLate
        else { return isLate ? "with a wrong clock it goes on about the key" : "it does not say what it waits for" }

        // It goes on by itself once the time is right and the phone is there.
        await preview.demo.cloud.setClock(ahead: 0)
        await phone.link.start()
        await source.link.refresh()
        guard await AccountPreview.wait(15, until: { isUpToDate(source.devices) }), !page.shows(.sync, "时间不对"), page.button(.sync, .resetSync) == nil
        else { return "the key does not come: \(source.devices.state.sync)" }

        // What the server has lost no clock brings back: there a reset is the way on, whatever the time.
        guard isLate else { continue }
        try await phone.link.clearSync()
        await source.link.refresh()
        guard await AccountPreview.wait(until: { source.devices.state.sync == .failed(.rolledBack) }), await preview.fallBehind() else { return "the settings are not gone from the server" }
        guard page.shows(.sync, "这台设备的时间不对"), page.button(.sync, .resetSync) != nil else { return "with a wrong clock there is no way on from settings that are gone" }
    }
    return nil
}

@MainActor
private func checkAccountSync() async throws -> String? {
    let folder = FileManager.default.temporaryDirectory.appendingPathComponent("RIMES-account-sync-\(UUID().uuidString)", isDirectory: true)
    let suite = "account-sync-smoke-\(UUID().uuidString)"
    let defaults = UserDefaults(suiteName: suite)!
    defer {
        defaults.removePersistentDomain(forName: suite)
        try? FileManager.default.removeItem(at: folder)
    }
    let habits = InputHabitsStore(root: folder)
    let mine = MacSyncedSettings(habits: habits, defaults: defaults, notifications: NotificationCenter(), reloadHabits: {})
    let fifth = SyncedSettings.habit(scheme: "wubi86", option: "rimes_wubi_fifth_code")
    let theirs = AccountPreviewSettings([fifth: .flag(true)])
    let preview = AccountPreview(isMember: true, settings: mine, phoneSettings: theirs)
    defer { preview.remove() }
    let source = preview.source, page = AccountReader(source: source), phone = preview.demo.phone, no = AccountAnswers(nil), yes = AccountAnswers("")
    try preview.site.signIn()
    await source.account.load()
    await preview.demo.pair()
    guard await AccountPreview.wait(until: { source.devices.state.canSync && !source.devices.state.phones.isEmpty }) else { return "the devices are not paired" }

    // Off until the user turns it on. What that does stands beside the switch, and what syncs
    // below it. The rest can be read, and nothing is asked.
    guard source.devices.state.sync == .off, SyncedSettings.groups.allSatisfy({ page.row(.sync, $0.title(chinese: true)) != nil }) else { return "the list of settings is missing" }
    guard let row = page.row(.sync, "在我的设备之间同步设置"), row.value == "打开后，这台设备会改成和其他设备一样的设置。加密后才上传，服务器读不到。",
          row.control == .toggle(isOn: false, action: .setSync(true), isEnabled: true) else { return "the switch does not say what it does" }
    guard page.button(.sync, .explainSync) != nil else { return "the rest cannot be read" }
    await source.perform(.explainSync, ask: yes.ask)
    guard yes.asked.count == 1, yes.asked[0].text.contains("词库"), yes.asked[0].cancel == nil else { return "what syncs and what does not is not told" }

    await phone.link.setSync(true)
    guard await AccountPreview.wait(until: { if case .upToDate = phone.state.sync { return true } else { return false } }) else { return "the phone does not sync" }
    await source.perform(.setSync(true), ask: no.ask)
    guard no.asked.isEmpty else { return "turning sync on asks for something" }
    guard await AccountPreview.wait(15, until: { if case .upToDate = source.devices.state.sync { return true } else { return false } }) else { return "the Mac does not sync: \(source.devices.state.sync)" }
    guard page.row(.sync, "在我的设备之间同步设置")?.value.hasPrefix("已同步 · ") == true else { return "the page does not say how sync stands" }
    guard habits.load()["builtin:wubi86", "rimes_wubi_fifth_code"] == true else { return "the phone's setting did not reach this Mac" }
    if let word = page.forbidden { return word }

    // And the other way.
    BufferSpeechPreferences(defaults: defaults, notificationCenter: NotificationCenter()).isEnabled = true
    await source.link.settingsChanged()
    guard await AccountPreview.wait(15, until: { theirs.current[SyncedSettings.speakTranslation] == .flag(true) }) else { return "this Mac's setting did not reach the phone" }

    // A service that does not have this yet: both pages say so, for as long as it is so.
    let closed = "这个服务暂未开放。"
    await preview.demo.cloud.setUnavailable(true)
    await source.link.refresh()
    guard await AccountPreview.wait(until: { page.shows(.devices, closed) && page.shows(.sync, closed) }) else { return "a service that is not offered is not told" }
    await preview.demo.cloud.setUnavailable(false)
    await source.link.refresh()
    guard await AccountPreview.wait(until: { !page.shows(.devices, closed) && !page.shows(.sync, closed) }) else { return "a service that is offered now goes unnoticed" }

    await source.perform(.clearSync, ask: yes.ask)
    guard await AccountPreview.wait(until: { source.devices.state.sync == .off }), yes.asked.last?.title == "已清空服务器上的设置",
          habits.load()["builtin:wubi86", "rimes_wubi_fifth_code"] == true else { return "clearing the server changed this Mac, or did not happen" }
    return nil
}
