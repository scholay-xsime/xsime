import Foundation
import RimesCore

/// The account's pages in Settings.
enum AccountPage: String, CaseIterable {
    case account, devices, sync

    var title: String {
        switch self {
        case .account: return "账号"
        case .devices: return "我的设备"
        case .sync: return "设置同步"
        }
    }
}

/// Everything a page can be asked to do.
enum AccountAction: Hashable {
    case signIn, retry, manageInBrowser, signOut, deleteAccount, changeServer
    case useBuiltInAI, showPrivacyNotice, setImprovement(Bool), forgetConversations, reportAnswer
    case rename, pair, allowPairing, declinePairing, closePairing, showProtection
    case remove(DeviceID, name: String)
    case setTyping(DeviceID, Bool), allowTyping
    case setSync(Bool), resetSync, clearSync, explainSync
}

struct AccountButton: Equatable {
    let title: String
    let action: AccountAction
    var isEnabled = true
    /// Nothing happens until it has been in view for this long. For what appears by itself: the
    /// click that is on its way then was meant for something else.
    var delay: TimeInterval = 0
}

struct AccountRow: Equatable {
    enum Control: Equatable {
        case none
        case button(AccountButton)
        case toggle(isOn: Bool, action: AccountAction, isEnabled: Bool)
    }

    let symbol: String
    let title: String
    var value = ""
    /// More about it, shown while the pointer rests on the title.
    var detail = ""
    /// Something to read about it, beside the control.
    var link: AccountButton?
    var control = Control.none
}

/// What a page shows, as data: the page is built anew only when this changes, and tests read it
/// without a window.
enum AccountPageItem: Equatable {
    case heading(String)
    case row(AccountRow)
    /// Something to read at length, with what can be done about it.
    case card(title: String, text: String, isProblem: Bool, buttons: [AccountButton])
    /// A code for the phone to scan, until then.
    case code(String, until: Date)

    var buttons: [AccountButton] {
        switch self {
        case .row(let row):
            guard case .button(let button) = row.control else { return row.link.map { [$0] } ?? [] }
            return [row.link, button].compactMap { $0 }
        case .card(_, _, _, let buttons): return buttons
        case .heading, .code: return []
        }
    }
}

@MainActor
extension AccountPage {
    /// `action` is under way: nothing else can be asked for until it is done. The same goes for
    /// what was asked for on a page that has been left meanwhile.
    func items(_ source: MacAccount, during action: AccountAction? = nil, now: Date = Date()) -> [AccountPageItem] {
        let working = action != nil || source.account.busy
        guard source.account.loaded else {
            guard source.isUnreadable else { return [] }
            return [.card(title: "", text: "读不到这台 Mac 上保存的登录。请确认登录钥匙串已经解锁，然后重试。", isProblem: true,
                          buttons: [AccountButton(title: "重试", action: .retry, isEnabled: !working)])]
        }
        guard source.account.phase == .signedIn else { return signedOut(source, working) }
        var items: [AccountPageItem] = []
        if let error = source.account.error {
            items.append(.card(title: "", text: ServiceText.message(for: error, chinese: true), isProblem: true,
                               buttons: [AccountButton(title: "重试", action: .retry, isEnabled: !working)]))
        }
        switch self {
        case .account: items += account(source, action, working, now)
        case .devices: items += devices(source, action, working)
        case .sync: items += sync(source, working)
        }
        return items
    }

    private func problem(_ text: String) -> AccountPageItem { .card(title: "", text: text, isProblem: true, buttons: []) }

    private func signedOut(_ source: MacAccount, _ working: Bool) -> [AccountPageItem] {
        var items: [AccountPageItem] = []
        if source.account.accountDeleted {
            items.append(.card(title: "账号已注销", text: "本机的词库和设置没有变化。", isProblem: false, buttons: []))
        }
        if let error = source.account.error { items.append(problem(ServiceText.message(for: error, chinese: true))) }
        let isWaiting = source.account.phase == .signingIn
        // A server of the user's own has neither 犀术AI nor members.
        let pitch = source.account.isOfficial ? "登录后直接能用犀术AI，不用填 API Key。会员还可以在自己的手机和电脑之间传文字、同步设置。" : ServiceText.ownServerPitch(chinese: true)
        items.append(.card(
            title: "登录犀术IME 账号",
            text: pitch + "\n\n" + ServiceText.signedOutNote(chinese: true, address: source.account.shownAddress),
            isProblem: false,
            buttons: [AccountButton(title: isWaiting ? "正在等待浏览器里的登录…" : "登录或注册…", action: .signIn, isEnabled: !working && !isWaiting)]))
        if self == .account { items += server(source, working || isWaiting) }
        return items
    }

