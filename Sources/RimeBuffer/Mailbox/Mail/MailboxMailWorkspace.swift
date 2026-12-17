import Cocoa

/// Mailbox 「邮箱」: one list over every IMAP account's INBOX, a plain-text reader,
/// and account setup. Network work never blocks typing; content reaches Buffer
/// only through the explicit 「加入 Buffer」 action.
final class MailboxMailWorkspace: NSViewController, NSSearchFieldDelegate, NSTextFieldDelegate {
    static let refreshInterval: TimeInterval = 5 * 60
    static let maximumRows = 300

    private let store: MailStore
    private let pluginID = MailboxModuleID.mail.pluginKey.rawID
    private let index = MailboxFlowView()
    private let search = NSSearchField()
    private let accountPicker = NSPopUpButton()
    private let status = MailboxUI.label("", size: 11, secondary: true)
    private let heading = MailboxUI.label("", size: 16, weight: .semibold)
    private let meta = MailboxUI.label("", size: 11, secondary: true)
    private let toolbar = NSStackView()
    private let detail = NSView()
    private let feedback = MailboxFeedbackLabel()
    private var split: MailboxAdaptiveSplitView!
    private var observer: NSObjectProtocol?
    private var timer: Timer?
    private var selectedID: String?
    private var renderedDetailKey: String?
    private var showingSetup = false
    private var accountFilter: UUID?
    private var unreadOnly = false
    private let unreadToggle = NSSegmentedControl(labels: ["全部", "未读"], trackingMode: .selectOne, target: nil, action: nil)

    // Setup form
    private let addressField = NSTextField()
    private let passwordField = NSSecureTextField()
    private let hostField = NSTextField()
    private let helpLabel = MailboxUI.paragraph("", size: 12)
    private let setupFeedback = MailboxFeedbackLabel()
    private var addButton: MailboxActionButton!
    private var adding = false

    init(store: MailStore) {
        self.store = store
        super.init(nibName: nil, bundle: nil)
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) unavailable") }
    deinit {
        if let observer { NotificationCenter.default.removeObserver(observer) }
        timer?.invalidate()
    }

    override func loadView() {
        view = MailboxSurface(.textBackgroundColor)
        let title = MailboxUI.label("邮箱", size: 19, weight: .semibold)
        let refresh = MailboxActionButton("", symbol: "arrow.clockwise") { [weak self] in self?.store.refreshAll() }
        refresh.toolTip = "立即收信"; refresh.setAccessibilityLabel("立即收信")
        let add = MailboxActionButton("", symbol: "person.crop.circle.badge.plus") { [weak self] in self?.showSetup() }
        add.toolTip = "添加或管理邮箱账户"; add.setAccessibilityLabel("添加或管理邮箱账户")
        let titleRow = MailboxUI.stack([title, MailboxUI.spacer(), refresh, add], vertical: false)
        search.placeholderString = "搜索发件人或主题"
        search.delegate = self; search.font = .systemFont(ofSize: 12)
        accountPicker.font = .systemFont(ofSize: 11); accountPicker.controlSize = .small
        accountPicker.target = self; accountPicker.action = #selector(accountChanged)
        unreadToggle.selectedSegment = 0; unreadToggle.segmentStyle = .rounded; unreadToggle.font = .systemFont(ofSize: 10)
        unreadToggle.target = self; unreadToggle.action = #selector(unreadChanged)
        let filters = MailboxUI.stack([accountPicker, MailboxUI.spacer(), unreadToggle], vertical: false)
        status.maximumNumberOfLines = 2; status.lineBreakMode = .byTruncatingTail
        let header = MailboxUI.stack([titleRow, search, filters, status], spacing: 10)
        let list = MailboxUI.stack([MailboxUI.padded(header, inset: 16), MailboxUI.scroll(index)], spacing: 0)
        let sidebar = MailboxSurface(MailboxUI.sidebar)
        MailboxUI.pin(list, to: sidebar)

        toolbar.orientation = .horizontal; toolbar.alignment = .centerY; toolbar.spacing = 4
        let titles = MailboxUI.stack([heading, meta], spacing: 4)
        titles.setContentHuggingPriority(.defaultLow, for: .horizontal)
        titles.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        let top = MailboxUI.stack([titles, MailboxUI.spacer(), toolbar], vertical: false, spacing: 12)
        let footer = MailboxUI.padded(feedback, inset: MailboxUI.contentInset)
        let main = MailboxUI.stack([MailboxUI.padded(top, inset: MailboxUI.contentInset), MailboxUI.line(), detail, footer], spacing: 0)
        detail.translatesAutoresizingMaskIntoConstraints = false
        detail.setContentHuggingPriority(.defaultLow, for: .vertical)
        split = MailboxAdaptiveSplitView(sidebar: sidebar, main: main, sidebarWidth: MailboxUI.inboxListWidth + 24)
        MailboxUI.pin(split, to: view)
        observer = NotificationCenter.default.addObserver(forName: .mailStoreDidChange, object: nil, queue: .main) { [weak self] _ in
            self?.storeChanged()
        }
        for field in [addressField, passwordField, hostField] {
            field.font = .systemFont(ofSize: 13)
            field.widthAnchor.constraint(lessThanOrEqualToConstant: 420).isActive = true
        }
        addressField.delegate = self
        showingSetup = store.accounts.isEmpty
        refreshUI()
    }

