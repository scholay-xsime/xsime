import AppKit
import Combine
import CoreImage
import RimesCore
import SwiftUI

/// Draws one of the account's pages in Settings. What it shows is `AccountPage.items`; the
/// views are made anew only when those change.
@MainActor
final class AccountSettingsPage: NSView {
    private static let width: CGFloat = 650

    private let page: AccountPage
    private let source: MacAccount
    private let column = NSStackView()
    private(set) var items: [AccountPageItem] = []
    /// How a question is put. A test answers it without anything on the screen.
    var present: (NSAlert, NSWindow) async -> NSApplication.ModalResponse = { await $0.beginSheetModal(for: $1) }
    /// What is being done.
    private var action: AccountAction?
    private var watching = Set<AnyCancellable>()
    /// Since when a button has been in view that must not be pressed by accident.
    private var shownSince: [AccountAction: Date] = [:]
    private var isShown = false
    private weak var countdown: NSTextField?
    private var codeExpires = Date.distantPast
    private var clock: Timer?

    init(_ page: AccountPage, source: MacAccount) {
        self.page = page
        self.source = source
        super.init(frame: .zero)
        identifier = NSUserInterfaceItemIdentifier("settings.account.\(page.rawValue)")
        column.orientation = .vertical
        column.alignment = .leading
        column.spacing = 8
        column.edgeInsets = NSEdgeInsets(top: 18, left: 24, bottom: 22, right: 24)
        column.translatesAutoresizingMaskIntoConstraints = false
        addSubview(column)
        NSLayoutConstraint.activate([
            column.leadingAnchor.constraint(equalTo: leadingAnchor), column.trailingAnchor.constraint(equalTo: trailingAnchor),
            column.topAnchor.constraint(equalTo: topAnchor), column.bottomAnchor.constraint(equalTo: bottomAnchor),
        ])
        // These say that something is about to change: look a moment later.
        source.objectWillChange.merge(with: source.account.objectWillChange, source.devices.objectWillChange).receive(on: DispatchQueue.main)
            .sink { [weak self] in self?.update() }.store(in: &watching)
        // Back from the system's settings, where a permission may have been given.
        NotificationCenter.default.publisher(for: NSWindow.didBecomeKeyNotification).filter { [weak self] in $0.object as? NSWindow === self?.window }
            .sink { [weak self] _ in self?.update() }.store(in: &watching)
        update()
        source.show(page)
    }

