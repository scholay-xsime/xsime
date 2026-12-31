import AppKit
import RimesCore
import SwiftUI

/// Stands in for the service's account and AI routes, for the previews and the smoke test.
final class AccountPreviewSite: ServiceTransport, ServiceSecretStore, @unchecked Sendable {
    static let address = "https://xsime.com"

    private let lock = NSLock()
    private var secrets: [String: Data] = [:]
    private var membership: Any = NSNull()
    private var windows: [[String: Any]] = []
    private var isDown = false, isLocked = false
    private var refused: String?, held: String?
    private var improve: Bool? = true
    private var choices: [Choice] = []
    private var forgotten = 0, requests = 0

    /// Whether conversations may be used to improve the answers, as the user said it.
    struct Choice: Equatable { let agree: Bool; let notice: String }

    /// What the service was told of that choice.
    var choicesMade: [Choice] { lock.withLock { choices } }
    /// How often the kept conversations were deleted.
    var timesForgotten: Int { lock.withLock { forgotten } }
    /// How often the service was asked for anything.
    var requestCount: Int { lock.withLock { requests } }
    /// What is stored, as it is.
    var stored: [String: Data] { lock.withLock { secrets } }

    func setMember(_ isMember: Bool) {
        lock.withLock {
            membership = isMember ? ["plan": "member", "until": "2027-12-31T16:00:00Z", "entitlements": ["ai", "relay", "sync"]] as [String: Any] : NSNull()
            let soon = ISO8601DateFormatter().string(from: Date().addingTimeInterval(3 * 3600))
            windows = isMember
                ? [["period": "fiveHours", "limit": 100, "remaining": 82, "resetsAt": soon], ["period": "week", "limit": 1000, "remaining": 640, "resetsAt": NSNull()]]
                : [["period": "day", "limit": 20, "remaining": 20, "resetsAt": NSNull()]]
        }
    }

    func setAllowance(_ list: [[String: Any]]) { lock.withLock { windows = list } }
    func setDown(_ down: Bool) { lock.withLock { isDown = down } }
    /// One of the service's paths that answers with an error from now on.
    func setRefused(_ path: String?) { lock.withLock { refused = path } }
    /// One of the service's paths that does not answer until this is taken back.
    func setHeld(_ path: String?) { lock.withLock { held = path } }
    /// Nil for a service that does not offer the choice.
    func setImprovement(_ isOn: Bool?) { lock.withLock { improve = isOn } }
    /// As while the login keychain is locked.
    func setLocked(_ locked: Bool) { lock.withLock { isLocked = locked } }

    /// Stores a session as signing in would, of an account with a password or one of a platform.
    func signIn(hasPassword: Bool = true) throws {
        try write(JSONSerialization.data(withJSONObject: [
            "address": Self.address, "email": hasPassword ? "user@example.com" : "", "identities": hasPassword ? [] : [["platform": "apple", "label": "user"]],
            "accessToken": "access", "accessExpiresAt": Date().timeIntervalSinceReferenceDate + 3000, "refreshToken": "refresh",
        ] as [String: Any]), key: "site-credentials")
    }

    func read(_ key: String) throws -> Data? {
        try lock.withLock {
            guard !isLocked else { throw NSError(domain: NSOSStatusErrorDomain, code: Int(errSecInteractionNotAllowed)) }
            return secrets[key]
        }
    }
    func write(_ data: Data, key: String) throws { lock.withLock { secrets[key] = data } }
    func delete(_ key: String) throws { lock.withLock { secrets[key] = nil } }

