import Cocoa

/// Mailbox 「邮箱」: one list over every IMAP account's INBOX, a plain-text reader,
/// a plain-text composer and account setup. Network work never blocks typing;
/// content moves between Mailbox and Buffer only through explicit actions
/// (「加入 Buffer」, 「从 Buffer 带入」), and mail is sent only by 「发送」.
final class MailboxMailWorkspace: NSViewController, NSSearchFieldDelegate, NSTextFieldDelegate {
    static let refreshInterval: TimeInterval = 5 * 60
    static let maximumRows = 300

    private let store: MailStore
    private let pluginID = MailboxModuleID.mail.pluginKey.rawID
    private let index = MailboxFlowView()
    private let search = NSSearchField()
    private let accountPicker = NSPopUpButton()
    private let statusIcon = MailStyle.symbol("checkmark.circle", size: 11, color: .tertiaryLabelColor)
    private let status = MailboxUI.label("", size: 11, secondary: true)
    private let summary = MailboxUI.label("", size: 11, secondary: true)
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
    private let addressField = MailStyle.textField("邮箱地址，例如 name@qq.com")
    private let passwordField = MailStyle.textField("授权码 / 应用专用密码（不是登录密码）", secure: true)
    private let hostField = MailStyle.textField("IMAP 服务器，例如 imap.example.com")
    private let smtpHostField = MailStyle.textField("SMTP 服务器，例如 smtp.example.com（留空则按 IMAP 地址推断）")
    private let helpLabel = MailboxUI.paragraph("", size: 12)
    private let setupFeedback = MailboxFeedbackLabel()
    private var addButton: MailboxActionButton!
    private var adding = false
    private var tiles: [MailProviderTile] = []
    private var setupProvider: String?
    private var hostRow: NSView?
    private var showsHost = false

    // Composer
    private var composing = false
    private var composeAccountID: UUID?
    private var composeThread: (inReplyTo: String?, references: [String])?
    private let fromPicker = NSPopUpButton()
    private let toField = MailStyle.textField("收件人，多个地址用逗号分隔", borderless: true)
    private let ccField = MailStyle.textField("可选", borderless: true)
    private let subjectField = MailStyle.textField("主题", borderless: true, size: 15)
    private let composeBody = NSTextView()
    private let composeFeedback = MailboxFeedbackLabel()
    private var sendButton: MailboxActionButton!
    private var sending = false

    /// Setup tiles: one per service family; the address domain or MX still picks the exact preset.
    private static let providerTiles: [(id: String, name: String, mark: String, presets: [String])] = [
        ("qq", "QQ 邮箱", "QQ", ["qq"]),
        ("netease", "网易 163 / 126", "网", ["163", "126", "yeah"]),
        ("sina", "新浪邮箱", "新", ["sina"]),
        ("gmail", "Gmail", "G", ["gmail"]),
        ("aliyun", "阿里邮箱 / 企业邮", "阿", ["aliyun-qiye", "aliyun"]),
        ("exmail", "腾讯企业邮", "腾", ["exmail"]),
        ("qiye163", "网易企业邮", "企", ["qiye163"]),
        ("other", "其他邮箱", "…", []),
    ]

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

