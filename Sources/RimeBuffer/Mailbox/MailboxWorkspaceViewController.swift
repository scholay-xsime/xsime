import Cocoa
import RimesCore

/// The host owns navigation; each module owns its layout and runtime state.
/// Removing a module view never terminates its terminal or background request.
final class MailboxWorkspaceViewController: NSViewController {
    let store: MailboxStore
    private let isEnabled: (MailboxModuleID) -> Bool
    private let remembersModule: Bool
    private let chatModelOptions: () -> [MailboxNewConversationModelOption]
    /// 「手机」 belongs to the host, not to a plug-in: it is there wherever accounts are.
    private let offersPhones: () -> Bool
    private(set) var showsPhones = false
    private let rail = MailboxSurface(MailboxUI.sidebar)
    private let content = NSView()
    /// The family's rail in Mailbox's own colours.
    private let navigation = HostRailView(palette: { .mailbox })
    private var observation: MailboxStoreObservation?
    private var registryObserver: NSObjectProtocol?
    private var mailObserver: NSObjectProtocol?
    private(set) var selectedModule: MailboxModuleID
    private lazy var chat = MailboxMessagesWorkspace(module: .chat, store: store, modelOptionsProvider: chatModelOptions)
    private lazy var inbox = MailboxMessagesWorkspace(module: .inbox, store: store)
    private(set) lazy var terminal = MailboxTerminalWorkspace(store: store)
    private lazy var mail = MailboxMailWorkspace(store: .shared)
    private(set) lazy var phones = MailboxPhoneWorkspace()

    init(store: MailboxStore = .shared, remembersModule: Bool = true,
         chatModelOptions: @escaping () -> [MailboxNewConversationModelOption] = MailboxNewConversationModelCatalog.liveOptions,
         isEnabled: @escaping (MailboxModuleID) -> Bool = { PluginRegistry.shared.allowsHostModuleAction(.open, for: $0.pluginKey) },
         offersPhones: @escaping () -> Bool = { ServiceFeature.isEnabled() }) {
        self.chatModelOptions = chatModelOptions
        self.store = store; self.isEnabled = isEnabled; self.remembersModule = remembersModule
        self.offersPhones = offersPhones
        let remembered = remembersModule ? UserDefaults.standard.string(forKey: "mailbox.workspace") ?? "inbox" : "inbox"
        selectedModule = MailboxModuleID(rawValue: remembered) ?? .inbox
        showsPhones = remembered == MailboxPhoneWorkspace.railID && offersPhones()
        super.init(nibName: nil, bundle: nil)
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) unavailable") }
    deinit {
        if let registryObserver { NotificationCenter.default.removeObserver(registryObserver) }
        if let mailObserver { NotificationCenter.default.removeObserver(mailObserver) }
    }

    override func loadView() {
        view = MailboxSurface()
        let layout = MailboxUI.stack([rail, content], vertical: false, spacing: 0)
        layout.alignment = .height
        MailboxUI.pin(layout, to: view)
        rail.translatesAutoresizingMaskIntoConstraints = false
        rail.widthAnchor.constraint(equalToConstant: MailboxUI.railWidth).isActive = true
        navigation.setFooter(symbolName: "slider.horizontal.3", title: "管理\(HostNames.mailbox)插件") {
            SettingsWindowController.shared.showMailboxPlugins()
        }
        navigation.onSelect = { [weak self] id in
            if id == MailboxPhoneWorkspace.railID { self?.selectPhones(); return }
            guard let module = MailboxModuleID(rawValue: id) else { return }
            self?.selectModule(module)
        }
        MailboxUI.pin(navigation, to: rail)
        inbox.returnToTerminal = { [weak self] id in
            guard let self, self.isEnabled(.terminal), self.terminal.selectSession(id) else { return false }
            self.selectModule(.terminal); return true
        }
        terminal.openReceipt = { [weak self] id in self?.show(selecting: id) }
        rebuildNavigation()
        reselect()
        observation = store.observe(deliverInitial: false) { [weak self] _ in self?.updateBadges() }
        mailObserver = NotificationCenter.default.addObserver(forName: .mailStoreDidChange,
            object: nil, queue: .main) { [weak self] _ in self?.updateBadges() }
        registryObserver = NotificationCenter.default.addObserver(forName: .pluginRegistryDidChange,
            object: nil, queue: .main) { [weak self] _ in
                self?.rebuildNavigation(); self?.reselect()
            }
    }