    /// 服务器地址: the official service, or the user's own server.
    private func server(_ source: MacAccount, _ working: Bool) -> [AccountPageItem] {
        [.heading("服务器"),
         .row(AccountRow(symbol: "server.rack", title: ServiceText.serverTitle(chinese: true), value: ServiceText.serverValue(source.account.shownAddress, chinese: true),
                         control: .button(AccountButton(title: "更改…", action: .changeServer, isEnabled: !working))))]
    }

    // MARK: 账号

    private func account(_ source: MacAccount, _ action: AccountAction?, _ working: Bool, _ now: Date) -> [AccountPageItem] {
        let account = source.account
        let passwordless = account.credentials?.hasPassword == false
        func button(_ title: String, _ action: AccountAction) -> AccountRow.Control {
            .button(AccountButton(title: title, action: action, isEnabled: !working))
        }
        var items: [AccountPageItem] = [
            .heading("账号"),
            .row(AccountRow(symbol: "person.crop.circle", title: passwordless ? "账号" : "邮箱", value: account.credentials?.displayName ?? "",
                            detail: passwordless ? "在 \(source.host) 上添加邮箱和密码" : "在 \(source.host) 上修改密码",
                            control: account.accountPage == nil ? .none : button("在浏览器里管理…", .manageInBrowser))),
        ]
        // Members only. Anybody else sees no row: a membership is granted, never bought here.
        if let membership = account.membership {
            items.append(.row(AccountRow(symbol: "checkmark.seal", title: "会员", value: ServiceText.membershipValidity(membership, chinese: true),
                                         detail: ServiceText.membershipAIBenefit(membership, chinese: true) ?? "")))
        }
        items += builtInAI(source, action, working, now)
        items += server(source, working)
        items += [
            .heading("退出与注销"),
            .row(AccountRow(symbol: "rectangle.portrait.and.arrow.right", title: "退出登录", detail: Self.signOutConsequences, control: button("退出登录…", .signOut))),
            .row(AccountRow(symbol: "person.crop.circle.badge.xmark", title: "注销账号", detail: "永久删除这个账号",
                            control: button("注销账号…", .deleteAccount))),
        ]
        return items
    }

    static let signOutConsequences = "退出后会解除配对，还没收到的文字会丢失。词库和设置不受影响。"

    private func builtInAI(_ source: MacAccount, _ action: AccountAction?, _ working: Bool, _ now: Date) -> [AccountPageItem] {
        let account = source.account
        // Nil from a service that does not offer the choice.
        let improvement: [AccountPageItem] = account.improvement.map { stored in
            // A switch stays where the user put it until the service has answered.
            var isOn = stored
            if case .setImprovement(let wanted) = action { isOn = wanted }
            return [.row(AccountRow(symbol: "wand.and.stars", title: ServiceText.improveName(chinese: true), value: ServiceText.improveNote(chinese: true),
                                    control: .toggle(isOn: isOn, action: .setImprovement(!isOn), isEnabled: !working)))]
        } ?? []
        // Nil while it is not known, and from a service that has no AI.
        guard let allowance = account.aiAllowance else { return improvement.isEmpty ? [] : [.heading(MacBuiltInAI.displayName)] + improvement }
        var items: [AccountPageItem] = [.heading(MacBuiltInAI.displayName)]
        if let problem = source.providerProblem { items.append(self.problem(problem)) }
        let notice = account.privacyPage.map { _ in AccountButton(title: "《隐私说明》", action: .showPrivacyNotice) }
        if account.ai == nil {
            items.append(.row(AccountRow(symbol: "sparkles", title: "文本 AI", value: ServiceText.noAllowance(member: account.membership != nil, chinese: true), link: notice)))
        } else {
            let note = ServiceText.allowanceNote(allowance, chinese: true) ?? ""
            for window in allowance.windows {
                let count = ServiceText.allowanceCount(limit: window.limit, remaining: window.remaining, chinese: true)
                let reset = ServiceText.allowanceReset(window, now: now, chinese: true)
                items.append(.row(AccountRow(symbol: "gauge.with.dots.needle.33percent", title: ServiceText.allowanceTitle(window.period, chinese: true),
                                             value: [count, reset].compactMap { $0 }.joined(separator: " · "), detail: note)))
            }
            items.append(.row(AccountRow(
                symbol: "sparkles", title: "文本 AI", value: source.usesBuiltInAI ? "正在使用" : "", detail: "可以在“连接器”页改用别的 Provider", link: notice,
                control: source.usesBuiltInAI ? .none : .button(AccountButton(title: "用作文本 AI", action: .useBuiltInAI, isEnabled: !working)))))
        }
        items.append(.row(AccountRow(symbol: "cpu", title: "模型", value: ServiceText.modelNotice(source.modelNotice, chinese: true))))
        items += improvement
        items += [
            .row(AccountRow(symbol: "text.bubble", title: ServiceText.deleteConversations(chinese: true),
                            control: .button(AccountButton(title: "删除…", action: .forgetConversations, isEnabled: !working)))),
            .row(AccountRow(symbol: "exclamationmark.bubble", title: "举报犀术AI 的回答",
                            control: .button(AccountButton(title: "写邮件…", action: .reportAnswer, isEnabled: !working)))),
        ]
        return items
    }

