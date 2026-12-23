import AppKit
import RimesCore

/// Stands in for the service's account and AI routes, for the previews and the smoke test.
final class AccountPreviewSite: ServiceTransport, ServiceSecretStore, @unchecked Sendable {
    static let address = "https://xsime.com"

    private let lock = NSLock()
    private var secrets: [String: Data] = [:]
    private var membership: Any = NSNull()
    private var windows: [[String: Any]] = []
    private var isDown = false, isLocked = false
    private var forgotten = 0, requests = 0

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
    /// As while the login keychain is locked.
    func setLocked(_ locked: Bool) { lock.withLock { isLocked = locked } }

    /// Stores a session as signing in would.
    func signIn() throws {
        try write(JSONSerialization.data(withJSONObject: [
            "address": Self.address, "email": "user@example.com", "accessToken": "access",
            "accessExpiresAt": Date().timeIntervalSinceReferenceDate + 3000, "refreshToken": "refresh",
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
        let answer: [String: Any] = try lock.withLock {
            requests += 1
            guard !isDown else { throw URLError(.notConnectedToInternet) }
            let account: [String: Any] = ["email": "user@example.com", "identities": [[String: Any]](), "membership": membership]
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
            default: throw URLError(.badURL)
            }
        }
        return (try JSONSerialization.data(withJSONObject: answer),
                HTTPURLResponse(url: request.url!, statusCode: 200, httpVersion: nil, headerFields: nil)!)
    }
}

/// An account with a Mac and a phone and no server. Every store it uses is its own.
@MainActor
final class AccountPreview {
    let site = AccountPreviewSite()
    let demo: DeviceLinkDemo
    let source: MacAccount
    let selection: AITextConnectorSelectionStore
    private let defaults: UserDefaults
    private let suite = "account-preview-\(UUID().uuidString)"
    private let folder = FileManager.default.temporaryDirectory.appendingPathComponent("RIMES-account-preview-\(UUID().uuidString)", isDirectory: true)

    init(isMember: Bool, inbox: MacDeviceInbox? = nil, phoneInbox: DeviceTextInbox? = nil,
         settings: SyncedSettingsSource? = nil, phoneSettings: SyncedSettingsSource? = nil) {
        site.setMember(isMember)
        demo = DeviceLinkDemo(isMember: isMember, computerInbox: inbox, phoneInbox: phoneInbox, computerSettings: settings, phoneSettings: phoneSettings)
        defaults = UserDefaults(suiteName: suite)!
        selection = AITextConnectorSelectionStore(defaults: defaults)
        source = MacAccount(
            account: ServiceAccountModel(account: ServiceAccount(store: site, transport: site), address: AccountPreviewSite.address, deviceName: "书房的 Mac"),
            devices: demo.computer, inbox: inbox, consent: BuiltInAIConsent(defaults: defaults), selection: selection,
            catalog: AIProviderProfileCatalogStore(rootDirectory: folder, legacyConfigurationStore: OpenAICompatibleConfigurationStore(rootDirectory: folder)),
            browser: { page, _ in
                // What the site's page answers with once the user has signed in.
                let state = URLComponents(url: page, resolvingAgainstBaseURL: false)?.queryItems?.first { $0.name == "state" }?.value ?? ""
                return URL(string: "xsime://sign-in?code=preview&state=\(state)")!
            })
    }

    func remove() {
        defaults.removePersistentDomain(forName: suite)
        try? FileManager.default.removeItem(at: folder)
    }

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
    await render("account-member-uses-ai", .account) { $0.source.useBuiltInAI() }
    await render("account-offline", .account) {
        $0.site.setDown(true)
        await $0.source.account.refresh()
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
    return await renderPhoneWindows(to: folder) && isFine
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
