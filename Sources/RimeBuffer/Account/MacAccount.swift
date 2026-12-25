import AppKit
import AuthenticationServices
import Combine
import RimesCore

/// macOS's permission to see whether the cursor of another app is in a text box. Without it
/// nothing that a phone sends is typed.
struct TypingPermission {
    var isGranted: () -> Bool = { FocusedInputBoxProbe.isPermitted }
    /// Shows the user how to give it.
    var ask: () -> Void = { SystemPermissionAudit.requestOrReveal(.accessibility) }
}

/// The account on this Mac, and this Mac as one of the account's devices. A process has one.
///
/// Typing never waits for anything here. Nothing is read from the keychain and nothing is
/// connected until an account page is opened, or this Mac has been one of the devices before.
@MainActor
final class MacAccount: ObservableObject {
    /// Replaced only by the previews that show an account without a server.
    static var shared = MacAccount()
    /// False in the `service-account` window, a process of its own: the service takes one
    /// connection from this Mac, and that is the input method's.
    static var mayConnect = true

    let account: ServiceAccountModel
    let devices: DeviceLinkModel
    /// Opens a page of the site, or a new mail. Says whether something could.
    let open: (URL) -> Bool
    let typingPermission: TypingPermission
    /// Why the Provider list could not be brought in line with the account.
    private(set) var providerProblem: String?
    /// The keychain does not give out the sign-in now. Whether there is one is not known then.
    @Published private(set) var isUnreadable = false

    private let inbox: MacDeviceInbox?
    private let selection: AITextConnectorSelectionStore
    private let catalog: AIProviderProfileCatalogStore
    /// Whether the text AI this Mac starts with has been set up. It is in use then, although it
    /// was never chosen.
    private let usesDefaultAI: () -> Bool
    private var watching = Set<AnyCancellable>()
    private var isRunning = false
    private var shown: [AccountPage: Int] = [:]
    private let browser: ServiceAccountModel.Browser

    var link: DeviceLink { devices.link }

    init(account: ServiceAccountModel, devices: DeviceLinkModel, inbox: MacDeviceInbox? = nil,
         selection: AITextConnectorSelectionStore = .shared, catalog: AIProviderProfileCatalogStore = .shared,
         usesDefaultAI: @escaping () -> Bool = { AITextConnectorRegistry.shared.codexHasStoredChatGPTCredential },
         browser: ServiceAccountModel.Browser? = nil, open: @escaping (URL) -> Bool = { NSWorkspace.shared.open($0) },
         typingPermission: TypingPermission = TypingPermission()) {
        let window = ServiceSignInBrowser { NSApp.keyWindow ?? NSApp.windows.first { $0.isVisible } ?? ASPresentationAnchor() }
        self.browser = browser ?? { try await window.open($0, scheme: $1) }
        self.account = account
        self.devices = devices
        self.inbox = inbox
        self.selection = selection
        self.catalog = catalog
        self.usesDefaultAI = usesDefaultAI
        self.open = open
        self.typingPermission = typingPermission
        // Published values arrive before they are stored: look at them a moment later.
        account.$ai.combineLatest(account.$aiChecked).receive(on: DispatchQueue.main)
            .sink { [weak self] _ in self?.updateProviders() }.store(in: &watching)
        // Signed out by the user, or the account is gone. What belonged to it here goes as well.
        account.onLeave = { [devices] in await devices.link.signedOut() }
        // The connection is often the first to be told that the service has ended the sign-in.
        devices.$state.map(\.isSignedIn).removeDuplicates().dropFirst().filter { !$0 }.receive(on: DispatchQueue.main)
            .sink { [weak account] _ in
                guard let account, account.phase == .signedIn else { return }
                Task { await account.load() }
            }.store(in: &watching)
        // What the account may do can change at the service, as when a membership is granted or ends.
        account.$credentials.map { $0?.membership }.removeDuplicates().dropFirst().receive(on: DispatchQueue.main)
            .sink { [weak self] _ in
                guard let link = self?.link else { return }
                Task { await link.refresh() }
            }.store(in: &watching)
    }

    private convenience init() {
        let place = MacServicePlace.current
        let name = MacServicePlace.computerName, inbox = MacDeviceInbox(typing: DirectTyping(cursor: MacCursor()))
        let link = DeviceLink(
            account: MacBuiltInAI.account,
            storage: DeviceLinkStorage(secrets: KeychainDeviceSecretStore(service: place.devicesItem), directory: place.devices, host: DeviceHost.digest()),
            platform: .macos, name: name, inbox: inbox, settings: MacSyncedSettings())
        self.init(account: ServiceAccountModel(account: MacBuiltInAI.account, deviceName: name), devices: DeviceLinkModel(link: link), inbox: inbox)
    }