    // MARK: 我的设备

    private func symbol(_ platform: DevicePlatform) -> String {
        switch platform {
        case .macos, .windows, .linux: return "desktopcomputer"
        case .ios, .android: return "iphone"
        }
    }

    private func devices(_ source: MacAccount, _ action: AccountAction?, _ working: Bool) -> [AccountPageItem] {
        let state = source.devices.state
        guard state.isLoaded else { return [] }
        var items: [AccountPageItem] = []
        if let problem = state.problem { items.append(self.problem(DeviceLinkText.problem(problem, chinese: true))) }
        items += [
            .heading("这台 Mac"),
            .row(AccountRow(symbol: "desktopcomputer", title: state.name.isEmpty ? MacServicePlace.computerName : state.name,
                            detail: "其他设备上显示的名称", control: .button(AccountButton(title: "改名…", action: .rename, isEnabled: !working)))),
            .heading("配对"),
        ]
        for device in state.devices {
            items.append(.row(AccountRow(symbol: symbol(device.platform), title: device.name, value: DeviceLinkText.status(device, chinese: true),
                                         control: .button(AccountButton(title: "移除…", action: .remove(device.id, name: device.name), isEnabled: !working)))))
            if !device.platform.isComputer, device.status != .waiting { items.append(typing(device, source, action, working)) }
        }
        items += pairing(state, working)
        if !state.unpaired.isEmpty {
            items.append(.heading("账号里的其他设备"))
            items += state.unpaired.map { device in
                .row(AccountRow(symbol: symbol(device.platform), title: device.name, value: DeviceLinkText.status(device, chinese: true)))
            }
        }
        if !state.transfers.isEmpty {
            items.append(.heading("最近发出"))
            items += state.transfers.prefix(5).map { transfer in
                .row(AccountRow(symbol: "paperplane", title: Self.when(transfer.createdAt), value: DeviceLinkText.transfer(transfer, chinese: true)))
            }
        }
        items += [
            .heading("传文字"),
            .row(AccountRow(symbol: "lock", title: "文字怎样保护", control: .button(AccountButton(title: "查看说明…", action: .showProtection)))),
        ]
        return items
    }

    /// Whether this phone may type at the cursor of this Mac.
    private func typing(_ phone: LinkedDevice, _ source: MacAccount, _ action: AccountAction?, _ working: Bool) -> AccountPageItem {
        var isOn = phone.mayType
        if case .setTyping(phone.id, let wanted) = action { isOn = wanted }
        // Without it nothing is typed, and the texts go to the Mailbox.
        let isBlocked = isOn && !source.typingPermission.isGranted()
        return .row(AccountRow(symbol: "character.cursor.ibeam", title: DeviceLinkText.typing(chinese: true), value: isBlocked ? "还缺“辅助功能”权限" : "",
                               detail: DeviceLinkText.typingNote(chinese: true), link: isBlocked ? AccountButton(title: "去打开…", action: .allowTyping) : nil,
                               control: .toggle(isOn: isOn, action: .setTyping(phone.id, !isOn), isEnabled: !working)))
    }

    private static func when(_ date: Date) -> String {
        let formatter = DateFormatter()
        formatter.locale = Locale(identifier: "zh_CN")
        formatter.setLocalizedDateFormatFromTemplate(Calendar.current.isDateInToday(date) ? "jmm" : "MMMdjmm")
        return formatter.string(from: date)
    }