    override func viewDidAppear() {
        super.viewDidAppear()
        refreshIfStale()
        timer?.invalidate()
        timer = Timer.scheduledTimer(withTimeInterval: Self.refreshInterval, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.store.refreshAll() }
        }
    }

    override func viewDidDisappear() {
        super.viewDidDisappear()
        timer?.invalidate(); timer = nil
    }

    func refresh() { _ = view; refreshUI() }

    func refreshIfStale() {
        for account in store.accounts {
            let last = store.caches[account.id]?.lastSync ?? .distantPast
            if Date().timeIntervalSince(last) > 120 { store.refresh(account.id) }
        }
    }

    // MARK: List

    private func visibleMessages() -> [MailMessageSummary] {
        let query = search.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
        return store.allMessages.filter { message in
            if let accountFilter, message.accountID != accountFilter { return false }
            if unreadOnly && message.seen { return false }
            return query.isEmpty || message.subject.localizedCaseInsensitiveContains(query)
                || message.fromName.localizedCaseInsensitiveContains(query)
                || message.fromAddress.localizedCaseInsensitiveContains(query)
        }
    }

    private func refreshUI() {
        guard isViewLoaded else { return }
        rebuildAccountPicker()
        renderStatus()
        renderIndex()
        if showingSetup { renderSetup() } else { renderDetail() }
    }

    /// Background syncs refresh the list and status only. The setup form is never
    /// rebuilt under the user's typing, and an open message keeps its scroll position.
    private func storeChanged() {
        rebuildAccountPicker()
        renderStatus()
        renderIndex()
        guard !showingSetup else { return }
        let key = selectedID.map { id in "\(id)#\(store.allMessages.first { $0.id == id }.map { store.body(for: $0) != nil } ?? false)" }
        if key != renderedDetailKey { renderDetail() }
    }

    private func rebuildAccountPicker() {
        accountPicker.removeAllItems()
        accountPicker.addItem(withTitle: "全部账户")
        for account in store.accounts { accountPicker.addItem(withTitle: account.address) }
        if let accountFilter, let position = store.accounts.firstIndex(where: { $0.id == accountFilter }) {
            accountPicker.selectItem(at: position + 1)
        } else { accountFilter = nil; accountPicker.selectItem(at: 0) }
    }

    private func renderStatus() {
        if store.accounts.isEmpty { status.stringValue = "还没有账户。点右上角添加。"; return }
        let failures = store.accounts.compactMap { account -> String? in
            store.caches[account.id]?.lastError.map { "\(account.address)：\($0)" }
        }
        if !store.syncing.isEmpty {
            status.stringValue = "正在收信（\(store.syncing.count) 个账户）…"
        } else if let first = failures.first {
            status.stringValue = failures.count > 1 ? "\(failures.count) 个账户收信失败。\(first)" : first
        } else if let last = store.accounts.compactMap({ store.caches[$0.id]?.lastSync }).min() {
            status.stringValue = "已同步 · \(MailboxUI.time(last))"
        } else { status.stringValue = "" }
        status.toolTip = failures.joined(separator: "\n")
        status.textColor = failures.isEmpty ? .secondaryLabelColor : .systemOrange
    }

    private func renderIndex() {
        MailboxUI.clear(index)
        let messages = visibleMessages()
        if messages.isEmpty {
            index.addArrangedSubview(MailboxUI.padded(MailboxUI.paragraph(store.accounts.isEmpty ? "" : "没有邮件。"), inset: 18))
            return
        }
        let multiple = store.accounts.count > 1
        for message in messages.prefix(Self.maximumRows) {
            let account = store.account(message.accountID)
            let accountLabel = multiple ? (account?.providerName ?? "") + " · " : ""
            let row = MailboxListButton(title: message.fromName.isEmpty ? message.fromAddress : message.fromName,
                                        subtitle: message.subject.isEmpty ? "（无主题）" : message.subject,
                                        metadata: accountLabel + MailboxUI.time(message.date) + (message.hasAttachments ? " · 📎" : ""),
                                        selected: !showingSetup && message.id == selectedID, unread: !message.seen) { [weak self] in
                self?.select(message.id)
            }
            index.addArrangedSubview(row)
        }
    }

    private func select(_ id: String) {
        selectedID = id; showingSetup = false
        renderIndex(); renderDetail()
    }

    @objc private func accountChanged() {
        let position = accountPicker.indexOfSelectedItem
        accountFilter = position > 0 && position - 1 < store.accounts.count ? store.accounts[position - 1].id : nil
        renderIndex()
    }
    @objc private func unreadChanged() { unreadOnly = unreadToggle.selectedSegment == 1; renderIndex() }

    func controlTextDidChange(_ notification: Notification) {
        if (notification.object as? NSSearchField) === search { renderIndex(); return }
        if (notification.object as? NSTextField) === addressField { updateHelp() }
    }

    // MARK: Reader

    private func setDetail(_ content: NSView) {
        detail.subviews.forEach { $0.removeFromSuperview() }
        MailboxUI.pin(content, to: detail)
    }

    private func renderDetail() {
        MailboxUI.clear(toolbar)
        feedback.stringValue = ""
        renderedDetailKey = selectedID.map { id in "\(id)#\(store.allMessages.first { $0.id == id }.map { store.body(for: $0) != nil } ?? false)" }
        guard let id = selectedID, let message = store.allMessages.first(where: { $0.id == id }) else {
            heading.stringValue = "邮箱"; meta.stringValue = store.accounts.map(\.address).joined(separator: "  ·  ")
            setDetail(MailboxUI.padded(MailboxUI.paragraph(
                "QQ、网易、新浪和 Gmail 的收件箱汇总在这里。\n选择左侧一封邮件阅读；需要引用时，点「加入 Buffer」。", size: 14), inset: 40))
            return
        }
        let account = store.account(message.accountID)
        heading.stringValue = message.subject.isEmpty ? "（无主题）" : message.subject
        let formatter = DateFormatter(); formatter.dateFormat = "yyyy-MM-dd HH:mm"
        meta.stringValue = "\(message.fromName) <\(message.fromAddress)> · \(formatter.string(from: message.date)) · \(account?.address ?? "")"
        meta.toolTip = "收件人：\(message.to)"
        guard let body = store.body(for: message) else {
            setDetail(MailboxUI.padded(MailboxUI.paragraph("正在读取正文…", size: 13), inset: 40))
            store.loadBody(message) { [weak self] result in
                guard let self, self.selectedID == id, !self.showingSetup else { return }
                if case let .failure(error) = result {
                    self.setDetail(MailboxUI.padded(MailboxUI.paragraph(
                        "正文读取失败：\((error as? LocalizedError)?.errorDescription ?? error.localizedDescription)", size: 13), inset: 40))
                } else { self.renderDetail() }
            }
            return
        }
        let quote = "\(message.fromName)：\(message.subject)\n\n\(body.text)"
        let stage = MailboxActionButton("加入 Buffer", symbol: "text.badge.plus") { [weak self] in
            guard let self else { return }
            BufferModel.shared.stageExternalSemantic(quote, origin: .plugin(id: self.pluginID))
            self.feedback.stringValue = "已加入 Buffer，打开 Buffer 后可继续编辑"
        }
        let copy = MailboxActionButton("复制", symbol: "doc.on.doc") { [weak self] in
            NSPasteboard.general.clearContents(); NSPasteboard.general.setString(body.text, forType: .string)
            self?.feedback.stringValue = "正文已复制"
        }
        [stage, copy].forEach(toolbar.addArrangedSubview)

        let text = NSTextView()
        text.isEditable = false; text.isSelectable = true; text.drawsBackground = false
        text.isRichText = false
        text.textContainerInset = NSSize(width: MailboxUI.contentInset + 8, height: 18)
        text.isVerticallyResizable = true; text.isHorizontallyResizable = false
        text.autoresizingMask = [.width]; text.textContainer?.widthTracksTextView = true
        text.isAutomaticLinkDetectionEnabled = true
        let paragraph = NSMutableParagraphStyle()
        paragraph.lineSpacing = MailboxUI.bodyLineSpacing
        var content = body.text.isEmpty ? "（正文为空）" : body.text
        var notes: [String] = []
        if !body.attachments.isEmpty { notes.append("附件：" + body.attachments.joined(separator: "、")) }
        if body.wasHTML { notes.append("这封邮件只有 HTML 版本，已转为纯文本显示，图片和外部资源不会加载。") }
        if body.truncated { notes.append("邮件较大，只显示了前 2 MB。") }
        if !notes.isEmpty { content += "\n\n— — —\n" + notes.joined(separator: "\n") }
        text.textStorage?.setAttributedString(NSAttributedString(string: content, attributes: [
            .font: NSFont.systemFont(ofSize: MailboxUI.bodyFontSize), .foregroundColor: NSColor.labelColor, .paragraphStyle: paragraph]))
        text.checkTextInDocument(nil)
        let scroll = NSScrollView()
        scroll.drawsBackground = false; scroll.hasVerticalScroller = true; scroll.autohidesScrollers = true
        scroll.documentView = text
        text.frame = NSRect(x: 0, y: 0, width: max(400, detail.bounds.width), height: 400)
        setDetail(scroll)
    }

    func debugSelect(_ id: String?) { _ = view; selectedID = id; showingSetup = false; refreshUI() }
    func debugShowSetup() { _ = view; showSetup() }

    // MARK: Accounts

    private func showSetup() {
        showingSetup = true
        renderIndex(); renderSetup()
    }

    private func renderSetup() {
        MailboxUI.clear(toolbar)
        heading.stringValue = "邮箱账户"
        meta.stringValue = "用 IMAP 授权码收信；授权码只保存在本机钥匙串。"
        addressField.placeholderString = "邮箱地址，例如 name@qq.com"
        passwordField.placeholderString = "IMAP 授权码 / 应用专用密码（不是登录密码）"
        hostField.placeholderString = "IMAP 服务器（常用邮箱会自动填写）"
        addButton = MailboxActionButton(adding ? "正在验证…" : "验证并添加", symbol: "checkmark") { [weak self] in self?.addAccount() }
        addButton.emphasized = true; addButton.isEnabled = !adding
        let back = MailboxActionButton("返回邮件", symbol: "chevron.left") { [weak self] in
            self?.showingSetup = false; self?.refreshUI()
        }
        back.isHidden = store.accounts.isEmpty
        let actions = MailboxUI.stack([addButton, back, MailboxUI.spacer()], vertical: false)
        let form = MailboxUI.stack([MailboxUI.label("添加账户", size: 14, weight: .semibold),
                                    addressField, passwordField, hostField, helpLabel, actions, setupFeedback], spacing: 10)
        var rows: [NSView] = [form]
        if !store.accounts.isEmpty {
            rows.append(MailboxUI.line())
            rows.append(MailboxUI.label("已添加", size: 14, weight: .semibold))
            for account in store.accounts {
                let state = store.caches[account.id]
                let detail = state?.lastError ?? state?.lastSync.map { "上次收信 \(MailboxUI.time($0)) · \(state?.messages.count ?? 0) 封" } ?? "尚未收信"
                let label = MailboxUI.stack([MailboxUI.label(account.address, size: 13, weight: .medium),
                                             MailboxUI.label("\(account.providerName) · \(detail)", size: 11, secondary: true)], spacing: 3)
                label.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
                let remove = MailboxActionButton("移除", symbol: "trash") { [weak self] in self?.confirmRemove(account) }
                rows.append(MailboxUI.stack([label, MailboxUI.spacer(), remove], vertical: false))
            }
        }
        let column = MailboxUI.stack(rows, spacing: 14)
        let flow = MailboxFlowView()
        flow.addArrangedSubview(MailboxUI.padded(column, inset: 28))
        setDetail(MailboxUI.scroll(flow))
        updateHelp()
    }

    private func updateHelp() {
        let address = addressField.stringValue
        let preset = MailProviderPreset.match(address: address)
        if preset == nil, address.split(separator: "@").last?.contains(".") == true {
            // Custom domains: identify the hosting provider from MX records.
            Task { @MainActor [weak self] in
                try? await Task.sleep(nanoseconds: 400_000_000)
                guard let self, self.addressField.stringValue == address,
                      let detected = await MailDomainDetector.preset(for: address),
                      self.addressField.stringValue == address else { return }
                self.hostField.placeholderString = "IMAP 服务器：\(detected.imapHost)（\(detected.name)）"
                self.helpLabel.stringValue = detected.passwordHelp
            }
        }
        hostField.placeholderString = preset.map { "IMAP 服务器：\($0.imapHost)" } ?? "IMAP 服务器（例如 imap.example.com）"
        helpLabel.stringValue = preset?.passwordHelp
            ?? "QQ、网易、新浪需要在邮箱网页设置里开启 IMAP 并生成授权码；Gmail 需要开启两步验证后生成应用专用密码。"
    }

    private func addAccount() {
        guard !adding else { return }
        let address = addressField.stringValue
        let password = passwordField.stringValue.replacingOccurrences(of: " ", with: "")
        guard !address.isEmpty, !password.isEmpty else { setupFeedback.stringValue = "请填写邮箱地址和授权码"; return }
        adding = true; addButton.title = "正在验证…"; addButton.isEnabled = false
        setupFeedback.stringValue = "正在登录并读取收件箱…"
        let host = hostField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
        Task { @MainActor in
            defer { adding = false; addButton.title = "验证并添加"; addButton.isEnabled = true }
            do {
                let account = try await store.addAccount(address: address, password: password, imapHost: host)
                passwordField.stringValue = ""; addressField.stringValue = ""; hostField.stringValue = ""
                IMELog.write("mail account added provider=\(account.providerID ?? "custom")")
                showingSetup = false
                accountFilter = nil
                refreshUI()
                feedback.stringValue = "\(account.address) 已添加，收件箱已同步"
            } catch {
                IMELog.write("mail account add failed provider=\(MailProviderPreset.match(address: address)?.id ?? "custom")")
                setupFeedback.stringValue = (error as? LocalizedError)?.errorDescription ?? error.localizedDescription
            }
        }
    }

    private func confirmRemove(_ account: MailAccount) {
        let alert = NSAlert()
        alert.messageText = "移除 \(account.address)？"
        alert.informativeText = "会删除本机缓存的邮件和钥匙串里的授权码。服务器上的邮件不受影响。"
        alert.addButton(withTitle: "移除"); alert.addButton(withTitle: "取消")
        guard alert.runModal() == .alertFirstButtonReturn else { return }
        store.removeAccount(account.id)
        if selectedID?.hasPrefix(account.id.uuidString) == true { selectedID = nil }
        showingSetup = true
        refreshUI()
    }
}