    private func rebuildNavigation() {
        var entries: [HostRailEntry] = MailboxModuleID.allCases.filter(isEnabled).map {
            .item(HostRailItem(id: $0.rawValue, title: $0.title, symbolName: $0.symbol))
        }
        if offersPhones() {
            // After 收件, or last where that is off.
            let phones = HostRailEntry.item(HostRailItem(id: MailboxPhoneWorkspace.railID, title: MailboxPhoneWorkspace.title, symbolName: PhoneSending.symbol))
            let inbox = entries.firstIndex { if case .item(let item) = $0 { return item.id == MailboxModuleID.inbox.rawValue }; return false }
            entries.insert(phones, at: inbox.map { $0 + 1 } ?? entries.count)
        }
        navigation.setEntries(entries)
        navigation.selectedID = showsPhones ? MailboxPhoneWorkspace.railID : selectedModule.rawValue
        updateBadges()
    }
    private func updateBadges() {
        let count = store.snapshot.threads.filter { $0.contentWorkspace == .inbox && $0.unread && $0.archivedAt == nil }.count
        navigation.setBadge(count, for: MailboxModuleID.inbox.rawValue,
                            accessibilityLabel: count > 0 ? "收件，\(count) 条未读" : "收件")
        if navigation.buttons[MailboxModuleID.mail.rawValue] != nil {
            let unread = MainActor.assumeIsolated { MailStore.shared.unreadCount }
            navigation.setBadge(unread, for: MailboxModuleID.mail.rawValue,
                                accessibilityLabel: unread > 0 ? "邮箱，\(unread) 封未读" : "邮箱")
        }
    }
    private func reselect() {
        if showsPhones, offersPhones() { selectPhones() } else { selectModule(selectedModule) }
    }
    func selectPhones() {
        _ = view
        guard offersPhones() else { return selectModule(selectedModule) }
        content.subviews.forEach { $0.removeFromSuperview() }
        showsPhones = true
        if remembersModule { UserDefaults.standard.set(MailboxPhoneWorkspace.railID, forKey: "mailbox.workspace") }
        navigation.selectedID = MailboxPhoneWorkspace.railID
        if phones.parent == nil { addChild(phones) }
        MailboxUI.pin(phones.view, to: content)
        phones.refresh()
    }
    func selectModule(_ requested: MailboxModuleID) {
        _ = view
        showsPhones = false
        content.subviews.forEach { $0.removeFromSuperview() }
        guard let module = isEnabled(requested) ? requested : MailboxModuleID.allCases.first(where: isEnabled) else {
            let empty = MailboxUI.paragraph("\(HostNames.mailbox)插件已停用。打开左下角的插件管理，启用工作区。")
            MailboxUI.pin(MailboxUI.padded(empty, inset: 40), to: content); return
        }
        selectedModule = module
        if remembersModule { UserDefaults.standard.set(module.rawValue, forKey: "mailbox.workspace") }
        navigation.selectedID = module.rawValue
        let controller: NSViewController
        switch module { case .terminal: controller = terminal; case .chat: controller = chat; case .inbox: controller = inbox; case .mail: controller = mail }
        if controller.parent == nil { addChild(controller) }
        MailboxUI.pin(controller.view, to: content)
        reloadFromStore()
        windowBecameKey()
    }
    func show(selecting threadID: UUID?) {
        _ = view
        guard let threadID, let thread = store.thread(id: threadID) else { reloadFromStore(); return }
        let module: MailboxModuleID = thread.contentWorkspace == .chat ? .chat : .inbox
        selectModule(module)
        if selectedModule == module { (module == .chat ? chat : inbox).selectThread(threadID) }
    }
    func reloadFromStore() {
        guard isViewLoaded else { return }
        updateBadges()
        if showsPhones { phones.refresh(); return }
        switch selectedModule { case .terminal: terminal.refresh(); case .chat: chat.reloadFromStore(); case .inbox: inbox.reloadFromStore(); case .mail: mail.refresh() }
    }
    func windowBecameKey() {
        if showsPhones { phones.refresh(); return }
        switch selectedModule { case .terminal: break; case .chat: chat.markVisibleRead(); case .inbox: inbox.markVisibleRead(); case .mail: mail.refreshIfStale() }
    }
    func applyAppearance() { guard isViewLoaded else { return }; view.needsDisplay = true; rebuildNavigation(); reselect() }
    var navigationRailForSmoke: HostRailView { _ = view; return navigation }
}