    // MARK: Running

    /// For the start of the input method: goes on as one of the account's devices, if this Mac is one.
    static func startIfUsed() {
        guard ServiceFeature.isEnabled(), FileManager.default.fileExists(atPath: MacServicePlace.current.devices.path) else { return }
        shared.start()
    }

    private func start() {
        guard !isRunning else { return }
        isRunning = true
        let link = link
        guard Self.mayConnect else {
            Task { await link.look() }
            return
        }
        NSWorkspace.shared.notificationCenter.publisher(for: NSWorkspace.didWakeNotification)
            .sink { _ in Task { await link.refresh() } }.store(in: &watching)
        MacSyncedSettings.changes.sink { Task { await link.settingsChanged() } }.store(in: &watching)
        InboundBus.shared.onRoom = { [inbox] in
            if inbox?.roomWasMade() == true { Task { await link.inboxHasRoom() } }
        }
        Task { await link.start() }
    }

    /// An account page came into view: shows what is known at once and asks the service again.
    func show(_ page: AccountPage) {
        start()
        let account = account, link = link
        Task {
            switch account.phase {
            case .signedIn: await account.refresh(ifOlderThan: 30)
            // Also after a sign-in in the `service-account` window.
            case .signedOut: await load()
            case .signingIn: return
            }
            guard account.phase == .signedIn, page == .devices else { return }
            // How a pairing went was said when it happened.
            switch devices.state.pairing {
            case .paired, .failed: await link.closePairing()
            default: break
            }
            await link.loadDevices()
        }
    }

    func load() async {
        await account.load()
        isUnreadable = !account.loaded
    }

    /// Pages are counted, because Settings may replace one by another of the same kind.
    func appeared(_ page: AccountPage) { shown[page, default: 0] += 1 }

    /// A code that is not on screen any more is void, and a phone that asks gets its answer:
    /// nobody is here to give another.
    func disappeared(_ page: AccountPage) {
        shown[page, default: 0] -= 1
        guard page == .devices, needsThePage else { return }
        Task {
            try? await Task.sleep(nanoseconds: 300_000_000)
            if shown[.devices, default: 0] <= 0, needsThePage { await link.closePairing() }
        }
    }

    /// Whether a pairing is at a point where the user has to see it.
    private var needsThePage: Bool {
        switch devices.state.pairing {
        case .showing, .asking: return true
        case .idle, .confirming, .waiting, .paired, .failed: return false
        }
    }

    /// For the previews, which draw a page at once.
    static func waitUntilLoaded() {
        let end = Date().addingTimeInterval(5)
        while !shared.account.loaded, Date() < end { RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.02)) }
        RunLoop.main.run(until: Date().addingTimeInterval(0.1))
    }

    // MARK: Signing in and out

    func signIn() async {
        await account.signIn(browser: browser)
        if account.phase == .signedIn { await link.accountChanged() }
    }

    func signOut() async { await account.signOut() }

    // MARK: 犀术AI

    /// The address the user signed in at, or would.
    var address: String { account.credentials?.address ?? account.address }
    var host: String { URL(string: address)?.host ?? address }
    var modelNotice: ServiceAIModelNotice { BuiltInAI.modelNotice(from: account.aiModel) }

    /// Whether text features use 犀术AI now. It can be chosen here and in the Provider list.
    var usesBuiltInAI: Bool { selection.selectedKind == .openAICompatible && selection.asksBuiltInAI(catalogStore: catalog) }

    /// Text features use 犀术AI from now on. Its terms were agreed to where the user signed in.
    func useBuiltInAI() {
        objectWillChange.send()
        selection.selectProviderRoute(profileID: BuiltInAI.providerID, routeID: MacBuiltInAI.routeID)
    }

    /// Keeps the 犀术AI entry in the Provider list in line with what the service offers. Signing
    /// in is all it takes to use it, unless another text AI is in use: that stays as it is.
    private func updateProviders() {
        guard account.aiChecked else { return } // unknown while offline: leave the list alone
        var problem: String?
        do {
            try MacBuiltInAI.sync(offer: account.ai, catalogStore: catalog)
            if account.ai != nil, !selection.isChosen, !usesDefaultAI() { useBuiltInAI() }
        } catch { problem = error.localizedDescription }
        // The page also shows whether 犀术AI is the one in use, which this may have changed.
        objectWillChange.send()
        providerProblem = problem
    }
}