    func send(_ request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        while let path = lock.withLock({ held }), path == request.url?.path { try await Task.sleep(nanoseconds: 5_000_000) }
        let answer: [String: Any]? = try lock.withLock {
            requests += 1
            guard !isDown else { throw URLError(.notConnectedToInternet) }
            guard request.url?.path != refused else { return nil }
            var account: [String: Any] = ["email": "user@example.com", "identities": [[String: Any]](), "membership": membership]
            account["improve"] = improve
            switch request.url?.path {
            case "/api/account/token":
                return ["tokenType": "Bearer", "accessToken": "access", "expiresIn": 3600, "refreshToken": "refresh", "account": account]
            case "/api/account/token/revoke": return [:]
            case "/api/account/me": return ["account": account]
            case "/api/ai/session":
                let least = windows.min { ($0["remaining"] as? Int ?? 0) < ($1["remaining"] as? Int ?? 0) }
                return ["signedIn": true, "limit": least?["limit"] ?? 0, "remaining": least?["remaining"] ?? 0, "windows": windows]
            case "/api/ai/v1/messages":
                forgotten += 1
                return ["conversations": "deleted"]
            case "/api/account/improve":
                guard improve != nil, let body = request.httpBody, let said = try JSONSerialization.jsonObject(with: body) as? [String: Any],
                      let agree = said["agree"] as? Bool, let notice = said["notice"] as? String else { return nil }
                choices.append(Choice(agree: agree, notice: notice))
                improve = agree
                return ["improve": agree]
            default: throw URLError(.badURL)
            }
        }
        return (try JSONSerialization.data(withJSONObject: answer ?? ["error": ["code": "service_failed", "message": ""]]),
                HTTPURLResponse(url: request.url!, statusCode: answer == nil ? 503 : 200, httpVersion: nil, headerFields: nil)!)
    }
}

/// An account with a Mac and a phone and no server. Every store it uses is its own.
@MainActor
final class AccountPreview {
    let site = AccountPreviewSite()
    let demo: DeviceLinkDemo
    let source: MacAccount
    let selection: AITextConnectorSelectionStore
    let catalog: AIProviderProfileCatalogStore
    let surroundings = Surroundings()
    /// The Mac's clipboard for the phone: a pasteboard of this preview's own, never the user's.
    let clipboard: MacClipboardFetch
    let pasteboard = NSPasteboard(name: NSPasteboard.Name("org.scholay.rimes.account-preview-\(UUID().uuidString)"))
    private let defaults: UserDefaults
    private let suite = "account-preview-\(UUID().uuidString)"
    private let folder = FileManager.default.temporaryDirectory.appendingPathComponent("RIMES-account-preview-\(UUID().uuidString)", isDirectory: true)

    /// What the account finds on this Mac beside itself.
    final class Surroundings: @unchecked Sendable {
        /// Whether the text AI this Mac starts with has been set up.
        var usesDefaultAI = false
        /// Whether there is an app for what is opened.
        var canOpen = true
        var opened: [URL] = []
        /// What was kept as the user's own server, in order: nil for the official service.
        var keptAddresses: [String?] = []
        /// What the Mac told its user about a phone that fetched the clipboard.
        var notices: [String] = []
        /// How often the pasteboard was looked at for a phone.
        var pasteboardReads = 0
        /// What the Capsule's clipboard history holds, the newest first.
        var clipboardHistory: [DeviceClipboardItem] = []
        /// A password is being typed, or the screen is locked.
        var isProtected = false
        /// What was written to the log about that, from whatever thread.
        private let lock = NSLock()
        private var lines: [String] = []
        var log: [String] { lock.withLock { lines } }
        func addLog(_ line: String) { lock.withLock { lines.append(line) } }
    }

