import AppKit
import Carbon.HIToolbox
import Combine
import RimesCore

/// 信箱「手机」: the phones paired with this Mac, and a place to write one of them a text.
/// It sends the way "发送到手机" does everywhere else, through `PhoneSending`, and nothing
/// leaves this Mac before 「发送」. The text is never logged.
@MainActor
final class MailboxPhoneWorkspace: NSViewController {
    static let railID = "phone"
    static let title = "手机"

    private let source: @MainActor () -> MacAccount
    var bufferText: @MainActor () -> String?
    var openAccount: @MainActor (AccountPage) -> Void

    private let list = MailboxFlowView()
    private let listColumn = NSView()
    private let detail = NSView()
    private let placeholder = NSView()
    private let placeholderLine = MailboxUI.label("", size: 13, secondary: true)
    private var placeholderButton: MailboxActionButton!
    private let heading = MailboxUI.label("", size: 16, weight: .semibold)
    private let meta = MailboxUI.label("", size: 11, secondary: true)
    private let editor = MailboxComposerTextView()
    private let feedback = MailboxFeedbackLabel()
    private var fromBuffer: MailboxActionButton!
    private var sendButton: MailboxActionButton!

    private var watching: AnyCancellable?
    private weak var watched: MacAccount?
    private var state = DeviceLinkState()
    private var selectedID: DeviceID?
    private var sending = false
    /// What became of the last text to each phone. One that is on its way is followed, so
    /// that its arrival is told too.
    private var outcomes: [DeviceID: (text: String, isProblem: Bool, follows: Bool)] = [:]
    private var listed: [DeviceID] = []
    private var placeholderPage = AccountPage.account

    init(source: @escaping @MainActor () -> MacAccount = { .shared },
         bufferText: @escaping @MainActor () -> String? = MailboxPhoneWorkspace.stagedBufferText,
         openAccount: @escaping @MainActor (AccountPage) -> Void = { SettingsWindowController.shared.showAccount($0) }) {
        self.source = source
        self.bufferText = bufferText
        self.openAccount = openAccount
        super.init(nibName: nil, bundle: nil)
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) unavailable") }

    /// What the Buffer holds now. Nothing while somebody is at a password field.
    static func stagedBufferText() -> String? {
        guard !IsSecureEventInputEnabled() else { return nil }
        let text = BufferModel.shared.stagedText
        return text.contains { !$0.isWhitespace } ? text : nil
    }

    // MARK: Building

    override func loadView() {
        view = MailboxSurface()

        let scroll = MailboxUI.scroll(list)
        MailboxUI.pin(scroll, to: listColumn)
        let divider = MailboxSurface(.separatorColor)
        for column in [listColumn, divider, detail, placeholder] {
            column.translatesAutoresizingMaskIntoConstraints = false
            view.addSubview(column)
        }

        placeholderButton = MailboxActionButton("") { [weak self] in
            guard let self else { return }
            self.openAccount(self.placeholderPage)
        }
        let waiting = NSStackView(views: [placeholderLine, placeholderButton])
        waiting.orientation = .vertical
        waiting.alignment = .centerX
        waiting.spacing = 12
        waiting.translatesAutoresizingMaskIntoConstraints = false
        placeholderLine.setContentCompressionResistancePriority(.required, for: .horizontal)
        placeholder.addSubview(waiting)

        editor.isRichText = false
        editor.font = .systemFont(ofSize: MailboxUI.bodyFontSize)
        editor.textContainerInset = NSSize(width: 8, height: 8)
        editor.isVerticallyResizable = true
        editor.autoresizingMask = [.width]
        editor.textContainer?.widthTracksTextView = true
        editor.placeholder = "要发到手机的文字"
        editor.setAccessibilityLabel("要发到手机的文字")
        editor.allowsUndo = true
        editor.changed = { [weak self] _ in self?.textChanged() }
        editor.submit = { [weak self] in self?.send() }
        let editorScroll = NSScrollView()
        editorScroll.documentView = editor
        editorScroll.hasVerticalScroller = true
        editorScroll.autohidesScrollers = true
        editorScroll.borderType = .noBorder
        editorScroll.drawsBackground = false
        editor.drawsBackground = false
        let box = MailboxPhoneTextBox()
        MailboxUI.pin(editorScroll, to: box, inset: 1)

        fromBuffer = MailboxActionButton("从\(HostNames.buffer)带入", symbol: "text.insert") { [weak self] in self?.takeBufferText() }
        sendButton = MailboxActionButton("发送", symbol: "paperplane") { [weak self] in self?.send() }
        sendButton.emphasized = true
        let actions = MailboxUI.stack([fromBuffer, feedback, MailboxUI.spacer(), sendButton], vertical: false, spacing: 10)
        let column = MailboxUI.stack([heading, meta, box, actions], spacing: 8)
        column.setCustomSpacing(14, after: meta)
        column.setCustomSpacing(12, after: box)
        MailboxUI.pin(column, to: detail, inset: 20)

        NSLayoutConstraint.activate([
            listColumn.leadingAnchor.constraint(equalTo: view.leadingAnchor),
            listColumn.topAnchor.constraint(equalTo: view.topAnchor),
            listColumn.bottomAnchor.constraint(equalTo: view.bottomAnchor),
            listColumn.widthAnchor.constraint(equalToConstant: MailboxUI.inboxListWidth),
            divider.leadingAnchor.constraint(equalTo: listColumn.trailingAnchor),
            divider.topAnchor.constraint(equalTo: view.topAnchor),
            divider.bottomAnchor.constraint(equalTo: view.bottomAnchor),
            divider.widthAnchor.constraint(equalToConstant: 1),
            detail.leadingAnchor.constraint(equalTo: divider.trailingAnchor),
            detail.trailingAnchor.constraint(equalTo: view.trailingAnchor),
            detail.topAnchor.constraint(equalTo: view.topAnchor),
            detail.bottomAnchor.constraint(equalTo: view.bottomAnchor),
            placeholder.leadingAnchor.constraint(equalTo: view.leadingAnchor),
            placeholder.trailingAnchor.constraint(equalTo: view.trailingAnchor),
            placeholder.topAnchor.constraint(equalTo: view.topAnchor),
            placeholder.bottomAnchor.constraint(equalTo: view.bottomAnchor),
            waiting.centerXAnchor.constraint(equalTo: placeholder.centerXAnchor),
            waiting.centerYAnchor.constraint(equalTo: placeholder.centerYAnchor),
            waiting.leadingAnchor.constraint(greaterThanOrEqualTo: placeholder.leadingAnchor, constant: 24),
            box.heightAnchor.constraint(greaterThanOrEqualToConstant: 120),
        ])
        divider.identifier = NSUserInterfaceItemIdentifier("mailbox.phone.divider")
        self.divider = divider
        render()
    }
    private weak var divider: NSView?

