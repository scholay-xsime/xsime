import AppKit
import RimesCore

/// Something put to the user before it is done, or told once it has been.
struct AccountQuestion: Equatable {
    let title: String
    var text = ""
    /// The button that goes ahead.
    var action = "好"
    /// The button that does not. Nil when there is nothing to decide.
    var cancel: String? = "取消"
    /// A text to change, for a question that asks for one.
    var field: String?
    /// What an empty field shows.
    var placeholder: String?
}

@MainActor
extension MacAccount {
    /// Nil when the user said no. Otherwise what was typed, or nothing.
    typealias Ask = (AccountQuestion) async -> String?

    /// Does what a page was asked for, after asking what has to be asked. Deleting the account
    /// is not here: it has a sheet of its own.
    func perform(_ action: AccountAction, ask: Ask) async {
        switch action {
        case .signIn: await signIn()
        case .retry:
            if account.loaded { await account.refresh() } else { await load() }
            await link.refresh()
        case .manageInBrowser: if let page = account.accountPage { _ = open(page) }
        case .signOut:
            guard await ask(AccountQuestion(title: "退出登录？", text: AccountPage.signOutConsequences, action: "退出登录")) != nil else { return }
            await signOut()
        case .deleteAccount: break
        case .changeServer:
            let signedIn = account.phase == .signedIn
            let question = AccountQuestion(
                title: ServiceText.serverTitle(chinese: true),
                text: ServiceText.serverNote(chinese: true) + (signedIn ? "\n\n" + ServiceText.serverChangeWarning(chinese: true) : ""),
                action: ServiceText.serverSave(chinese: true), field: account.isOfficial ? "" : address, placeholder: ServiceText.serverPlaceholder())
            guard let typed = await ask(question) else { return }
            guard await account.useServer(typed) else {
                guard let error = account.error else { return }
                account.clearError()
                return await tell("没有更改", ServiceText.message(for: error, chinese: true), ask)
            }

        case .useBuiltInAI: useBuiltInAI()
        case .showPrivacyNotice: if let page = account.privacyPage { _ = open(page) }
        case .setImprovement(let agree):
            guard await account.setImprovement(agree) else { return await tellFailure(agree ? "没有打开" : "没有关掉", ask) }
        case .forgetConversations:
            let question = ServiceText.deleteConversationsQuestion(chinese: true), done = ServiceText.conversationsDeleted(chinese: true)
            guard await ask(AccountQuestion(title: question.title, text: question.text, action: "删除")) != nil else { return }
            guard await account.forgetConversations() else { return await tellFailure("没有删除", ask) }
            await tell(done.title, done.text, ask)
        case .reportAnswer:
            // An empty mail: what was asked and answered is left for the user to add.
            var mail = URLComponents()
            mail.scheme = "mailto"
            mail.path = Self.contact
            mail.queryItems = [URLQueryItem(name: "subject", value: "举报犀术AI 的回答")]
            guard let mail = mail.url, !open(mail) else { return }
            await tell("没有可用的邮件 App", "请把问题和回答写信发到 \(Self.contact)。", ask)

        case .rename:
            let name = devices.state.name
            let question = AccountQuestion(title: "这台 Mac 的名称", text: "你的其他设备上会显示这个名称。", action: "保存", field: name)
            guard let new = await ask(question)?.trimmingCharacters(in: .whitespacesAndNewlines), !new.isEmpty, new != name else { return }
            await link.rename(new)
        case .pair: await link.showCode()
        case .allowPairing:
            await link.allowPairing()
            await link.loadDevices()
        case .declinePairing: await link.declinePairing()
        case .closePairing: await link.closePairing()
        case .remove(let device, let name):
            let question = AccountQuestion(title: "移除“\(name)”？", text: DeviceLinkText.removal(of: name, chinese: true), action: "移除")
            guard await ask(question) != nil else { return }
            await link.remove(device)
        case .setTyping(let phone, let isOn):
            await link.setMayType(isOn, for: phone)
            if isOn, !typingPermission.isGranted() { typingPermission.ask() }
        case .allowTyping: typingPermission.ask()
        case .showProtection: await tell("文字怎样保护", DeviceLinkText.protection(chinese: true), ask)

        case .setSync(let isOn): await link.setSync(isOn)
        case .explainSync: await tell("怎样同步和保护", DeviceLinkText.syncExplanation(chinese: true), ask)
        case .resetSync:
            let question = AccountQuestion(title: "重置同步？", text: DeviceLinkText.resetConsequences(chinese: true), action: "重置同步")
            guard await ask(question) != nil else { return }
            await link.resetSync()
        case .clearSync:
            let question = AccountQuestion(title: "清空服务器上的设置？", text: DeviceLinkText.clearConsequences(chinese: true), action: "清空")
            guard await ask(question) != nil else { return }
            do {
                try await link.clearSync()
                await tell("已清空服务器上的设置", "", ask)
            } catch {
                await tell("没有清空", (error as? DeviceCloudError).map { DeviceLinkText.service($0, retries: false, chinese: true) } ?? "请稍后再试。", ask)
            }
        }
    }

    /// The project's public address, as on the page about 犀术IME.
    static let contact = "pm@scholay.com"

    private func tell(_ title: String, _ text: String, _ ask: Ask) async {
        _ = await ask(AccountQuestion(title: title, text: text, cancel: nil))
    }

    /// Why something was not done. Said where the user asked for it: the page shows errors at
    /// its top, which may be out of sight. A sign-in that has ended meanwhile shows by itself.
    private func tellFailure(_ title: String, _ ask: Ask) async {
        guard account.phase == .signedIn, let error = account.error else { return }
        account.clearError()
        await tell(title, ServiceText.message(for: error, chinese: true), ask)
    }
}