    init(isMember: Bool, inbox: MacDeviceInbox? = nil, phoneInbox: DeviceTextInbox? = nil,
         settings: SyncedSettingsSource? = nil, phoneSettings: SyncedSettingsSource? = nil) {
        site.setMember(isMember)
        defaults = UserDefaults(suiteName: suite)!
        clipboard = MacClipboardFetch(defaults: defaults,
                                      pasteboard: { [pasteboard, surroundings] in
                                          surroundings.pasteboardReads += 1
                                          return pasteboard
                                      },
                                      history: { [surroundings] in surroundings.clipboardHistory }, isProtected: { [surroundings] in surroundings.isProtected },
                                      notice: { [surroundings] in surroundings.notices.append($0) }, log: { [surroundings] in surroundings.addLog($0) })
        demo = DeviceLinkDemo(isMember: isMember, computerInbox: inbox, phoneInbox: phoneInbox, computerSettings: settings, phoneSettings: phoneSettings,
                              computerClipboard: clipboard)
        selection = AITextConnectorSelectionStore(defaults: defaults)
        catalog = AIProviderProfileCatalogStore(rootDirectory: folder, legacyConfigurationStore: OpenAICompatibleConfigurationStore(rootDirectory: folder))
        source = MacAccount(
            account: ServiceAccountModel(account: ServiceAccount(store: site, transport: site), address: AccountPreviewSite.address, deviceName: "书房的 Mac",
                                         saveAddress: { [surroundings] in surroundings.keptAddresses.append($0) }),
            devices: demo.computer, inbox: inbox, clipboardFetch: clipboard, selection: selection, catalog: catalog,
            usesDefaultAI: { [surroundings] in surroundings.usesDefaultAI },
            browser: { page, _ in
                // What the site's page answers with once the user has signed in.
                let state = URLComponents(url: page, resolvingAgainstBaseURL: false)?.queryItems?.first { $0.name == "state" }?.value ?? ""
                return URL(string: "xsime://sign-in?code=preview&state=\(state)")!
            },
            open: { [surroundings] in
                surroundings.opened.append($0)
                return surroundings.canOpen
            })
    }

    /// Another phone of the account, which the Mac trusts.
    func pairAnotherPhone() async -> LinkedDevice? {
        let phone = DeviceLink.inMemory(demo.cloud, platform: .ios, name: "旧手机"), mac = demo.computer
        await mac.link.showCode()
        guard case .showing(let code, _) = await mac.link.currentState.pairing else { return nil }
        await phone.scan(code)
        guard await Self.wait(until: { if case .asking = mac.state.pairing { return true } else { return false } }) else { return nil }
        await mac.link.allowPairing()
        guard await Self.wait(until: { if case .paired = mac.state.pairing { return true } else { return false } }) else { return nil }
        await mac.link.closePairing()
        return mac.state.phones.first { $0.name == "旧手机" }
    }

    /// Lets the Mac find out that its clock is behind: what the phone has to hear of another one's
    /// removal does not go out.
    func fallBehind() async -> Bool {
        guard let old = await pairAnotherPhone() else { return false }
        await demo.cloud.setClock(ahead: 8 * 86_400)
        await demo.computer.link.remove(old.id)
        return await Self.wait(until: { [demo] in demo.computer.state.problem == .clockBehind })
    }

    func remove() {
        pasteboard.releaseGlobally()
        defaults.removePersistentDomain(forName: suite)
        try? FileManager.default.removeItem(at: folder)
    }

    /// Lets everything through that was published until now.
    static func settle() async { await withCheckedContinuation { done in DispatchQueue.main.async { done.resume() } } }

    /// Waits for something that arrives from another task, and says whether it came.
    static func wait(_ seconds: TimeInterval = 5, until isTrue: () async -> Bool) async -> Bool {
        let end = Date().addingTimeInterval(seconds)
        while Date() < end {
            if await isTrue() { return true }
            try? await Task.sleep(nanoseconds: 20_000_000)
        }
        return await isTrue()
    }
}