    // MARK: Following the account

    /// The page came into view: shows what is known and asks the service again.
    func refresh() {
        _ = view
        let account = source()
        if watched !== account {
            watched = account
            state = account.devices.state
            // The publisher tells before the change is in the model; the value it carries is the new one.
            watching = account.devices.$state.sink { [weak self] next in
                MainActor.assumeIsolated { self?.show(next) }
            }
        }
        account.show(.devices)
        render()
    }

    private func show(_ next: DeviceLinkState) {
        guard next != state else { return }
        state = next
        for (phone, outcome) in outcomes where outcome.follows {
            // The latest comes first.
            guard let transfer = next.transfers.first(where: { $0.device == phone }) else { continue }
            let isFine = [.waiting, .sent, .delivered].contains(transfer.state)
            outcomes[phone] = (DeviceLinkText.transfer(transfer, chinese: true), !isFine, true)
        }
        render()
    }

    // MARK: Showing

    private var phones: [LinkedDevice] { state.phones }
    private var selected: LinkedDevice? { phones.first { $0.id == selectedID } }

    /// The one line that says why nothing can be sent now, if nothing can.
    private func reason(for phone: LinkedDevice) -> String? {
        if !state.canSend { return DeviceLinkText.membersOnly(chinese: true) }
        if phone.status == .waiting { return DeviceLinkText.sending(.notConfirmed, chinese: true) }
        return nil
    }

    private static func kind(of phone: LinkedDevice) -> String {
        "\(DeviceLinkText.platform(phone.platform)) · \(DeviceLinkText.status(phone, chinese: true))"
    }
    private static func seen(_ phone: LinkedDevice) -> String {
        phone.lastSeen.map { "上次在线 \(MailboxUI.time($0))" } ?? ""
    }
    private static func line(for phone: LinkedDevice) -> String {
        [kind(of: phone), seen(phone)].filter { !$0.isEmpty }.joined(separator: " · ")
    }