        // Sidebar
        let title = MailboxUI.label("邮箱", size: 20, weight: .bold)
        let titles = MailboxUI.stack([title, summary], spacing: 1)
        let refresh = MailboxActionButton("", symbol: "arrow.clockwise") { [weak self] in self?.store.refreshAll() }
        refresh.toolTip = "立即收信"; refresh.setAccessibilityLabel("立即收信")
        let write = MailboxActionButton("", symbol: "square.and.pencil") { [weak self] in self?.compose(nil) }
        write.toolTip = "写信"; write.setAccessibilityLabel("写信")
        let accounts = MailboxActionButton("", symbol: "person.crop.circle.badge.plus") { [weak self] in self?.showSetup() }
        accounts.toolTip = "添加或管理邮箱账户"; accounts.setAccessibilityLabel("添加或管理邮箱账户")
        for button in [refresh, write, accounts] { button.isBordered = false }
        let titleRow = MailboxUI.stack([titles, MailboxUI.spacer(), refresh, write, accounts], vertical: false, spacing: 2)
        search.placeholderString = "搜索发件人或主题"
        search.delegate = self; search.font = .systemFont(ofSize: 12); search.controlSize = .regular
        accountPicker.font = .systemFont(ofSize: 11); accountPicker.controlSize = .small
        accountPicker.isBordered = false
        accountPicker.target = self; accountPicker.action = #selector(accountChanged)
        unreadToggle.selectedSegment = 0; unreadToggle.segmentStyle = .automatic; unreadToggle.controlSize = .small
        unreadToggle.font = .systemFont(ofSize: 11)
        unreadToggle.target = self; unreadToggle.action = #selector(unreadChanged)
        let filters = MailboxUI.stack([unreadToggle, MailboxUI.spacer(), accountPicker], vertical: false)
        status.maximumNumberOfLines = 1; status.lineBreakMode = .byTruncatingTail
        let statusRow = MailboxUI.stack([statusIcon, status], vertical: false, spacing: 5)
        // A failing account is fixed in the accounts page; the status line leads there.
        statusRow.addGestureRecognizer(NSClickGestureRecognizer(target: self, action: #selector(statusClicked)))
        let header = MailboxUI.stack([titleRow, search, filters, statusRow], spacing: 10)
        let list = MailboxUI.stack([MailboxUI.padded(header, inset: 16), MailboxUI.scroll(index)], spacing: 0)
        let sidebar = MailboxSurface(MailboxUI.sidebar)
        MailboxUI.pin(list, to: sidebar)

        // Main
        toolbar.orientation = .horizontal; toolbar.alignment = .centerY; toolbar.spacing = 6
        heading.lineBreakMode = .byTruncatingTail
        let headings = MailboxUI.stack([heading, meta], spacing: 3)
        headings.setContentHuggingPriority(.defaultLow, for: .horizontal)
        headings.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        let top = MailboxUI.stack([headings, MailboxUI.spacer(), toolbar], vertical: false, spacing: 12)
        let footer = MailboxUI.padded(feedback, inset: MailboxUI.contentInset)
        let main = MailboxUI.stack([MailboxUI.padded(top, inset: MailboxUI.contentInset), MailboxUI.line(), detail, footer], spacing: 0)
        detail.translatesAutoresizingMaskIntoConstraints = false
        detail.setContentHuggingPriority(.defaultLow, for: .vertical)
        split = MailboxAdaptiveSplitView(sidebar: sidebar, main: main, sidebarWidth: MailboxUI.inboxListWidth + 48)
        MailboxUI.pin(split, to: view)
        observer = NotificationCenter.default.addObserver(forName: .mailStoreDidChange, object: nil, queue: .main) { [weak self] _ in
            self?.storeChanged()
        }

        addressField.delegate = self
        fromPicker.font = .systemFont(ofSize: 13); fromPicker.isBordered = false
        composeBody.isRichText = false; composeBody.font = .systemFont(ofSize: MailboxUI.bodyFontSize)
        composeBody.isAutomaticQuoteSubstitutionEnabled = false; composeBody.isAutomaticDashSubstitutionEnabled = false
        composeBody.allowsUndo = true; composeBody.drawsBackground = false
        composeBody.textContainerInset = NSSize(width: 20, height: 16)
        composeBody.isVerticallyResizable = true; composeBody.isHorizontallyResizable = false
        composeBody.autoresizingMask = [.width]; composeBody.textContainer?.widthTracksTextView = true
        let paragraph = NSMutableParagraphStyle(); paragraph.lineSpacing = MailboxUI.bodyLineSpacing
        composeBody.defaultParagraphStyle = paragraph
        composeBody.typingAttributes = [.font: NSFont.systemFont(ofSize: MailboxUI.bodyFontSize), .paragraphStyle: paragraph,
                                        .foregroundColor: NSColor.labelColor]
        showingSetup = store.accounts.isEmpty
        refreshUI()
    }

    override func viewDidAppear() {
        super.viewDidAppear()
        refreshIfStale()
        timer?.invalidate()
        timer = Timer.scheduledTimer(withTimeInterval: Self.refreshInterval, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.store.refreshAll(automatic: true) }
        }
    }

    override func viewDidDisappear() {
        super.viewDidDisappear()
        timer?.invalidate(); timer = nil
    }

    func refresh() { _ = view; refreshUI() }