    required init?(coder: NSCoder) { nil }
    deinit { clock?.invalidate() }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        guard isShown != (window != nil) else { return }
        isShown.toggle()
        if isShown { source.appeared(page) } else { source.disappeared(page) }
    }

    private func update(always: Bool = false) {
        let next = page.items(source, during: action)
        guard always || next != items else { return }
        items = next
        let delayed = Set(next.flatMap(\.buttons).filter { $0.delay > 0 }.map(\.action))
        shownSince = shownSince.filter { delayed.contains($0.key) }
        for action in delayed where shownSince[action] == nil { shownSince[action] = Date() }
        clock?.invalidate()
        clock = nil
        column.arrangedSubviews.forEach { $0.removeFromSuperview() }
        for (index, item) in next.enumerated() {
            let view = view(for: item)
            column.addArrangedSubview(view)
            if index > 0, case .heading = item, let previous = column.arrangedSubviews.dropLast().last {
                column.setCustomSpacing(20, after: previous)
            }
        }
    }

    // MARK: Actions

    /// One at a time: every other control is off meanwhile. A switch goes back when the user said no.
    private func perform(_ action: AccountAction) {
        guard self.action == nil else { return }
        if action == .deleteAccount { return deleteAccount() }
        self.action = action
        update()
        Task {
            await source.perform(action) { [weak self] in await self?.ask($0) }
            finished()
        }
    }

    private func finished() {
        action = nil
        update(always: true)
    }

    private func ask(_ question: AccountQuestion) async -> String? {
        guard let window else { return nil }
        // Nothing left to decide: this says how it went, and the page behind it shows that already.
        if question.cancel == nil { finished() }
        let alert = NSAlert()
        alert.messageText = question.title
        alert.informativeText = question.text
        alert.addButton(withTitle: question.action)
        if let cancel = question.cancel { alert.addButton(withTitle: cancel).keyEquivalent = "\u{1b}" }
        var field: NSTextField?
        if let text = question.field {
            let input = NSTextField(string: text)
            input.placeholderString = question.placeholder
            input.frame = NSRect(x: 0, y: 0, width: 260, height: 24)
            alert.accessoryView = input
            alert.window.initialFirstResponder = input
            field = input
        }
        guard await present(alert, window) == .alertFirstButtonReturn else { return nil }
        return field?.stringValue ?? ""
    }

    private func deleteAccount() {
        guard let window, window.attachedSheet == nil else { return }
        let sheet = NSWindow(contentViewController: NSHostingController(rootView: EmptyView()))
        let isPresented = Binding(get: { sheet.sheetParent != nil }, set: { [weak window] in if !$0 { window?.endSheet(sheet) } })
        sheet.contentViewController = NSHostingController(
            rootView: ServiceAccountDeleteSheet(model: source.account, isPresented: isPresented))
        window.beginSheet(sheet)
    }

    // MARK: Views

    private func view(for item: AccountPageItem) -> NSView {
        switch item {
        case .heading(let title):
            let label = label(title, 12, .semibold, RimeUI.textSecondary)
            return label
        case .row(let row): return self.row(row)
        case .card(let title, let text, let isProblem, let buttons): return card(title: title, text: text, isProblem: isProblem, buttons: buttons)
        case .code(let code, let until): return self.code(code, until: until)
        }
    }

    private func label(_ text: String, _ size: CGFloat, _ weight: NSFont.Weight, _ color: NSColor) -> NSTextField {
        let label = NSTextField(labelWithString: text)
        label.font = .systemFont(ofSize: size, weight: weight)
        label.textColor = color
        return label
    }

    private func paragraph(_ text: String, _ color: NSColor, width: CGFloat) -> NSTextField {
        let label = NSTextField(wrappingLabelWithString: text)
        label.font = .systemFont(ofSize: 11)
        label.textColor = color
        label.isSelectable = false
        label.preferredMaxLayoutWidth = width
        label.widthAnchor.constraint(lessThanOrEqualToConstant: width).isActive = true
        return label
    }

    private func button(_ button: AccountButton) -> NSButton {
        let view = AccountControlButton(title: button.title, target: self, action: #selector(pressed(_:)))
        view.pageAction = button.action
        view.bezelStyle = .rounded
        view.isEnabled = button.isEnabled
        if button.isEnabled, let since = shownSince[button.action] {
            let left = button.delay - Date().timeIntervalSince(since)
            if left > 0 {
                view.isEnabled = false
                DispatchQueue.main.asyncAfter(deadline: .now() + left) { [weak view] in view?.isEnabled = true }
            }
        }
        view.setContentHuggingPriority(.required, for: .horizontal)
        view.setContentCompressionResistancePriority(.required, for: .horizontal)
        return view
    }

    /// Text that opens something to read. It changes nothing, so it is never off.
    private func link(_ button: AccountButton) -> NSButton {
        let view = AccountControlButton(title: button.title, target: self, action: #selector(pressed(_:)))
        view.pageAction = button.action
        view.isBordered = false
        view.attributedTitle = NSAttributedString(string: button.title, attributes: [
            .font: NSFont.systemFont(ofSize: 11), .foregroundColor: RimeUI.accentTextColor, .underlineStyle: NSUnderlineStyle.single.rawValue])
        view.setContentHuggingPriority(.required, for: .horizontal)
        view.setContentCompressionResistancePriority(.required, for: .horizontal)
        return view
    }

    @objc private func pressed(_ sender: NSControl) {
        if let action = (sender as? AccountControl)?.pageAction { perform(action) }
    }

    private func surface(_ view: NSView, fill: NSColor = RimeUI.surface2, border: NSColor = RimeUI.border) {
        view.wantsLayer = true
        view.layer?.backgroundColor = fill.cgColor
        view.layer?.borderColor = border.cgColor
        view.layer?.borderWidth = SettingsVisualStyle.hairline(backingScale: window?.backingScaleFactor)
        view.layer?.cornerRadius = SettingsVisualStyle.cardRadius
        view.layer?.cornerCurve = .continuous
        view.translatesAutoresizingMaskIntoConstraints = false
        view.widthAnchor.constraint(equalToConstant: Self.width).isActive = true
    }

    private func row(_ row: AccountRow) -> NSView {
        let title = label(row.title, 11, .semibold, RimeUI.textPrimary)
        title.lineBreakMode = .byTruncatingMiddle
        title.toolTip = row.detail.isEmpty ? nil : row.detail
        title.setContentCompressionResistancePriority(.defaultHigh, for: .horizontal)
        let gap = NSView()
        gap.setContentHuggingPriority(.defaultLow, for: .horizontal)
        var views: [NSView] = [SettingsIconTileView(symbolName: row.symbol, accessibilityDescription: row.title), title, gap]
        if !row.value.isEmpty {
            let value = paragraph(row.value, RimeUI.textSecondary, width: 420)
            value.alignment = .right
            value.toolTip = title.toolTip
            value.setContentHuggingPriority(.defaultHigh, for: .horizontal)
            views.append(value)
        }
        if let link = row.link { views.append(self.link(link)) }
        switch row.control {
        case .none: break
        case .button(let button): views.append(self.button(button))
        case .toggle(let isOn, let action, let isEnabled):
            let toggle = AccountControlSwitch(frame: .zero)
            toggle.pageAction = action
            toggle.state = isOn ? .on : .off
            toggle.isEnabled = isEnabled
            toggle.target = self
            toggle.action = #selector(pressed(_:))
            toggle.setAccessibilityLabel(row.title)
            views.append(toggle)
        }
        let stack = NSStackView(views: views)
        stack.orientation = .horizontal
        stack.alignment = .centerY
        stack.spacing = 10
        stack.edgeInsets = NSEdgeInsets(top: 8, left: 11, bottom: 8, right: 10)
        surface(stack)
        stack.heightAnchor.constraint(greaterThanOrEqualToConstant: 46).isActive = true
        return stack
    }

    private func card(title: String, text: String, isProblem: Bool, buttons: [AccountButton]) -> NSView {
        var views: [NSView] = []
        if !title.isEmpty { views.append(label(title, 12, .semibold, isProblem ? RimeUI.warningTextColor : RimeUI.textPrimary)) }
        if !text.isEmpty { views.append(paragraph(text, isProblem ? RimeUI.warningTextColor : RimeUI.textSecondary, width: Self.width - 28)) }
        if !buttons.isEmpty {
            let actions = NSStackView(views: buttons.map(button))
            actions.spacing = 8
            views.append(actions)
        }
        return card(views, isProblem: isProblem)
    }

    private func card(_ views: [NSView], isProblem: Bool = false) -> NSView {
        let stack = NSStackView(views: views)
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 10
        stack.edgeInsets = NSEdgeInsets(top: 12, left: 14, bottom: 12, right: 14)
        if isProblem {
            surface(stack, fill: RimeUI.warningSurfaceColor, border: RimeUI.warningBorderColor)
        } else {
            surface(stack)
        }
        return stack
    }

    // MARK: The code

    private func code(_ code: String, until: Date) -> NSView {
        let image = NSImageView()
        image.image = Self.picture(of: code)
        image.imageScaling = .scaleNone
        image.setAccessibilityLabel("配对二维码")
        let time = label("", 11, .regular, RimeUI.textMuted)
        countdown = time
        codeExpires = until
        tick()
        let timer = Timer(timeInterval: 1, repeats: true) { [weak self] _ in MainActor.assumeIsolated { self?.tick() } }
        RunLoop.main.add(timer, forMode: .common)
        clock = timer
        let actions = NSStackView(views: [button(AccountButton(title: "取消", action: .closePairing)), time])
        actions.spacing = 12
        let words = NSStackView(views: [label("用手机扫描", 12, .semibold, RimeUI.textPrimary),
                                        paragraph(DeviceLinkText.pairingSteps(chinese: true), RimeUI.textSecondary, width: 380), actions])
        words.orientation = .vertical
        words.alignment = .leading
        words.spacing = 10
        let row = NSStackView(views: [image, words])
        row.alignment = .top
        row.spacing = 16
        return card([row])
    }

    private func tick() {
        let left = max(0, Int(codeExpires.timeIntervalSinceNow.rounded(.up)))
        countdown?.stringValue = String(format: "还有 %d:%02d", left / 60, left % 60)
    }

    /// Black on white with a wide edge, whatever the theme: a phone has to read it.
    static func picture(of code: String, side: CGFloat = 200) -> NSImage? {
        guard let filter = CIFilter(name: "CIQRCodeGenerator") else { return nil }
        filter.setValue(Data(code.utf8), forKey: "inputMessage")
        filter.setValue("M", forKey: "inputCorrectionLevel")
        guard let output = filter.outputImage, let modules = CIContext().createCGImage(output, from: output.extent) else { return nil }
        // Four modules of white all round: the generator leaves one.
        let count = CGFloat(modules.width) + 6, unit = (side / count).rounded(.down)
        guard unit >= 1 else { return nil }
        let drawn = unit * CGFloat(modules.width), edge = (unit * count - drawn) / 2
        return NSImage(size: NSSize(width: unit * count, height: unit * count), flipped: false) { rect in
            NSColor.white.setFill()
            rect.fill()
            guard let context = NSGraphicsContext.current?.cgContext else { return false }
            context.interpolationQuality = .none
            context.draw(modules, in: CGRect(x: edge, y: edge, width: drawn, height: drawn))
            return true
        }
    }
}

@MainActor
private protocol AccountControl: NSControl { var pageAction: AccountAction? { get } }
private final class AccountControlButton: RimePointingHandButton, AccountControl { var pageAction: AccountAction? }
private final class AccountControlSwitch: RimeFixedAccentSwitch, AccountControl { var pageAction: AccountAction? }
