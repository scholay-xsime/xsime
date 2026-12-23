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
        case .manageInBrowser: if let page = account.accountPage { NSWorkspace.shared.open(page) }
        case .signOut:
            guard await ask(AccountQuestion(title: "退出登录？", text: AccountPage.signOutConsequences, action: "退出登录")) != nil else { return }
            await signOut()
        case .deleteAccount: break

        case .useBuiltInAI:
            if !agreedToBuiltInAI {
                guard await ask(AccountQuestion(title: BuiltInAIConsent.title, text: terms, action: "同意并使用", cancel: "暂不")) != nil else { return }
            }
            useBuiltInAI()
        case .showTerms:
            guard agreedToBuiltInAI else { return await tell("内容去向与保存", terms, ask) }
            // The first button is the one that changes nothing.
            if await ask(AccountQuestion(title: "内容去向与保存", text: terms, cancel: "撤回同意")) == nil { withdrawConsent() }
        case .forgetConversations:
            let question = AccountQuestion(title: "删除保存的对话？", text: "\(host) 上保存的犀术AI 提问和回答会全部删除，不能恢复。本机上的内容不变。", action: "删除")
            guard await ask(question) != nil, await account.forgetConversations() else { return }
            await tell("已删除保存的对话", "", ask)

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
        case .showProtection: await tell("文字怎样保护", DeviceLinkText.protection(chinese: true), ask)

        case .setSync(let isOn):
            if isOn {
                let question = AccountQuestion(title: "打开设置同步？", text: DeviceLinkText.syncExplanation(chinese: true), action: "打开")
                guard await ask(question) != nil else { return }
            }
            await link.setSync(isOn)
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

    private var terms: String { BuiltInAIConsent.text(host: host, model: modelNotice) }

    private func tell(_ title: String, _ text: String, _ ask: Ask) async {
        _ = await ask(AccountQuestion(title: title, text: text, cancel: nil))
    }
}