    func refreshIfStale() {
        for account in store.accounts where store.caches[account.id]?.authRejected != true {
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
        if showingSetup { renderSetup() } else if composing { renderCompose() } else { renderDetail() }
    }

    /// Background syncs refresh the list and status only. The setup form is never
    /// rebuilt under the user's typing, and an open message keeps its scroll position.
    private func storeChanged() {
        rebuildAccountPicker()
        renderStatus()
        renderIndex()
        guard !showingSetup, !composing else { return }
        if detailKey() != renderedDetailKey { renderDetail() }
    }

    private func detailKey() -> String? {
        selectedID.map { id in "\(id)#\(store.allMessages.first { $0.id == id }.map { store.body(for: $0) != nil } ?? false)" }
    }

    private func rebuildAccountPicker() {
        accountPicker.removeAllItems()
        accountPicker.addItem(withTitle: "全部账户")
        for account in store.accounts { accountPicker.addItem(withTitle: account.address) }
        if let accountFilter, let position = store.accounts.firstIndex(where: { $0.id == accountFilter }) {
            accountPicker.selectItem(at: position + 1)
        } else { accountFilter = nil; accountPicker.selectItem(at: 0) }
        accountPicker.isHidden = store.accounts.count < 2
        unreadToggle.isHidden = store.accounts.isEmpty
    }

    private func setStatus(_ text: String, symbol: String, color: NSColor) {
        status.stringValue = text
        statusIcon.image = NSImage(systemSymbolName: symbol, accessibilityDescription: nil)?
            .withSymbolConfiguration(.init(pointSize: 11, weight: .regular))
        statusIcon.contentTintColor = color
        statusIcon.isHidden = text.isEmpty
    }

    private func renderStatus() {
        let unread = store.unreadCount
        summary.stringValue = store.accounts.isEmpty ? "尚未连接邮箱"
            : "\(store.accounts.count) 个账户" + (unread > 0 ? " · \(unread) 封未读" : " · 全部已读")
        if store.accounts.isEmpty { setStatus("", symbol: "circle", color: .tertiaryLabelColor); status.toolTip = nil; return }
        let failures = store.accounts.compactMap { account -> String? in
            store.caches[account.id]?.lastError.map { "\(account.address)：\($0)" }
        }
        if !store.syncing.isEmpty {
            setStatus("正在收信（\(store.syncing.count) 个账户）…", symbol: "arrow.triangle.2.circlepath", color: MailboxUI.accent)
        } else if let first = failures.first {
            setStatus(failures.count > 1 ? "\(failures.count) 个账户收信失败" : first, symbol: "exclamationmark.triangle.fill", color: .systemOrange)
        } else if let last = store.accounts.compactMap({ store.caches[$0.id]?.lastSync }).min() {
            setStatus("已同步 · \(MailboxUI.time(last))", symbol: "checkmark.circle", color: .tertiaryLabelColor)
        } else { setStatus("", symbol: "circle", color: .tertiaryLabelColor) }
        status.toolTip = failures.isEmpty ? nil : failures.joined(separator: "\n") + "\n点击前往账户页重新授权"
        status.textColor = failures.isEmpty ? .secondaryLabelColor : .systemOrange
    }

    private func renderIndex() {
        MailboxUI.clear(index)
        let messages = visibleMessages()
        if messages.isEmpty {
            let text = store.accounts.isEmpty ? "连接邮箱后，收件箱会汇总在这里。"
                : unreadOnly ? "没有未读邮件。" : search.stringValue.isEmpty ? "收件箱是空的。" : "没有找到相关邮件。"
            let label = MailboxUI.paragraph(text, size: 12)
            label.alignment = .center
            index.addArrangedSubview(MailboxUI.padded(label, inset: 28))
            return
        }
        let multiple = store.accounts.count > 1
        var lastDay: MailStyle.Day?
        for message in messages.prefix(Self.maximumRows) {
            let day = MailStyle.day(message.date)
            if day != lastDay {
                lastDay = day
                let label = MailboxUI.label(day.title, size: 11, weight: .semibold, secondary: true)
                let header = NSView(); header.translatesAutoresizingMaskIntoConstraints = false
                header.addSubview(label); label.translatesAutoresizingMaskIntoConstraints = false
                NSLayoutConstraint.activate([
                    label.leadingAnchor.constraint(equalTo: header.leadingAnchor, constant: 20),
                    label.bottomAnchor.constraint(equalTo: header.bottomAnchor, constant: -4),
                    header.heightAnchor.constraint(equalToConstant: 30),
                ])
                index.addArrangedSubview(header)
            }
            let account = store.account(message.accountID)
            let sender = message.fromName.isEmpty ? message.fromAddress : message.fromName
            let content = MailMessageRow.Content(
                sender: sender, subject: message.subject.isEmpty ? "（无主题）" : message.subject,
                time: MailStyle.listTime(message.date),
                account: multiple ? (account?.address ?? "") : (account?.providerName ?? ""),
                accountColor: MailStyle.providerColor(account?.providerID),
                avatarSeed: message.fromAddress.isEmpty ? sender : message.fromAddress,
                unread: !message.seen, attachment: message.hasAttachments)
            index.addArrangedSubview(MailMessageRow(content, selected: !showingSetup && !composing && message.id == selectedID) { [weak self] in
                self?.select(message.id)
            })
        }
        let bottom = NSView(); bottom.translatesAutoresizingMaskIntoConstraints = false
        bottom.heightAnchor.constraint(equalToConstant: 12).isActive = true
        index.addArrangedSubview(bottom)
    }

    private func select(_ id: String) {
        guard confirmDiscardDraft() else { return }
        selectedID = id; showingSetup = false; composing = false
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
        if (notification.object as? NSTextField) === addressField { updateHelp(fromAddress: true) }
    }

    // MARK: Reader

    private func setDetail(_ content: NSView) {
        detail.subviews.forEach { $0.removeFromSuperview() }
        MailboxUI.pin(content, to: detail)
    }

    private func placeholder(symbol: String, title: String, text: String, action: (String, () -> Void)? = nil) -> NSView {
        let icon = MailStyle.symbol(symbol, size: 34, color: .tertiaryLabelColor, weight: .light)
        let titleLabel = MailboxUI.label(title, size: 15, weight: .semibold)
        let body = MailboxUI.paragraph(text, size: 12)
        body.alignment = .center
        body.widthAnchor.constraint(lessThanOrEqualToConstant: 360).isActive = true
        var views: [NSView] = [icon, titleLabel, body]
        if let action {
            let button = MailboxActionButton(action.0, symbol: "plus") { action.1() }
            button.emphasized = true
            views.append(button)
        }
        let column = NSStackView(views: views)
        column.orientation = .vertical; column.alignment = .centerX; column.spacing = 10
        column.setCustomSpacing(14, after: icon)
        if views.count > 3 { column.setCustomSpacing(16, after: body) }
        column.translatesAutoresizingMaskIntoConstraints = false
        let container = NSView()
        container.addSubview(column)
        NSLayoutConstraint.activate([
            column.centerXAnchor.constraint(equalTo: container.centerXAnchor),
            column.centerYAnchor.constraint(equalTo: container.centerYAnchor, constant: -20),
            column.leadingAnchor.constraint(greaterThanOrEqualTo: container.leadingAnchor, constant: 24),
        ])
        return container
    }

    private func renderDetail() {
        MailboxUI.clear(toolbar)
        feedback.stringValue = ""
        renderedDetailKey = detailKey()
        guard let id = selectedID, let message = store.allMessages.first(where: { $0.id == id }) else {
            heading.stringValue = "邮箱"; meta.stringValue = ""
            let add = MailboxActionButton("添加邮箱", symbol: "plus") { [weak self] in self?.showSetup() }
            add.toolTip = "添加或管理邮箱账户"
            let write = MailboxActionButton("写信", symbol: "square.and.pencil") { [weak self] in self?.compose(nil) }
            [add, write].forEach(toolbar.addArrangedSubview)
            let unread = store.unreadCount
            setDetail(placeholder(symbol: "envelope.open", title: "选择一封邮件",
                text: unread > 0 ? "左侧有 \(unread) 封未读邮件。阅读时可以回复，或把内容「加入 Buffer」。"
                    : "阅读时可以回复，或把内容「加入 Buffer」。点左上角的铅笔写新邮件。"))
            return
        }
        let account = store.account(message.accountID)
        heading.stringValue = message.subject.isEmpty ? "（无主题）" : message.subject
        meta.stringValue = ""
        heading.toolTip = heading.stringValue

        // Sender card
        let sender = message.fromName.isEmpty ? message.fromAddress : message.fromName
        let avatar = MailAvatarView(text: MailStyle.initials(sender), color: MailStyle.color(for: message.fromAddress.isEmpty ? sender : message.fromAddress), diameter: 40)
        let name = MailboxUI.label(sender, size: 14, weight: .semibold)
        let address = MailboxUI.label(message.fromAddress == sender ? "" : message.fromAddress, size: 12, secondary: true)
        address.isSelectable = true
        let nameRow = MailboxUI.stack([name, address, MailboxUI.spacer()], vertical: false, spacing: 6)
        let accountDot = NSView(); accountDot.wantsLayer = true; accountDot.layer?.cornerRadius = 3.5
        accountDot.layer?.backgroundColor = MailStyle.providerColor(account?.providerID).cgColor
        accountDot.translatesAutoresizingMaskIntoConstraints = false
        accountDot.widthAnchor.constraint(equalToConstant: 7).isActive = true
        accountDot.heightAnchor.constraint(equalToConstant: 7).isActive = true
        let recipients = MailboxUI.label("发给 \(message.to.isEmpty ? (account?.address ?? "") : message.to)", size: 11, secondary: true)
        recipients.toolTip = message.to
        let accountLabel = MailboxUI.label(account?.address ?? "", size: 11, secondary: true)
        let toRow = MailboxUI.stack([recipients, MailboxUI.label("·", size: 11, secondary: true), accountDot, accountLabel, MailboxUI.spacer()], vertical: false, spacing: 5)
        let date = MailboxUI.label(MailStyle.fullTime(message.date), size: 11, secondary: true)
        date.setContentCompressionResistancePriority(.required, for: .horizontal)
        let identity = MailboxUI.stack([nameRow, toRow], spacing: 4)
        identity.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        let senderRow = MailboxUI.stack([avatar, identity, MailboxUI.spacer(), date], vertical: false, spacing: 12)
        senderRow.alignment = .top
        var headerViews: [NSView] = [senderRow]

        guard let body = store.body(for: message) else {
            let spinner = NSProgressIndicator(); spinner.style = .spinning; spinner.controlSize = .small; spinner.startAnimation(nil)
            let loading = MailboxUI.stack([spinner, MailboxUI.label("正在读取正文…", size: 12, secondary: true)], vertical: false, spacing: 8)
            headerViews.append(loading)
            setDetail(MailboxUI.stack([MailboxUI.padded(MailboxUI.stack(headerViews, spacing: 16), inset: 24), MailboxUI.spacer()], spacing: 0))
            store.loadBody(message) { [weak self] result in
                guard let self, self.selectedID == id, !self.showingSetup, !self.composing else { return }
                if case let .failure(error) = result {
                    headerViews.removeLast()
                    let failure = MailboxUI.paragraph("正文读取失败：\((error as? LocalizedError)?.errorDescription ?? error.localizedDescription)", size: 12)
                    failure.textColor = .systemOrange
                    headerViews.append(failure)
                    self.setDetail(MailboxUI.stack([MailboxUI.padded(MailboxUI.stack(headerViews, spacing: 16), inset: 24), MailboxUI.spacer()], spacing: 0))
                } else { self.renderDetail() }
            }
            return
        }

        let reply = MailboxActionButton("回复", symbol: "arrowshape.turn.up.left") { [weak self] in self?.compose(message) }
        let quote = "\(message.fromName)：\(message.subject)\n\n\(body.text)"
        let stage = MailboxActionButton("加入 Buffer", symbol: "text.badge.plus") { [weak self] in
            guard let self else { return }
            BufferModel.shared.stageExternalSemantic(quote, origin: .plugin(id: self.pluginID))
            self.feedback.stringValue = "已加入 Buffer，打开 Buffer 后可继续编辑"
        }
        let copy = MailboxActionButton("", symbol: "doc.on.doc") { [weak self] in
            NSPasteboard.general.clearContents(); NSPasteboard.general.setString(body.text, forType: .string)
            self?.feedback.stringValue = "正文已复制"
        }
        copy.toolTip = "复制正文"; copy.setAccessibilityLabel("复制正文")
        [reply, stage, copy].forEach(toolbar.addArrangedSubview)

        if !body.attachments.isEmpty {
            let chips = body.attachments.prefix(6).map { MailChip($0, symbol: "paperclip") as NSView }
            let more = body.attachments.count > 6 ? [MailChip("另有 \(body.attachments.count - 6) 个") as NSView] : []
            let row = MailboxUI.stack(chips + more + [MailboxUI.spacer()], vertical: false, spacing: 6)
            row.toolTip = "附件不会下载；需要时请在网页邮箱中打开。"
            headerViews.append(row)
        }
        var notes: [String] = []
        if body.wasHTML { notes.append("这封邮件只有网页版本，已转为纯文本显示，图片和外部资源不会加载。") }
        if body.truncated { notes.append("邮件较大，只显示了前 2 MB。") }
        if !notes.isEmpty {
            let note = MailboxUI.paragraph(notes.joined(separator: " "), size: 11)
            let row = MailboxUI.stack([MailStyle.symbol("info.circle", size: 11), note], vertical: false, spacing: 6)
            row.alignment = .top
            headerViews.append(MailCardView.wrapping(row, inset: 9, fill: NSColor.labelColor.withAlphaComponent(0.04)))
        }

        let text = MailReaderTextView()
        text.isEditable = false; text.isSelectable = true; text.drawsBackground = false
        text.isRichText = false
        text.textContainerInset = NSSize(width: 32, height: 20)
        text.horizontalInset = 32
        text.isVerticallyResizable = true; text.isHorizontallyResizable = false
        text.autoresizingMask = [.width]
        text.isAutomaticLinkDetectionEnabled = true
        let paragraph = NSMutableParagraphStyle()
        paragraph.lineSpacing = MailboxUI.bodyLineSpacing
        let content = body.text.isEmpty ? "（正文为空）" : body.text
        text.textStorage?.setAttributedString(NSAttributedString(string: content, attributes: [
            .font: NSFont.systemFont(ofSize: MailboxUI.bodyFontSize), .foregroundColor: NSColor.labelColor, .paragraphStyle: paragraph]))
        text.checkTextInDocument(nil)
        let scroll = NSScrollView()
        scroll.drawsBackground = false; scroll.hasVerticalScroller = true; scroll.autohidesScrollers = true
        scroll.documentView = text
        text.frame = NSRect(x: 0, y: 0, width: max(400, detail.bounds.width), height: 400)
        let header = MailboxUI.padded(MailboxUI.stack(headerViews, spacing: 12), inset: 24)
        let separator = MailboxUI.padded(MailboxUI.line(), inset: 0)
        setDetail(MailboxUI.stack([header, separator, scroll], spacing: 0))
    }

    func debugSelect(_ id: String?) { _ = view; selectedID = id; showingSetup = false; composing = false; refreshUI() }
    func debugCompose(replyingTo id: String?) { _ = view; compose(id.flatMap { id in store.allMessages.first { $0.id == id } }) }
    func debugShowSetup() { _ = view; composing = false; showSetup() }
    func debugReauthorize(_ id: UUID) { if let account = store.accounts.first(where: { $0.id == id }) { reauthorize(account) } }

    // MARK: Composer

    private var draftHasContent: Bool {
        composing && !(toField.stringValue.isEmpty && ccField.stringValue.isEmpty
            && subjectField.stringValue.isEmpty && composeBody.string.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
    }

    private func confirmDiscardDraft() -> Bool {
        guard draftHasContent, !sending else { return !sending }
        let alert = NSAlert()
        alert.messageText = "放弃正在写的邮件？"
        alert.informativeText = "收件人、主题和正文都不会保存。"
        alert.addButton(withTitle: "放弃"); alert.addButton(withTitle: "继续写")
        return alert.runModal() == .alertFirstButtonReturn
    }

    /// Opens the composer, empty or as a reply to `original`.
    private func compose(_ original: MailMessageSummary?) {
        guard !store.accounts.isEmpty else { showSetup(); return }
        guard confirmDiscardDraft() else { return }
        let account = original.flatMap { store.account($0.accountID) }
            ?? accountFilter.flatMap(store.account) ?? store.accounts[0]
        composeAccountID = account.id
        if let original {
            let reply = MailOutgoing.reply(to: original, body: store.body(for: original), from: account)
            toField.stringValue = reply.to.joined(separator: ", ")
            subjectField.stringValue = reply.subject
            composeBody.string = reply.body
            composeThread = (reply.inReplyTo, reply.references)
        } else {
            toField.stringValue = ""; subjectField.stringValue = ""; composeBody.string = ""
            composeThread = nil
        }
        ccField.stringValue = ""
        composeFeedback.stringValue = ""
        composing = true; showingSetup = false
        renderIndex(); renderCompose()
        view.window?.makeFirstResponder(original == nil ? toField : composeBody)
        composeBody.setSelectedRange(NSRange(location: 0, length: 0))
    }

    private func renderCompose() {
        MailboxUI.clear(toolbar)
        feedback.stringValue = ""
        heading.stringValue = composeThread == nil ? "新邮件" : "回复"
        heading.toolTip = nil
        meta.stringValue = "纯文本 · 点「发送」才会发出，不会自动发送或重试"
        fromPicker.removeAllItems()
        for account in store.accounts { fromPicker.addItem(withTitle: account.address) }
        if let id = composeAccountID, let position = store.accounts.firstIndex(where: { $0.id == id }) {
            fromPicker.selectItem(at: position)
        }
        sendButton = MailboxActionButton(sending ? "正在发送…" : "发送", symbol: "paperplane.fill") { [weak self] in self?.send() }
        sendButton.emphasized = true; sendButton.isEnabled = !sending
        let fromBuffer = MailboxActionButton("从 Buffer 带入", symbol: "text.insert") { [weak self] in self?.insertFromBuffer() }
        fromBuffer.toolTip = "把 Buffer 里的文字插入到正文光标处"
        let cancel = MailboxActionButton("", symbol: "xmark") { [weak self] in
            guard let self, self.confirmDiscardDraft() else { return }
            self.composing = false; self.refreshUI()
        }
        cancel.toolTip = "取消"; cancel.setAccessibilityLabel("取消")
        [fromBuffer, cancel, sendButton].forEach(toolbar.addArrangedSubview)

        func row(_ title: String, _ field: NSView) -> NSView {
            let label = MailboxUI.label(title, size: 12, secondary: true)
            label.widthAnchor.constraint(equalToConstant: 52).isActive = true
            let line = MailboxUI.stack([label, field], vertical: false, spacing: 8)
            let container = NSView(); container.translatesAutoresizingMaskIntoConstraints = false
            container.addSubview(line)
            NSLayoutConstraint.activate([
                line.leadingAnchor.constraint(equalTo: container.leadingAnchor, constant: 24),
                line.trailingAnchor.constraint(equalTo: container.trailingAnchor, constant: -24),
                line.centerYAnchor.constraint(equalTo: container.centerYAnchor),
                container.heightAnchor.constraint(equalToConstant: 40),
            ])
            return container
        }
        func rule() -> NSView { MailboxUI.padded(MailboxUI.line(), inset: 0) }
        let bodyScroll = NSScrollView()
        bodyScroll.drawsBackground = false; bodyScroll.hasVerticalScroller = true; bodyScroll.autohidesScrollers = true
        bodyScroll.borderType = .noBorder
        bodyScroll.documentView = composeBody
        composeBody.frame = NSRect(x: 0, y: 0, width: max(400, detail.bounds.width), height: 300)
        bodyScroll.setContentHuggingPriority(.defaultLow, for: .vertical)
        bodyScroll.heightAnchor.constraint(greaterThanOrEqualToConstant: 160).isActive = true
        let feedbackRow = MailboxUI.padded(composeFeedback, inset: 12)
        let column = MailboxUI.stack([row("发件人", fromPicker), rule(), row("收件人", toField), rule(), row("抄送", ccField), rule(),
                                      row("主题", subjectField), rule(), bodyScroll, feedbackRow], spacing: 0)
        setDetail(column)
    }

    private func insertFromBuffer() {
        let text = BufferModel.shared.stagedText
        guard !text.isEmpty else { composeFeedback.stringValue = "Buffer 里没有文字"; return }
        composeBody.insertText(text, replacementRange: composeBody.selectedRange())
        composeFeedback.stringValue = "已插入 Buffer 里的 \(text.count) 个字"
    }

    private func send() {
        guard !sending else { return }
        let position = fromPicker.indexOfSelectedItem
        guard position >= 0, position < store.accounts.count else { composeFeedback.stringValue = "请选择发件账户"; return }
        let account = store.accounts[position]
        let to = MailOutgoing.parseAddresses(toField.stringValue)
        let cc = MailOutgoing.parseAddresses(ccField.stringValue)
        guard !to.isEmpty else { composeFeedback.stringValue = "请填写收件人"; return }
        if let bad = (to + cc).first(where: { !MailOutgoing.isValidAddress($0) }) {
            composeFeedback.stringValue = "地址格式不对：\(bad)"; return
        }
        let subject = subjectField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
        if subject.isEmpty {
            let alert = NSAlert()
            alert.messageText = "没有主题，仍然发送？"
            alert.addButton(withTitle: "发送"); alert.addButton(withTitle: "取消")
            guard alert.runModal() == .alertFirstButtonReturn else { return }
        }
        let message = MailOutgoing(fromAddress: account.address, to: to, cc: cc, subject: subject, body: composeBody.string,
                                   inReplyTo: composeThread?.inReplyTo, references: composeThread?.references ?? [],
                                   messageID: MailOutgoing.newMessageID(domain: account.address.split(separator: "@").last.map(String.init)))
        sending = true; sendButton.title = "正在发送…"; sendButton.isEnabled = false
        composeFeedback.stringValue = "正在通过 \(account.smtpHost) 发送…"
        Task { @MainActor in
            defer { sending = false; sendButton?.title = "发送"; sendButton?.isEnabled = true }
            do {
                let result = try await store.send(message, from: account.id)
                composing = false
                refreshUI()
                if result.providerFilesCopy || result.sentCopyFolder != nil {
                    feedback.stringValue = "已发送给 \(to.joined(separator: "、"))"
                } else {
                    feedback.stringValue = "已发送；但没能存入「已发送」：\(result.copyError ?? "未知原因")"
                }
            } catch {
                IMELog.write("mail send failed provider=\(account.providerID ?? "custom")")
                composeFeedback.stringValue = "发送失败：" + ((error as? LocalizedError)?.errorDescription ?? error.localizedDescription)
            }
        }
    }

    // MARK: Accounts

    @objc private func statusClicked() {
        guard store.accounts.contains(where: { store.caches[$0.id]?.lastError != nil }) else { return }
        showSetup()
    }

    /// Re-adding an existing address keeps its cache and replaces only the stored code.
    private func reauthorize(_ account: MailAccount) {
        if let tile = account.providerID.flatMap(tileID(forPreset:)) { setupProvider = tile }
        addressField.stringValue = account.address
        passwordField.stringValue = ""
        // A hand-configured account shows its servers, which is also where a
        // missing SMTP server is filled in.
        if account.providerID == nil || account.smtpHost.isEmpty {
            hostField.stringValue = account.imapHost
            smtpHostField.stringValue = account.smtpHost
            if !showsHost { showsHost = true; renderSetup() }
        }
        updateHelp(fromAddress: false)
        setupFeedback.stringValue = "在邮箱网页里重新生成授权码，粘贴到这里后点「验证并添加」。已收到的邮件会保留。"
        view.window?.makeFirstResponder(passwordField)
        passwordField.scrollToVisible(passwordField.bounds.insetBy(dx: 0, dy: -60))
    }

    private func showSetup() {
        guard confirmDiscardDraft() else { return }
        showingSetup = true; composing = false
        renderIndex(); renderSetup()
    }

    private func sectionTitle(_ text: String) -> NSTextField {
        MailboxUI.label(text, size: 12, weight: .semibold, secondary: true)
    }

    private func renderSetup() {
        MailboxUI.clear(toolbar)
        feedback.stringValue = ""
        heading.stringValue = store.accounts.isEmpty ? "连接邮箱" : "邮箱账户"
        heading.toolTip = nil
        meta.stringValue = "授权码只保存在本机钥匙串，可随时移除"
        if !store.accounts.isEmpty {
            let back = MailboxActionButton("返回邮件", symbol: "chevron.left") { [weak self] in
                self?.showingSetup = false; self?.refreshUI()
            }
            toolbar.addArrangedSubview(back)
        }

        var rows: [NSView] = []
        if store.accounts.isEmpty {
            let icon = MailAvatarView(text: "", color: MailboxUI.selection, diameter: 52)
            let glyph = MailStyle.symbol("envelope.fill", size: 22, color: MailboxUI.accent)
            icon.addSubview(glyph)
            NSLayoutConstraint.activate([glyph.centerXAnchor.constraint(equalTo: icon.centerXAnchor),
                                         glyph.centerYAnchor.constraint(equalTo: icon.centerYAnchor)])
            let title = MailboxUI.label("把常用邮箱收进 Mailbox", size: 18, weight: .semibold)
            let text = MailboxUI.paragraph("用邮箱网页里生成的授权码登录，就能在这里收信、回复，并把邮件内容加入 Buffer。", size: 13)
            rows.append(MailboxUI.stack([MailboxUI.stack([icon, MailboxUI.spacer()], vertical: false), title, text], spacing: 8))
        }

        // 1. Provider
        tiles = Self.providerTiles.map { tile in
            let color = tile.id == "other" ? NSColor.tertiaryLabelColor : MailStyle.providerColor(tile.presets.first ?? tile.id)
            return MailProviderTile(id: tile.id, name: tile.name, mark: tile.mark, color: color) { [weak self] in
                self?.chooseProvider(tile.id)
            }
        }
        let grid = MailTileGrid(tiles)
        rows.append(MailboxUI.stack([sectionTitle("选择邮箱服务"), grid], spacing: 10))

        // 2. Credentials
        addButton = MailboxActionButton(adding ? "正在验证…" : "验证并添加", symbol: "checkmark") { [weak self] in self?.addAccount() }
        addButton.emphasized = true; addButton.isEnabled = !adding
        let manual = MailboxActionButton(showsHost ? "收起服务器设置" : "手动填写服务器", symbol: "gearshape") { [weak self] in
            guard let self else { return }
            self.showsHost.toggle(); self.hostRow?.isHidden = !self.showsHost
            self.renderSetup()
        }
        manual.isBordered = false; manual.contentTintColor = .secondaryLabelColor
        let actions = MailboxUI.stack([addButton, MailboxUI.spacer(), manual], vertical: false)
        let hint = MailboxUI.stack([MailStyle.symbol("lightbulb", size: 12, color: MailboxUI.accent), helpLabel], vertical: false, spacing: 8)
        hint.alignment = .top
        let hintCard = MailCardView.wrapping(hint, inset: 12, fill: MailboxUI.selection.withAlphaComponent(0.55))
        hintCard.border = false
        let host = MailboxUI.stack([
            MailboxUI.stack([MailboxUI.label("IMAP 服务器（收信，端口 993）", size: 11, secondary: true), hostField], spacing: 4),
            MailboxUI.stack([MailboxUI.label("SMTP 服务器（发信，端口 465）", size: 11, secondary: true), smtpHostField], spacing: 4),
        ], spacing: 12)
        host.isHidden = !showsHost
        hostRow = host
        for field in [addressField, passwordField, hostField, smtpHostField] {
            field.widthAnchor.constraint(lessThanOrEqualToConstant: 520).isActive = true
        }
        let form = MailboxUI.stack([
            MailboxUI.stack([MailboxUI.label("邮箱地址", size: 11, secondary: true), addressField], spacing: 4),
            MailboxUI.stack([MailboxUI.label("授权码", size: 11, secondary: true), passwordField], spacing: 4),
            host, hintCard, actions, setupFeedback,
        ], spacing: 12)
        rows.append(MailboxUI.stack([sectionTitle("填写账户"), MailCardView.wrapping(form, inset: 18)], spacing: 10))

        // 3. Accounts
        if !store.accounts.isEmpty {
            var cards: [NSView] = []
            for account in store.accounts {
                let state = store.caches[account.id]
                let syncing = store.syncing.contains(account.id)
                let (text, color): (String, NSColor) = syncing ? ("正在收信…", MailboxUI.accent)
                    : state?.lastError.map { ($0, NSColor.systemOrange) }
                    ?? state?.lastSync.map { ("上次收信 \(MailboxUI.time($0)) · 收件箱 \(state?.messages.count ?? 0) 封", NSColor.secondaryLabelColor) }
                    ?? ("尚未收信", .tertiaryLabelColor)
                let mark = MailAvatarView(text: MailStyle.initials(account.providerName), color: MailStyle.providerColor(account.providerID), diameter: 32)
                let detail = MailboxUI.label("\(account.providerName) · \(text)", size: 11, secondary: true)
                detail.textColor = color; detail.toolTip = text
                detail.maximumNumberOfLines = 1; detail.lineBreakMode = .byTruncatingTail
                let label = MailboxUI.stack([MailboxUI.label(account.address, size: 13, weight: .medium), detail], spacing: 3)
                label.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
                let remove = MailboxActionButton("", symbol: "trash") { [weak self] in self?.confirmRemove(account) }
                remove.toolTip = "移除 \(account.address)"; remove.setAccessibilityLabel("移除 \(account.address)")
                remove.isBordered = false; remove.contentTintColor = .secondaryLabelColor
                var trailing: [NSView] = [remove]
                if state?.lastError != nil, !syncing {
                    let fix = MailboxActionButton("重新授权", symbol: "key") { [weak self] in self?.reauthorize(account) }
                    fix.toolTip = "为 \(account.address) 填写新的授权码"
                    fix.setContentCompressionResistancePriority(.required, for: .horizontal)
                    fix.setContentHuggingPriority(.required, for: .horizontal)
                    trailing.insert(fix, at: 0)
                }
                cards.append(MailboxUI.stack([mark, label, MailboxUI.spacer()] + trailing, vertical: false, spacing: 12))
            }
            var list: [NSView] = []
            for (offset, card) in cards.enumerated() {
                if offset > 0 { list.append(MailboxUI.line()) }
                list.append(card)
            }
            rows.append(MailboxUI.stack([sectionTitle("已连接 \(store.accounts.count) 个账户"),
                                         MailCardView.wrapping(MailboxUI.stack(list, spacing: 12), inset: 14)], spacing: 10))
        }

        let column = MailboxUI.stack(rows, spacing: 26)
        column.widthAnchor.constraint(lessThanOrEqualToConstant: 640).isActive = true
        let flow = MailboxFlowView()
        flow.addArrangedSubview(MailboxUI.padded(column, inset: 28))
        setDetail(MailboxUI.scroll(flow))
        updateHelp(fromAddress: false)
    }

    private func chooseProvider(_ id: String) {
        setupProvider = id
        if id == "other" && !showsHost { showsHost = true; hostRow?.isHidden = false }
        updateHelp(fromAddress: false)
        view.window?.makeFirstResponder(addressField)
    }

    private func tileID(forPreset preset: String) -> String? {
        Self.providerTiles.first { $0.presets.contains(preset) }?.id
    }

    private func updateHelp(fromAddress: Bool) {
        let address = addressField.stringValue
        let preset = MailProviderPreset.match(address: address)
        if fromAddress, let preset, let tile = tileID(forPreset: preset.id) { setupProvider = tile }
        for tile in tiles { tile.selectedTile = tile.providerID == setupProvider }
        let tile = Self.providerTiles.first { $0.id == setupProvider }
        let tilePreset = tile?.presets.first.flatMap { id in MailProviderPreset.all.first { $0.id == id } }
        let shown = preset ?? tilePreset
        let examples = ["qq": "name@qq.com", "netease": "name@163.com", "sina": "name@sina.com", "gmail": "name@gmail.com",
                        "aliyun": "name@你的公司域名", "exmail": "name@你的公司域名", "qiye163": "name@你的公司域名", "other": "name@example.com"]
        addressField.placeholderString = "邮箱地址，例如 " + (examples[setupProvider ?? ""] ?? "name@qq.com")
        hostField.placeholderString = shown.map { "IMAP 服务器：\($0.imapHost)（可留空）" } ?? "IMAP 服务器，例如 imap.example.com"
        helpLabel.stringValue = shown?.passwordHelp
            ?? (setupProvider == "other"
                ? "在邮箱网页的设置里开启 IMAP/SMTP，生成授权码或应用专用密码；如果地址没有被自动识别，请手动填写 IMAP 服务器。"
                : "先选择邮箱服务，或直接填写邮箱地址。QQ、网易、新浪需要在邮箱网页设置里开启 IMAP 并生成授权码；Gmail 需要开启两步验证后生成应用专用密码。")
        if preset == nil, address.split(separator: "@").last?.contains(".") == true {
            // Custom domains: identify the hosting provider from MX records.
            Task { @MainActor [weak self] in
                try? await Task.sleep(nanoseconds: 400_000_000)
                guard let self, self.addressField.stringValue == address,
                      let detected = await MailDomainDetector.preset(for: address),
                      self.addressField.stringValue == address else { return }
                if let tile = self.tileID(forPreset: detected.id) {
                    self.setupProvider = tile
                    for view in self.tiles { view.selectedTile = view.providerID == tile }
                }
                self.hostField.placeholderString = "IMAP 服务器：\(detected.imapHost)（\(detected.name)，可留空）"
                self.helpLabel.stringValue = "已识别为\(detected.name)。" + detected.passwordHelp
            }
        }
    }

    private func addAccount() {
        guard !adding else { return }
        let address = addressField.stringValue
        let password = passwordField.stringValue.replacingOccurrences(of: " ", with: "")
        guard !address.isEmpty, !password.isEmpty else { setupFeedback.stringValue = "请填写邮箱地址和授权码"; return }
        adding = true; addButton.title = "正在验证…"; addButton.isEnabled = false
        setupFeedback.stringValue = "正在登录并读取收件箱…"
        let host = hostField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
        let smtpHost = smtpHostField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
        Task { @MainActor in
            defer { adding = false; addButton.title = "验证并添加"; addButton.isEnabled = true }
            do {
                let account = try await store.addAccount(address: address, password: password, imapHost: host, smtpHost: smtpHost)
                passwordField.stringValue = ""; addressField.stringValue = ""; hostField.stringValue = ""
                smtpHostField.stringValue = ""
                setupFeedback.stringValue = ""; setupProvider = nil; showsHost = false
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
