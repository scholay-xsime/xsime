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

    // Composer
    private var composing = false
    private var composeAccountID: UUID?
    private var composeThread: (inReplyTo: String?, references: [String])?
    private let fromPicker = NSPopUpButton()
    private let toField = NSTextField()
    private let ccField = NSTextField()
    private let subjectField = NSTextField()
    private let composeBody = NSTextView()
    private let composeFeedback = MailboxFeedbackLabel()
    private var sendButton: MailboxActionButton!
    private var sending = false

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
        let write = MailboxActionButton("", symbol: "square.and.pencil") { [weak self] in self?.compose(nil) }
        write.toolTip = "写信"; write.setAccessibilityLabel("写信")
        let titleRow = MailboxUI.stack([title, MailboxUI.spacer(), refresh, write, add], vertical: false)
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
        for field in [toField, ccField, subjectField] {
            field.font = .systemFont(ofSize: 13)
            field.lineBreakMode = .byTruncatingTail
        }
        fromPicker.font = .systemFont(ofSize: 12)
        composeBody.isRichText = false; composeBody.font = .systemFont(ofSize: MailboxUI.bodyFontSize)
        composeBody.isAutomaticQuoteSubstitutionEnabled = false; composeBody.isAutomaticDashSubstitutionEnabled = false
        composeBody.allowsUndo = true; composeBody.drawsBackground = false
        composeBody.textContainerInset = NSSize(width: 4, height: 8)
        composeBody.isVerticallyResizable = true; composeBody.isHorizontallyResizable = false
        composeBody.autoresizingMask = [.width]; composeBody.textContainer?.widthTracksTextView = true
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
        if showingSetup { renderSetup() } else if composing { renderCompose() } else { renderDetail() }
    }

    /// Background syncs refresh the list and status only. The setup form is never
    /// rebuilt under the user's typing, and an open message keeps its scroll position.
    private func storeChanged() {
        rebuildAccountPicker()
        renderStatus()
        renderIndex()
        guard !showingSetup, !composing else { return }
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
                                        selected: !showingSetup && !composing && message.id == selectedID, unread: !message.seen) { [weak self] in
                self?.select(message.id)
            }
            index.addArrangedSubview(row)
        }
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
                "所有账户的收件箱汇总在这里。\n选择左侧一封邮件阅读，可以回复或「加入 Buffer」；点左上角的铅笔写新邮件。", size: 14), inset: 40))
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
                guard let self, self.selectedID == id, !self.showingSetup, !self.composing else { return }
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
        let copy = MailboxActionButton("", symbol: "doc.on.doc") { [weak self] in
            NSPasteboard.general.clearContents(); NSPasteboard.general.setString(body.text, forType: .string)
            self?.feedback.stringValue = "正文已复制"
        }
        copy.toolTip = "复制正文"; copy.setAccessibilityLabel("复制正文")
        let reply = MailboxActionButton("回复", symbol: "arrowshape.turn.up.left") { [weak self] in self?.compose(message) }
        [reply, stage, copy].forEach(toolbar.addArrangedSubview)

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

    func debugSelect(_ id: String?) { _ = view; selectedID = id; showingSetup = false; composing = false; refreshUI() }
    func debugCompose(replyingTo id: String?) { _ = view; compose(id.flatMap { id in store.allMessages.first { $0.id == id } }) }
    func debugShowSetup() { _ = view; showSetup() }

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
        heading.stringValue = composeThread == nil ? "写信" : "回复"
        meta.stringValue = "纯文本邮件。点「发送」才会发出，不会自动发送或重试。"
        fromPicker.removeAllItems()
        for account in store.accounts { fromPicker.addItem(withTitle: account.address) }
        if let id = composeAccountID, let position = store.accounts.firstIndex(where: { $0.id == id }) {
            fromPicker.selectItem(at: position)
        }
        toField.placeholderString = "收件人，多个地址用逗号分隔"
        ccField.placeholderString = "抄送（可选）"
        subjectField.placeholderString = "主题"
        sendButton = MailboxActionButton(sending ? "正在发送…" : "发送", symbol: "paperplane") { [weak self] in self?.send() }
        sendButton.emphasized = true; sendButton.isEnabled = !sending
        let fromBuffer = MailboxActionButton("从 Buffer 带入", symbol: "text.insert") { [weak self] in self?.insertFromBuffer() }
        fromBuffer.toolTip = "把 Buffer 里的文字插入到正文光标处"
        let cancel = MailboxActionButton("取消", symbol: "xmark") { [weak self] in
            guard let self, self.confirmDiscardDraft() else { return }
            self.composing = false; self.refreshUI()
        }
        [sendButton, fromBuffer, cancel].forEach(toolbar.addArrangedSubview)

        func row(_ title: String, _ field: NSView) -> NSView {
            let label = MailboxUI.label(title, size: 12, secondary: true)
            label.widthAnchor.constraint(equalToConstant: 52).isActive = true
            return MailboxUI.stack([label, field], vertical: false, spacing: 8)
        }
        let bodyScroll = NSScrollView()
        bodyScroll.drawsBackground = false; bodyScroll.hasVerticalScroller = true; bodyScroll.autohidesScrollers = true
        bodyScroll.borderType = .noBorder
        bodyScroll.documentView = composeBody
        composeBody.frame = NSRect(x: 0, y: 0, width: max(400, detail.bounds.width - 2 * MailboxUI.contentInset), height: 300)
        bodyScroll.setContentHuggingPriority(.defaultLow, for: .vertical)
        bodyScroll.heightAnchor.constraint(greaterThanOrEqualToConstant: 160).isActive = true
        let fields = MailboxUI.stack([row("发件人", fromPicker), row("收件人", toField), row("抄送", ccField),
                                      row("主题", subjectField)], spacing: 8)
        let column = MailboxUI.stack([fields, MailboxUI.line(), bodyScroll, composeFeedback], spacing: 10)
        setDetail(MailboxUI.padded(column, inset: MailboxUI.contentInset + 8))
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

    private func showSetup() {
        guard confirmDiscardDraft() else { return }
        showingSetup = true; composing = false
        renderIndex(); renderSetup()
    }

    private func renderSetup() {
        MailboxUI.clear(toolbar)
        heading.stringValue = "邮箱账户"
        meta.stringValue = "用授权码收发邮件（IMAP 收信、SMTP 发信）；授权码只保存在本机钥匙串。"
        addressField.placeholderString = "邮箱地址，例如 name@qq.com"
        passwordField.placeholderString = "授权码 / 应用专用密码（不是登录密码）"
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