    private func pairing(_ state: DeviceLinkState, _ working: Bool) -> [AccountPageItem] {
        let start = { (title: String) in AccountButton(title: title, action: .pair, isEnabled: !working && state.canSend) }
        switch state.pairing {
        case .idle:
            return [.row(AccountRow(symbol: "qrcode", title: "配对手机", value: state.canSend ? "" : DeviceLinkText.membersOnly(chinese: true),
                                    control: .button(start("显示二维码…"))))]
        case .showing(let code, let until):
            return [.code(code, until: until)]
        case .asking(let name, let platform):
            return [.card(title: DeviceLinkText.pairingQuestion(name: name, platform: platform, chinese: true),
                          text: DeviceLinkText.pairingConsequences(chinese: true), isProblem: false,
                          buttons: [AccountButton(title: "不允许", action: .declinePairing), AccountButton(title: "允许", action: .allowPairing, delay: 1)])]
        case .confirming(let name):
            return [.card(title: "正在和“\(name)”配对…", text: "已允许，正在等手机确认。请让手机上的犀术IME 保持打开。", isProblem: false,
                          buttons: [AccountButton(title: "关闭", action: .closePairing)])]
        case .waiting: // only ever on a phone
            return []
        case .paired(let name):
            return [.card(title: "已和“\(name)”配对", text: "", isProblem: false, buttons: [AccountButton(title: "好", action: .closePairing)])]
        case .failed(let failure):
            return [.card(title: "没有配对", text: DeviceLinkText.pairing(failure, chinese: true), isProblem: true,
                          buttons: [AccountButton(title: "关闭", action: .closePairing), start("重新配对")])]
        }
    }

    // MARK: 设置同步

    private func sync(_ source: MacAccount, _ working: Bool) -> [AccountPageItem] {
        let state = source.devices.state
        guard state.isLoaded else { return [] }
        let isOn = state.sync != .off
        var value = "", problem: String?, canReset = false
        switch state.sync {
        case .off: value = state.canSync ? DeviceLinkText.syncNote(chinese: true) : DeviceLinkText.membersOnly(chinese: true)
        case .working: value = DeviceLinkText.sync(state.sync, hasDevices: false, chinese: true)
        case .upToDate(let date): value = "\(DeviceLinkText.sync(state.sync, hasDevices: false, chinese: true)) · \(Self.when(date))"
        case .waitingForKey, .failed(.rolledBack), .failed(.unreadable):
            problem = DeviceLinkText.sync(state.sync, hasDevices: !state.recipients.isEmpty, chinese: true)
            canReset = true
        case .failed:
            problem = DeviceLinkText.sync(state.sync, hasDevices: !state.recipients.isEmpty, chinese: true)
        }
        var items: [AccountPageItem] = []
        if let clock = state.problem, clock == .clock || clock == .clockBehind {
            items.append(self.problem(DeviceLinkText.problem(clock, chinese: true)))
            // Until it is right no key can come, whatever the other devices do, and a reset would
            // only throw away what they have synced.
            if state.sync == .waitingForKey { problem = nil }
        }
        items += [
            .heading("设置同步"),
            .row(AccountRow(symbol: "arrow.triangle.2.circlepath", title: "在我的设备之间同步设置", value: value,
                            control: .toggle(isOn: isOn, action: .setSync(!isOn), isEnabled: !working && (isOn || state.canSync)))),
        ]
        if let problem {
            items.append(.card(title: "", text: problem, isProblem: state.sync != .waitingForKey,
                               buttons: canReset ? [AccountButton(title: "重置同步…", action: .resetSync, isEnabled: !working && state.canSync)] : []))
        }
        items.append(.heading("会同步的设置"))
        items += SyncedSettings.groups.map { group in
            .row(AccountRow(symbol: Self.symbols[group.id] ?? "gearshape", title: group.title(chinese: true), value: group.detail(chinese: true)))
        }
        items += [
            .heading("服务器上的设置"),
            .row(AccountRow(symbol: "lock", title: "怎样同步和保护", control: .button(AccountButton(title: "查看说明…", action: .explainSync)))),
            .row(AccountRow(symbol: "trash", title: "清空服务器上的设置", control: .button(AccountButton(title: "清空…", action: .clearSync, isEnabled: !working)))),
        ]
        return items
    }

    private static let symbols = ["habits": "keyboard", "translation": "character.bubble", "speech": "speaker.wave.2"]
}