/// `account-render <folder>`: the account's pages in the states that need an account, and the
/// windows that take a text from the phone or send one to it.
@MainActor
func renderAccountPages(to directory: String) async -> Bool {
    let folder = URL(fileURLWithPath: directory, isDirectory: true)
    try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
    var isFine = true

    func render(_ name: String, _ page: AccountPage, isMember: Bool = true, signedIn: Bool = true, isLocked: Bool = false,
                prepare: (AccountPreview) async -> Void = { _ in }) async {
        let preview = AccountPreview(isMember: isMember, settings: AccountPreviewSettings(), phoneSettings: AccountPreviewSettings())
        defer { preview.remove() }
        if signedIn { try? preview.site.signIn() }
        preview.site.setLocked(isLocked)
        MacAccount.shared = preview.source
        await preview.source.load()
        _ = await AccountPreview.wait { preview.demo.computer.state.isLoaded && preview.demo.phone.state.isLoaded }
        await prepare(preview)
        // Let the last change arrive on screen.
        try? await Task.sleep(nanoseconds: 300_000_000)
        isFine = SettingsWindowController.shared.renderAccountPage(page, to: folder.appendingPathComponent(name + ".png").path) && isFine
    }

    await render("account-signed-out", .account, signedIn: false)
    await render("account-locked", .account, isLocked: true)
    await render("account", .account, isMember: false)
    await render("account-without-ai", .account, isMember: false) {
        $0.site.setAllowance([["period": "day", "limit": 0, "remaining": 0]])
        await $0.source.account.refresh()
    }
    await render("account-member", .account)
    await render("account-uses-another-ai", .account) { $0.selection.select(.codexCLI) }
    await render("account-improvement-off", .account) { _ = await $0.source.account.setImprovement(false) }
    await render("account-without-the-choice", .account) {
        $0.site.setImprovement(nil)
        await $0.source.account.refresh()
    }
    await render("account-offline", .account) {
        $0.site.setDown(true)
        await $0.source.account.refresh()
    }
    await render("account-own-server-signed-out", .account, signedIn: false) { _ = await $0.source.account.useServer("192.168.1.20:8443") }
    await render("account-own-server", .account, signedIn: false) {
        _ = await $0.source.account.useServer("192.168.1.20:8443")
        await $0.source.perform(.signIn, ask: { _ in nil })
    }
    await render("devices-signed-out", .devices, signedIn: false)
    await render("devices", .devices, isMember: false) { await $0.demo.computer.link.loadDevices() }
    await render("devices-member", .devices) { await $0.demo.computer.link.loadDevices() }
    await render("devices-code", .devices) { await $0.demo.computer.link.showCode() }
    await render("devices-asking", .devices) { preview in
        await preview.demo.scan()
        _ = await AccountPreview.wait { if case .asking = preview.demo.computer.state.pairing { return true } else { return false } }
    }
    await render("devices-paired", .devices) { preview in
        await preview.demo.pair()
        if let phone = preview.demo.computer.state.phones.first {
            for text in ["一段文字", "又一段文字"] { _ = try? await preview.demo.computer.link.send(text, to: phone.id) }
        }
        await preview.demo.computer.link.loadDevices()
    }
    for page in [AccountPage.devices, .sync] {
        await render(page == .sync ? "sync-clock" : "devices-clock", page) { preview in
            await preview.demo.pair()
            isFine = await preview.fallBehind() && isFine
            if let phone = preview.demo.computer.state.phones.first { _ = try? await preview.demo.computer.link.send("一段文字", to: phone.id) }
        }
    }
    await render("devices-clipboard-fetch-on", .devices) { preview in
        await preview.demo.pair()
        await preview.demo.computer.link.loadDevices()
        await preview.source.perform(.setClipboardFetch(true), ask: { _ in nil })
    }
    await render("devices-unavailable", .devices, isMember: false) { preview in
        await preview.demo.cloud.setUnavailable(true)
        await preview.demo.computer.link.loadDevices()
    }
    await render("sync-unavailable", .sync) { preview in
        await preview.demo.cloud.setUnavailable(true)
        await preview.demo.computer.link.setSync(true)
    }
    await render("devices-failed", .devices) { preview in
        await preview.demo.cloud.setOffline(true)
        await preview.demo.computer.link.showCode()
    }
    await render("sync", .sync, isMember: false)
    await render("sync-member", .sync)
    await render("sync-on", .sync) { preview in
        await preview.demo.computer.link.setSync(true)
        _ = await AccountPreview.wait { if case .upToDate = preview.demo.computer.state.sync { return true } else { return false } }
    }
    await render("sync-waiting", .sync) { preview in
        await preview.demo.phone.link.setSync(true)
        _ = await AccountPreview.wait { if case .upToDate = preview.demo.phone.state.sync { return true } else { return false } }
        await preview.demo.computer.link.setSync(true)
        _ = await AccountPreview.wait { preview.demo.computer.state.sync == .waitingForKey }
    }
    await render("sync-waiting-clock", .sync) { preview in
        await preview.demo.pair()
        await preview.demo.phone.link.setSync(true)
        _ = await AccountPreview.wait { if case .upToDate = preview.demo.phone.state.sync { return true } else { return false } }
        await preview.demo.cloud.setClock(ahead: 8 * 86_400)
        await preview.demo.computer.link.setSync(true)
        isFine = await AccountPreview.wait { preview.demo.computer.state.sync == .waitingForKey && preview.demo.computer.state.problem == .clockBehind } && isFine
    }
    isFine = await renderSheets(to: folder) && isFine
    return await renderPhoneWindows(to: folder) && isFine
}