    private func render() {
        guard isViewLoaded else { return }
        let phones = phones
        if selected == nil { selectedID = phones.first?.id }

        let waitsFor: (line: String, button: String, page: AccountPage)?
        if !state.isLoaded { waitsFor = ("", "", .account) }
        else if !state.isSignedIn { waitsFor = (DeviceLinkText.sending(.signedOut, chinese: true), "登录", .account) }
        else if phones.isEmpty { waitsFor = ("还没有配对的手机。", "配对手机", .devices) }
        else { waitsFor = nil }
        placeholder.isHidden = waitsFor == nil
        for part in [listColumn, detail, divider].compactMap({ $0 }) { part.isHidden = waitsFor != nil }
        if let waitsFor {
            placeholderLine.stringValue = waitsFor.line
            placeholderButton.title = waitsFor.button
            placeholderButton.isHidden = waitsFor.button.isEmpty
            placeholderPage = waitsFor.page
            listed = []
            return
        }

        if listed != phones.map(\.id) || renderedLines != phones.map(Self.line) || renderedSelection != selectedID {
            MailboxUI.clear(list)
            for phone in phones {
                let row = MailboxListButton(title: phone.name, subtitle: Self.kind(of: phone), metadata: Self.seen(phone),
                                            selected: phone.id == selectedID) { [weak self] in self?.select(phone.id) }
                row.identifier = NSUserInterfaceItemIdentifier("mailbox.phone.\(phone.id.text)")
                list.addArrangedSubview(row)
            }
            listed = phones.map(\.id)
            renderedLines = phones.map(Self.line)
            renderedSelection = selectedID
        }

        guard let phone = selected else { return }
        heading.stringValue = phone.name
        meta.stringValue = Self.line(for: phone)
        let reason = reason(for: phone)
        if let reason {
            feedback.stringValue = reason
            feedback.textColor = .secondaryLabelColor
        } else if let outcome = outcomes[phone.id] {
            feedback.stringValue = outcome.text
            feedback.textColor = outcome.isProblem ? .systemRed : .secondaryLabelColor
        } else {
            feedback.stringValue = ""
        }
        let hasText = editor.string.contains { !$0.isWhitespace }
        sendButton.isEnabled = reason == nil && hasText && !sending
        fromBuffer.isEnabled = !sending
        editor.isEditable = !sending
    }
    private var renderedLines: [String] = []
    private var renderedSelection: DeviceID?

    // MARK: Acting

    func select(_ id: DeviceID) {
        guard phones.contains(where: { $0.id == id }) else { return }
        selectedID = id
        render()
    }

    private func textChanged() {
        // A new text is not the one a complaint below still speaks of.
        if let id = selectedID, let outcome = outcomes[id], outcome.isProblem, !outcome.follows { outcomes[id] = nil }
        render()
    }

    private func takeBufferText() {
        guard let text = bufferText() else {
            guard let phone = selected else { return }
            outcomes[phone.id] = ("\(HostNames.buffer)里没有文字。", true, false)
            return render()
        }
        editor.string = text
        editor.needsDisplay = true
        if let id = selectedID, outcomes[id]?.follows != true { outcomes[id] = nil }
        render()
        view.window?.makeFirstResponder(editor)
    }

    private func send() {
        guard !sending, let phone = selected, reason(for: phone) == nil,
              let sender = PhoneSending(source()), sender.phones.contains(where: { $0.id == phone.id }) else { return }
        let text = editor.string
        guard text.contains(where: { !$0.isWhitespace }) else { return }
        sending = true
        outcomes[phone.id] = nil
        render()
        Task { [weak self] in
            let result = await sender.result(of: text, subject: "", to: phone)
            guard let self else { return }
            self.sending = false
            self.outcomes[phone.id] = (result.text, result.isProblem, !result.isProblem)
            // What went out is not sent a second time by another Return.
            if !result.isProblem, self.editor.string == text {
                self.editor.string = ""
                self.editor.needsDisplay = true
            }
            self.render()
        }
    }

    // MARK: For the smoke

    struct Snapshot: Equatable {
        var line = ""
        var button = ""
        var phones: [String] = []
        var details: [String] = []
        var chosen = ""
        var feedback = ""
        var canSend = false
    }

    var snapshotForSmoke: Snapshot {
        _ = view
        guard placeholder.isHidden else {
            return Snapshot(line: placeholderLine.stringValue, button: placeholderButton.isHidden ? "" : placeholderButton.title)
        }
        return Snapshot(phones: phones.map(\.name), details: phones.map(Self.line), chosen: selected?.name ?? "",
                        feedback: feedback.stringValue, canSend: sendButton.isEnabled)
    }

    func typeForSmoke(_ text: String) {
        _ = view
        editor.string = text
        textChanged()
    }
    var textForSmoke: String { editor.string }
    func pressSendForSmoke() { sendButton.performClick(nil) }
    func pressReturnForSmoke() { editor.submit?() }
    func pressFromBufferForSmoke() { fromBuffer.performClick(nil) }
    func pressPlaceholderForSmoke() { placeholderButton.performClick(nil) }
}

/// The frame of the text field.
private final class MailboxPhoneTextBox: NSView {
    override func draw(_ dirtyRect: NSRect) {
        let shape = NSBezierPath(roundedRect: bounds.insetBy(dx: 0.5, dy: 0.5), xRadius: 8, yRadius: 8)
        NSColor.textBackgroundColor.setFill()
        shape.fill()
        NSColor.separatorColor.setStroke()
        shape.stroke()
    }
    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        needsDisplay = true
    }
}
