import AppKit
import RimesCore

/// 信箱「手机」 against an account with no server: the list comes from the stand-in service,
/// and a text goes out once, to the phone that was chosen. With a directory, also a picture
/// of each state.
@MainActor
func runMailboxPhoneSmoke(output: URL?) async -> Bool {
    let inbox = AccountPreviewInbox(), preview = AccountPreview(isMember: true, phoneInbox: inbox)
    let root = FileManager.default.temporaryDirectory.appendingPathComponent("mailbox-phone-\(UUID().uuidString)")
    let shared = MacAccount.shared
    defer {
        MacAccount.shared = shared
        preview.remove()
        try? FileManager.default.removeItem(at: root)
    }
    MacAccount.shared = preview.source
    var problems: [String] = []
    func expect(_ condition: Bool, _ message: String) {
        if !condition { problems.append(message); print("mailbox-phone-smoke: FAILED \(message)") }
    }
    do {
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true, attributes: [.posixPermissions: 0o700])
        try preview.site.signIn()
        await preview.source.account.load()
        let host = MailboxWorkspaceViewController(store: try MailboxStore(storageRoot: root), remembersModule: false,
                                                  isEnabled: { $0 != .mail }, offersPhones: { true })
        let window = NSWindow(contentRect: NSRect(origin: .zero, size: MailboxUI.defaultSize),
                              styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        window.title = HostNames.mailbox
        window.appearance = RimeUI.appKitAppearance
        window.contentViewController = host
        window.setContentSize(MailboxUI.defaultSize)
        _ = HostSwitcherView.install(in: window, current: .mailbox, palette: { .mailbox })
        let page = host.phones
        var opened: [AccountPage] = []
        page.openAccount = { opened.append($0) }
        var staged: String? = "缓冲区里的文字"
        page.bufferText = { staged }

        func picture(_ name: String) {
            guard let output, let frame = window.contentView?.superview else { return }
            frame.layoutSubtreeIfNeeded()
            frame.displayIfNeeded()
            guard let bitmap = frame.bitmapImageRepForCachingDisplay(in: frame.bounds) else { return expect(false, "\(name): bitmap") }
            frame.cacheDisplay(in: frame.bounds, to: bitmap)
            let wrote = (try? bitmap.representation(using: .png, properties: [:])?
                .write(to: output.appendingPathComponent("mailbox-phone-\(name).png"), options: .atomic)) != nil
            expect(wrote, "\(name): picture")
        }
        func settles(_ what: String, _ isTrue: @escaping @MainActor () -> Bool) async {
            let reached = await AccountPreview.wait(until: { isTrue() })
            expect(reached, "\(what); the page shows \(page.snapshotForSmoke)")
        }

        // The rail: 手机 follows 收件, and choosing it is remembered as the page in view.
        let titles = host.navigationRailForSmoke.entries.compactMap { entry -> String? in
            if case .item(let item) = entry { return item.title }
            return nil
        }
        expect(titles == ["终端", "对话", "收件", "手机"], "rail order \(titles)")
        host.navigationRailForSmoke.onSelect?(MailboxPhoneWorkspace.railID)
        expect(host.showsPhones && host.navigationRailForSmoke.selectedID == MailboxPhoneWorkspace.railID, "the rail opens the page")

        // No phone yet: one line and the way to pair one.
        await settles("no phone is not said") { page.snapshotForSmoke.line == "还没有配对的手机。" && page.snapshotForSmoke.button == "配对手机" }
        page.pressPlaceholderForSmoke()
        expect(opened == [.devices], "pairing opens \(opened)")
        picture("none")

        // Two phones, as the account lists them.
        await preview.demo.pair()
        guard let old = await preview.pairAnotherPhone() else { expect(false, "the second phone did not pair"); return false }
        await settles("the phones are not listed") { page.snapshotForSmoke.phones == ["旧手机", "我的 iPhone"] }
        let listed = page.snapshotForSmoke
        expect(listed.details.allSatisfy { $0.hasPrefix("iPhone · 已配对") }, "rows say \(listed.details)")
        // The phone in view stays the one chosen when another joins the list.
        expect(listed.chosen == "我的 iPhone" && !listed.canSend, "the chosen phone stays and nothing can be sent yet: \(listed)")
        page.select(old.id)
        expect(page.snapshotForSmoke.chosen == "旧手机", "choosing the other phone")
        guard let phone = preview.source.devices.state.phones.first(where: { $0.name == "我的 iPhone" }) else { expect(false, "no phone"); return false }
        page.select(phone.id)
        expect(page.snapshotForSmoke.chosen == "我的 iPhone", "choosing a phone")

        // Nothing, or blanks only, cannot be sent.
        page.typeForSmoke("")
        expect(!page.snapshotForSmoke.canSend, "an empty text can be sent")
        page.typeForSmoke("  \n ")
        expect(!page.snapshotForSmoke.canSend, "blanks can be sent")
        page.pressReturnForSmoke()
        page.typeForSmoke("明天十点开会，记得带电脑。")
        expect(page.snapshotForSmoke.canSend, "a text cannot be sent")
        picture("ready")

        // Sent once, to the chosen phone, however often it is asked for.
        page.pressSendForSmoke()
        page.pressSendForSmoke()
        page.pressReturnForSmoke()
        await settles("the text did not arrive") { inbox.received.count == 1 && page.snapshotForSmoke.feedback == "“我的 iPhone”已收到" }
        try? await Task.sleep(nanoseconds: 300_000_000)
        let transfers = preview.source.devices.state.transfers
        expect(inbox.received.map(\.text) == ["明天十点开会，记得带电脑。"], "the phone got \(inbox.received.count) texts")
        expect(transfers.count == 1 && transfers.first?.device == phone.id && transfers.first?.device != old.id, "it went to \(transfers.map(\.deviceName))")
        expect(page.textForSmoke.isEmpty && !page.snapshotForSmoke.canSend, "the sent text stays in the field")
        picture("sent")

        // The Buffer's text on request, and one line where it has none.
        page.pressFromBufferForSmoke()
        expect(page.textForSmoke == "缓冲区里的文字" && page.snapshotForSmoke.canSend, "the Buffer's text is not taken")
        staged = nil
        page.typeForSmoke("")
        page.pressFromBufferForSmoke()
        expect(page.snapshotForSmoke.feedback == "缓冲区里没有文字。" && page.textForSmoke.isEmpty, "an empty Buffer: \(page.snapshotForSmoke.feedback)")
        page.typeForSmoke("重")
        expect(page.snapshotForSmoke.feedback.isEmpty, "a complaint stays while a new text is written")

        // No connection: the text waits and goes out later.
        await preview.demo.cloud.setOffline(true)
        page.typeForSmoke("离线时写的")
        page.pressSendForSmoke()
        await settles("a waiting text is not said") { page.snapshotForSmoke.feedback == "还没发出，连上网络后自动发送" }
        picture("waiting")
        await preview.demo.cloud.setOffline(false)
        await preview.source.link.refresh()
        await settles("the waiting text did not go out") { inbox.received.count == 2 && page.snapshotForSmoke.feedback == "“我的 iPhone”已收到" }

        // A phone that is not fetching now: the text is at the service and waits for it.
        page.select(old.id)
        page.typeForSmoke("给旧手机的")
        page.pressSendForSmoke()
        await settles("a text waiting for its phone is not said") { page.snapshotForSmoke.feedback == "已发出，等待“旧手机”接收" }
        picture("away")
        page.select(phone.id)
        expect(page.snapshotForSmoke.feedback == "“我的 iPhone”已收到", "each phone keeps its own line: \(page.snapshotForSmoke.feedback)")

        // What cannot be sent says why, and stays in the field.
        let long = String(repeating: "长", count: 20_001)
        page.typeForSmoke(long)
        page.pressSendForSmoke()
        await settles("a failure is not said") { page.snapshotForSmoke.feedback == "文字太长，一次最多发送 20,000 字。" }
        expect(page.textForSmoke == long && inbox.received.count == 2, "a text that failed is gone or went out")

        // Not a member: the list stays, sending is off and one line says why.
        await preview.demo.cloud.setMember(false)
        await preview.source.link.refresh()
        page.typeForSmoke("会员到期后写的")
        await settles("the end of the membership is not said") {
            page.snapshotForSmoke.feedback == "这是会员功能。" && !page.snapshotForSmoke.canSend && page.snapshotForSmoke.phones.count == 2
        }
        page.pressSendForSmoke()
        page.pressReturnForSmoke()
        try? await Task.sleep(nanoseconds: 300_000_000)
        expect(inbox.received.count == 2, "a text went out without a membership")
        picture("members")

        // Signed out: one line and the way to sign in.
        await preview.demo.cloud.endSignIns()
        await preview.source.link.refresh()
        await settles("signed out is not said") { page.snapshotForSmoke.line == "请先登录。" && page.snapshotForSmoke.button == "登录" }
        page.pressPlaceholderForSmoke()
        expect(opened.last == .account, "signing in opens \(opened)")
        picture("signed-out")

        // Where accounts are off, the page is not offered, and a remembered choice falls back.
        var offers = true
        let plain = MailboxWorkspaceViewController(store: host.store, remembersModule: false, isEnabled: { $0 != .mail }, offersPhones: { offers })
        plain.selectPhones()
        offers = false
        plain.applyAppearance()
        expect(!plain.showsPhones && plain.navigationRailForSmoke.buttons[MailboxPhoneWorkspace.railID] == nil
               && plain.navigationRailForSmoke.selectedID == MailboxModuleID.inbox.rawValue, "the page stays where accounts are off")
        window.close()
    } catch {
        expect(false, "threw \(error)")
    }
    if problems.isEmpty { print("mailbox-phone-smoke: OK") }
    return problems.isEmpty
}