/// The sheets that belong to the account but to none of its pages: deleting it, and what 意识流输入
/// says while 犀术AI guesses.
@MainActor
private func renderSheets(to folder: URL) async -> Bool {
    func draw(_ controller: NSViewController, _ name: String) async -> Bool {
        let window = NSWindow(contentViewController: controller)
        window.isReleasedWhenClosed = false
        window.appearance = RimeUI.appKitAppearance
        defer { window.close() }
        try? await Task.sleep(nanoseconds: 200_000_000)
        window.layoutIfNeeded()
        guard let view = window.contentView?.superview, let picture = view.bitmapImageRepForCachingDisplay(in: view.bounds) else { return false }
        view.cacheDisplay(in: view.bounds, to: picture)
        return (try? picture.representation(using: .png, properties: [:])?.write(to: folder.appendingPathComponent(name + ".png"))) != nil
    }
    var isFine = true
    for hasPassword in [true, false] {
        let preview = AccountPreview(isMember: true)
        defer { preview.remove() }
        try? preview.site.signIn(hasPassword: hasPassword)
        // Not asked for the account: the made-up one always has a password.
        preview.site.setDown(true)
        let model = ServiceAccountModel(account: ServiceAccount(store: preview.site, transport: preview.site), address: AccountPreviewSite.address, deviceName: "书房的 Mac",
                                        saveAddress: { _ in })
        await model.load()
        let sheet = ServiceAccountDeleteSheet(model: model, isPresented: .constant(true))
        isFine = await draw(NSHostingController(rootView: sheet), hasPassword ? "delete" : "delete-on-site") && isFine
    }
    let suite = "account-sheets-\(UUID().uuidString)"
    guard let defaults = UserDefaults(suiteName: suite) else { return false }
    defer { defaults.removePersistentDomain(forName: suite) }
    for asksBuiltInAI in [true, false] {
        guard let form = try? withChosenAI(builtIn: asksBuiltInAI, { try PluginConfigurationCatalog.makeStreamInputModel(defaults: defaults, asksBuiltInAI: { asksBuiltInAI }) })
        else { return false }
        isFine = await draw(PluginConfigurationViewController(model: form), asksBuiltInAI ? "typing-with-built-in-ai" : "typing-with-another-ai") && isFine
    }
    return isFine
}

/// Does something as if 犀术AI, or nothing, were the AI service chosen in this process. Nothing is written.
func withChosenAI<T>(builtIn: Bool, _ body: () throws -> T) rethrows -> T {
    let defaults = UserDefaults.standard, domain = UserDefaults.argumentDomain
    let before = defaults.volatileDomain(forName: domain)
    func use(_ values: [String: Any]) {
        defaults.removeVolatileDomain(forName: domain)
        defaults.setVolatileDomain(values, forName: domain)
    }
    use(before.merging(["plugins.ai-text.connector.provider-route.v1": builtIn ? MacBuiltInAI.routeID.uuidString : ""]) { $1 })
    defer { use(before) }
    return try body()
}

@MainActor
private func renderPhoneWindows(to folder: URL) async -> Bool {
    let files = FileManager.default.temporaryDirectory.appendingPathComponent("RIMES-phone-windows-\(UUID().uuidString)", isDirectory: true)
    defer { try? FileManager.default.removeItem(at: files) }
    guard let store = try? MailboxStore(storageRoot: files) else { return false }
    let bus = InboundBus(mailboxStore: store)
    let preview = AccountPreview(isMember: true, inbox: MacDeviceInbox(bus: { bus }))
    defer { preview.remove() }
    try? preview.site.signIn()
    MacAccount.shared = preview.source
    await preview.source.account.load()
    await preview.demo.pair()
    guard await AccountPreview.wait(until: { PhoneSending.current != nil && !preview.demo.phone.state.computers.isEmpty }),
          let mac = preview.demo.phone.state.computers.first else { return false }

    BufferModel.shared.discardForPrivacy()
    BufferModel.shared.append("从这台 Mac 发到手机的一段话。", origin: .rime)
    defer { BufferModel.shared.discardForPrivacy() }
    guard BufferWindowController.shared.renderForPreview(to: folder.appendingPathComponent("buffer-send.png").path, hoveredControl: .sendToPhone, toolbarExpanded: true)
    else { return false }

    _ = bus.submit(origin: .http(source: "脚本"), text: "构建完成，用时 3 分 12 秒。", title: "构建")
    _ = try? await preview.demo.phone.link.send("会议改到三点，地点不变。\n带上昨天的那份清单。", title: "备忘", to: mac.id)
    guard await AccountPreview.wait(until: { bus.pendingCount == 2 }) else { return false }
    var isFine = true
    for (index, name) in ["mailbox-other", "mailbox-from-phone"].enumerated() {
        guard let thread = store.snapshot.threads.sorted(by: { $0.createdAt < $1.createdAt }).dropFirst(index).first else { return false }
        let inbox = MailboxMessagesWorkspace(module: .inbox, store: store)
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 1000, height: 560), styleMask: [.titled], backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        window.appearance = RimeUI.appKitAppearance
        window.contentViewController = inbox
        window.setContentSize(NSSize(width: 1000, height: 560))
        inbox.selectThread(thread.id)
        try? await Task.sleep(nanoseconds: 200_000_000)
        inbox.view.layoutSubtreeIfNeeded()
        let picture = inbox.view.bitmapImageRepForCachingDisplay(in: inbox.view.bounds)
        picture.map { inbox.view.cacheDisplay(in: inbox.view.bounds, to: $0) }
        isFine = (try? picture?.representation(using: .png, properties: [:])?.write(to: folder.appendingPathComponent(name + ".png"))) != nil && isFine
        window.close()
    }
    return isFine
}

/// Keeps what a preview's phone receives.
final class AccountPreviewInbox: DeviceTextInbox, @unchecked Sendable {
    private let lock = NSLock()
    private var texts: [ReceivedDeviceText] = []
    var received: [ReceivedDeviceText] { lock.withLock { texts } }
    func receive(_ text: ReceivedDeviceText) async -> DeviceInboxAnswer {
        lock.withLock { texts.append(text) }
        return .accepted
    }
}

/// Settings that sync in a preview. Those not named are not set.
final class AccountPreviewSettings: SyncedSettingsSource, @unchecked Sendable {
    private let lock = NSLock()
    private var stored: [String: SyncedSettingValue]
    init(_ values: [String: SyncedSettingValue] = [:]) {
        stored = Dictionary(uniqueKeysWithValues: SyncedSettings.names.map { ($0, .standard) }).merging(values) { $1 }
    }
    var current: [String: SyncedSettingValue] { lock.withLock { stored } }
    func set(_ value: SyncedSettingValue, for name: String) { lock.withLock { stored[name] = value } }
    func values() async throws -> [String: SyncedSettingValue] { current }
    func apply(_ values: [String: SyncedSettingValue]) async throws { lock.withLock { stored.merge(values) { $1 } } }
}
