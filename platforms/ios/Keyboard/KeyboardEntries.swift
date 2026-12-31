import UIKit
#if KEYBOARD_LAYOUT_TESTS
@testable import RIMES
#endif

/// Where the keyboard is: the four entries of the idle candidate row, in their order.
enum KeyboardEntry: String, CaseIterable {
    case keyboard, buffer, capsule, mailbox
    var title: String {
        switch self {
        case .keyboard: return L("键盘", "Keyboard")
        case .buffer: return L("缓冲区", "Buffer")
        case .capsule: return L("胶囊", "Capsule")
        case .mailbox: return L("信箱", "Mailbox")
        }
    }
    /// Shown before the name in every state.
    var symbol: String {
        switch self {
        case .keyboard: return "keyboard"
        case .buffer: return "square.stack.3d.up"
        case .capsule: return "capsule"
        case .mailbox: return "tray"
        }
    }
}

/// One entry drawn as a key: its icon, its name, and a dot for something new.
final class EntryCapButton: KeycapButton {
    private let dot = UIView()
    var showsDot = false { didSet { if oldValue != showsDot { dot.isHidden = !showsDot; setNeedsLayout() } } }
    override init(frame: CGRect) {
        super.init(frame: frame)
        titleLabel?.font = .systemFont(ofSize: 14, weight: .medium)
        titleLabel?.adjustsFontSizeToFitWidth = true; titleLabel?.minimumScaleFactor = 0.7
        setPreferredSymbolConfiguration(.init(pointSize: 11, weight: .medium), forImageIn: .normal)
        dot.backgroundColor = .systemRed; dot.isUserInteractionEnabled = false; dot.isHidden = true
        dot.layer.cornerRadius = 3; dot.accessibilityIdentifier = "keyboard.entry.dot"
        addSubview(dot)
    }
    required init?(coder: NSCoder) { fatalError() }
    private var glyphSize: CGSize { currentImage == nil ? .zero : (imageView?.intrinsicContentSize ?? .zero) }
    override func layoutSubviews() {
        super.layoutSubviews()
        let cap = KeycapStyle.capRect(in: bounds, pressed: isHighlighted)
        let glyph = glyphSize, spacing: CGFloat = glyph.width > 0 ? 3 : 0
        // A long name on a narrow phone takes the margins before it shrinks.
        let wanted = ceil(titleLabel?.intrinsicContentSize.width ?? 0)
        let room = max(0, cap.width - (wanted + spacing + glyph.width > cap.width - 12 ? 6 : 12) - spacing - glyph.width)
        let textWidth = min(room, wanted)
        let textHeight = ceil(titleLabel?.font.lineHeight ?? 0)
        let x = cap.midX - (textWidth + spacing + glyph.width) / 2
        imageView?.frame = CGRect(x: x, y: cap.midY - glyph.height / 2, width: glyph.width, height: glyph.height)
        titleLabel?.frame = CGRect(x: x + glyph.width + spacing, y: cap.midY - textHeight / 2, width: textWidth, height: textHeight)
        // The dot sits at the name's upper right.
        dot.frame = CGRect(x: min(cap.maxX - 7, x + glyph.width + spacing + textWidth + 1), y: cap.minY + 4, width: 6, height: 6)
    }
}

/// The Buffer's switch at the head of the idle row. The Buffer is a layer over whatever the selector beside
/// it shows, so this is drawn as a switch and not as one more key of that selector: a capsule, outlined
/// while the Buffer is off and filled with the accent while it is on.
final class BufferSwitchButton: UIControl {
    private let icon = UIImageView(), label = UILabel(), fill = CAShapeLayer()
    var isOn = false { didSet { if oldValue != isOn { apply() } } }
    /// The symbol of the Buffer's plug-in while it is on; nil shows the Buffer's own.
    var toolSymbol: String? { didSet { if oldValue != toolSymbol { apply() } } }
    var theme: StatusSkin = .rhino { didSet { if oldValue != theme { apply() } } }
    private(set) var symbol = ""
    override init(frame: CGRect) {
        super.init(frame: frame)
        label.font = .systemFont(ofSize: 14, weight: .medium); label.text = KeyboardEntry.buffer.title
        label.adjustsFontSizeToFitWidth = true; label.minimumScaleFactor = 0.7; label.isUserInteractionEnabled = false
        icon.contentMode = .center; icon.isUserInteractionEnabled = false
        fill.lineWidth = 1
        layer.addSublayer(fill); addSubview(icon); addSubview(label)
        isAccessibilityElement = true; accessibilityLabel = KeyboardEntry.buffer.title
        accessibilityIdentifier = "keyboard.entry.buffer"
        accessibilityHint = L("打开或关闭缓冲区；按住打开它的设置", "Turns the Buffer on or off. Hold for its settings.")
        apply()
    }
    required init?(coder: NSCoder) { fatalError() }
    override var isHighlighted: Bool { didSet { alpha = isHighlighted ? 0.6 : 1 } }
    var title: String? { label.text }
    var titleLabel: UILabel { label }
    var imageView: UIImageView { icon }
    /// The capsule itself, a little inside the row's height so it never reads as a key.
    var capsule: CGRect { bounds.insetBy(dx: 0.5, dy: 3) }
    /// The width that shows the icon and the whole name.
    var fittingWidth: CGFloat { ceil(label.intrinsicContentSize.width) + 16 + 3 + 20 }
    private func apply() {
        symbol = isOn ? toolSymbol ?? KeyboardEntry.buffer.symbol + ".fill" : KeyboardEntry.buffer.symbol
        icon.image = UIImage(systemName: symbol, withConfiguration: UIImage.SymbolConfiguration(pointSize: 11, weight: .medium))
        let palette = theme.palette, ink = isOn ? palette.accentInk : palette.ink
        fill.fillColor = (isOn ? palette.accent : .clear).resolvedColor(with: traitCollection).cgColor
        fill.strokeColor = (isOn ? palette.accent : palette.ink.withAlphaComponent(0.32)).resolvedColor(with: traitCollection).cgColor
        label.textColor = ink; icon.tintColor = ink
        accessibilityTraits = isOn ? [.button, .selected] : .button
        accessibilityValue = isOn ? L("开", "On") : L("关", "Off")
    }
    override func traitCollectionDidChange(_ previous: UITraitCollection?) { super.traitCollectionDidChange(previous); apply() }
    override func layoutSubviews() {
        super.layoutSubviews()
        let cap = capsule
        // A drawn outline: a layer's own border leaves a flat end where the corner is half the height.
        CATransaction.begin(); CATransaction.setDisableActions(true)
        fill.frame = bounds; fill.path = UIBezierPath(roundedRect: cap.insetBy(dx: 0.5, dy: 0.5), cornerRadius: (cap.height - 1) / 2).cgPath
        CATransaction.commit()
        let glyph = icon.intrinsicContentSize, spacing: CGFloat = 3
        let wanted = ceil(label.intrinsicContentSize.width)
        let textWidth = min(wanted, max(0, cap.width - 16 - spacing - glyph.width))
        let x = cap.midX - (glyph.width + spacing + textWidth) / 2, textHeight = ceil(label.font.lineHeight)
        icon.frame = CGRect(x: x, y: cap.midY - glyph.height / 2, width: glyph.width, height: glyph.height)
        label.frame = CGRect(x: x + glyph.width + spacing, y: cap.midY - textHeight / 2, width: textWidth, height: textHeight)
    }
}

/// The idle candidate row: the Buffer's switch, a divider, and the selector 键盘 · 胶囊 · 信箱. The switch
/// turns the Buffer's lines on and off above whatever the selector shows below; exactly one of the
/// selector's three is selected and shows in the accent.
final class KeyboardEntryBar: UIView {
    struct Tool: Equatable { var symbol: String, title: String }
    static let selector: [KeyboardEntry] = [.keyboard, .capsule, .mailbox]
    let bufferSwitch = BufferSwitchButton()
    private let divider = UIView()
    private(set) var caps: [(entry: KeyboardEntry, button: EntryCapButton)] = []
    var onSelect: ((KeyboardEntry) -> Void)?
    /// Holding 键盘 opens its settings, and holding the Buffer's switch the Buffer's.
    var onHold: ((KeyboardEntry) -> Void)?
    var onPress: (() -> Void)?
    /// What fills the lower area: never `.buffer`.
    var selected = KeyboardEntry.keyboard { didSet { if oldValue != selected { refresh() } } }
    var bufferOn = false { didSet { if oldValue != bufferOn { refresh() } } }
    /// Texts in 信箱 no list has shown yet.
    var unread = 0 { didSet { if oldValue != unread { refresh() } } }
    /// The Buffer's plug-in, shown on its switch while it is on; nil for the plain Buffer.
    var tool: Tool? { didSet { if oldValue != tool { refresh() } } }
    var theme: StatusSkin = .rhino { didSet { if oldValue != theme { caps.forEach { $0.button.theme = theme }; bufferSwitch.theme = theme } } }
    var legacyKey = false { didSet { if oldValue != legacyKey { caps.forEach { $0.button.legacyKey = legacyKey } } } }
    static let gap: CGFloat = 4, dividerGap: CGFloat = 11
    override init(frame: CGRect) {
        super.init(frame: frame)
        bufferSwitch.addAction(UIAction { [weak self] _ in self?.onPress?() }, for: .touchDown)
        bufferSwitch.addAction(UIAction { [weak self] _ in self?.onSelect?(.buffer) }, for: .touchUpInside)
        let hold = UILongPressGestureRecognizer(target: self, action: #selector(held(_:))); hold.minimumPressDuration = 0.45
        bufferSwitch.addGestureRecognizer(hold)
        divider.backgroundColor = .separator; divider.isUserInteractionEnabled = false
        divider.accessibilityIdentifier = "keyboard.entry.divider"
        addSubview(bufferSwitch); addSubview(divider)
        for entry in Self.selector {
            let button = EntryCapButton()
            button.accentCap = true
            button.setTitle(entry.title, for: .normal)
            button.accessibilityIdentifier = "keyboard.entry.\(entry.rawValue)"
            button.addAction(UIAction { [weak self] _ in self?.onPress?() }, for: .touchDown)
            button.addAction(UIAction { [weak self] _ in self?.onSelect?(entry) }, for: .touchUpInside)
            if entry == .keyboard {
                let hold = UILongPressGestureRecognizer(target: self, action: #selector(held(_:))); hold.minimumPressDuration = 0.45
                button.addGestureRecognizer(hold)
            }
            addSubview(button); caps.append((entry, button))
        }
        refresh()
    }
    required init?(coder: NSCoder) { fatalError() }
    /// A key of the selector.
    func button(_ entry: KeyboardEntry) -> EntryCapButton { caps.first { $0.entry == entry }!.button }
    /// The Buffer's switch or a key of the selector.
    func control(_ entry: KeyboardEntry) -> UIControl { entry == .buffer ? bufferSwitch : button(entry) }
    /// The row's last key sits in the container's rounded corner; the switch at its head is clear of the other.
    func setOuterCorner(right: KeycapStyle.OuterCorner?) { caps.last?.button.outerCorner = right }
    @objc private func held(_ recognizer: UILongPressGestureRecognizer) {
        guard recognizer.state == .began else { return }
        if recognizer.view === bufferSwitch { bufferSwitch.cancelTracking(with: nil); bufferSwitch.isHighlighted = false; onHold?(.buffer); return }
        guard let entry = caps.first(where: { $0.button === recognizer.view })?.entry else { return }
        onHold?(entry)
    }
    private func refresh() {
        bufferSwitch.isOn = bufferOn; bufferSwitch.toolSymbol = tool?.symbol
        // The switch's value says on or off; the plug-in in use follows it.
        if bufferOn, let tool { bufferSwitch.accessibilityValue = L("开，\(tool.title)", "On, \(tool.title)") }
        for (entry, button) in caps {
            let on = entry == selected
            button.isSelected = on
            button.accessibilityTraits = on ? [.button, .selected] : [.button]
            button.accessibilityLabel = entry.title; button.accessibilityValue = nil; button.accessibilityHint = nil
            var glyph = entry.symbol
            switch entry {
            case .keyboard:
                // The selected 键盘 opens its settings: the gear takes the icon's place and says so.
                if on { glyph = "gearshape.fill" }
                button.accessibilityHint = on ? L("再点一次打开键盘设置", "Tap again for keyboard settings") : L("按住打开键盘设置", "Hold for keyboard settings")
            case .buffer, .capsule: break
            case .mailbox:
                button.showsDot = unread > 0
                if unread > 0 { button.accessibilityLabel = L("信箱，\(unread) 条新的", "Mailbox, \(unread) new") }
            }
            button.setImage(UIImage(systemName: glyph), for: .normal)
        }
    }
    override func layoutSubviews() {
        super.layoutSubviews()
        let scale = max(1, traitCollection.displayScale)
        func snap(_ value: CGFloat) -> CGFloat { (value * scale).rounded() / scale }
        // The switch is as wide as its name needs, and gives way to the selector on a narrow phone.
        let switchWidth = snap(min(bufferSwitch.fittingWidth, bounds.width * 0.235))
        bufferSwitch.frame = CGRect(x: 0, y: 0, width: switchWidth, height: bounds.height)
        let hairline = 1 / scale
        divider.frame = CGRect(x: snap(switchWidth + Self.dividerGap / 2), y: 7, width: hairline, height: max(0, bounds.height - 14))
        let start = switchWidth + Self.dividerGap, count = CGFloat(caps.count)
        let width = max(0, (bounds.width - start - Self.gap * (count - 1)) / count)
        for (index, cap) in caps.enumerated() {
            let x = snap(start + CGFloat(index) * (width + Self.gap))
            let end = index == caps.count - 1 ? bounds.width : snap(start + CGFloat(index) * (width + Self.gap) + width)
            cap.button.frame = CGRect(x: x, y: 0, width: end - x, height: bounds.height)
        }
    }
}

/// What a text in 胶囊 or 信箱 does. A tap follows the Buffer's switch: into the Buffer while it is on,
/// straight into the app while it is off. Holding the text offers the other one, and deleting it.
enum TakenTextMenu {
    static func tapHint(bufferOn: Bool) -> String { bufferOn ? L("点按加入缓冲区", "Tap to add to Buffer") : L("点按直接上屏", "Tap to insert") }
    static func otherTitle(bufferOn: Bool) -> String { bufferOn ? L("直接上屏", "Insert") : L("加入缓冲区", "Add to Buffer") }
    static func otherSymbol(bufferOn: Bool) -> String { bufferOn ? "text.insert" : KeyboardEntry.buffer.symbol }
    static var deleteTitle: String { L("删除", "Delete") }
    static var editTitle: String { L("编辑", "Edit") }
    static var keepTitle: String { L("存进胶囊", "Keep in Capsule") }
    /// One more action of a list: its name, its symbol and what it does.
    typealias Extra = (title: String, symbol: String, run: () -> Void)
    static func menu(bufferOn: Bool, canDelete: Bool, extra: [Extra] = [], other: @escaping () -> Void, delete: @escaping () -> Void) -> UIMenu {
        var actions = [UIAction(title: otherTitle(bufferOn: bufferOn), image: UIImage(systemName: otherSymbol(bufferOn: bufferOn))) { _ in other() }]
        actions += extra.map { item in UIAction(title: item.title, image: UIImage(systemName: item.symbol)) { _ in item.run() } }
        if canDelete { actions.append(UIAction(title: deleteTitle, image: UIImage(systemName: "trash"), attributes: .destructive) { _ in delete() }) }
        return UIMenu(children: actions)
    }
    /// The same two for VoiceOver, which reaches them from the row.
    static func accessibilityActions(bufferOn: Bool, canDelete: Bool, extra: [Extra] = [], other: @escaping () -> Void, delete: @escaping () -> Void) -> [UIAccessibilityCustomAction] {
        var actions = [UIAccessibilityCustomAction(name: otherTitle(bufferOn: bufferOn)) { _ in other(); return true }]
        actions += extra.map { item in UIAccessibilityCustomAction(name: item.title) { _ in item.run(); return true } }
        if canDelete { actions.append(UIAccessibilityCustomAction(name: deleteTitle) { _ in delete(); return true }) }
        return actions
    }
}

/// One choice in a panel's left column.
struct RibbonItem: Equatable {
    var id: String
    var title: String
    var symbol: String
}

/// An icon in the ribbon. Its name is what VoiceOver reads.
final class RibbonButton: UIControl {
    let item: RibbonItem
    var selectedInk: UIColor? { didSet { apply() } }
    private let icon = UIImageView()
    init(_ item: RibbonItem) {
        self.item = item
        super.init(frame: .zero)
        layer.cornerRadius = 9; layer.cornerCurve = .continuous
        icon.image = UIImage(systemName: item.symbol, withConfiguration: UIImage.SymbolConfiguration(pointSize: 16, weight: .medium))
        icon.contentMode = .center; icon.isUserInteractionEnabled = false
        addSubview(icon)
        isAccessibilityElement = true; accessibilityLabel = item.title
        apply()
    }
    required init?(coder: NSCoder) { fatalError() }
    override var isSelected: Bool { didSet { if oldValue != isSelected { apply() } } }
    override var isHighlighted: Bool { didSet { alpha = isHighlighted ? 0.55 : isEnabled ? 1 : 0.35 } }
    override var isEnabled: Bool { didSet { if oldValue != isEnabled { alpha = isEnabled ? 1 : 0.35; apply() } } }
    override func tintColorDidChange() { super.tintColorDidChange(); apply() }
    private func apply() {
        let accent = tintColor ?? .systemBlue
        backgroundColor = isSelected ? accent : .clear
        icon.tintColor = isSelected ? selectedInk ?? KeyboardPalette.contrastingInk(on: accent) : .label
        var traits: UIAccessibilityTraits = isSelected ? [.button, .selected] : .button
        if !isEnabled { traits.insert(.notEnabled) }
        accessibilityTraits = traits
    }
    override func layoutSubviews() { super.layoutSubviews(); icon.frame = bounds }
}

/// The narrow left column of a panel, and of the Buffer's keys: what the right side shows or works with.
/// A host's own settings, where it has any, is a gear pinned at the foot of the column.
final class PanelRibbon: UIView, UIGestureRecognizerDelegate {
    static let width: CGFloat = 44
    var onSelect: ((String) -> Void)?
    /// Holding an item, where the column has a use for it; nil leaves the items without a hold.
    var onHold: ((String) -> Void)? { didSet { for button in buttons { button.accessibilityHint = onHold == nil ? nil : holdHint } } }
    var holdHint: String?
    var onSettings: (() -> Void)?
    var onPress: (() -> Void)?
    private let scroll = UIScrollView(), edge = UIView()
    private(set) var buttons: [RibbonButton] = []
    private(set) var settingsButton: RibbonButton?
    private var items: [RibbonItem] = [], settings: RibbonItem?
    private(set) var selected: String?
    var selectedInk: UIColor? { didSet { (buttons + [settingsButton].compactMap { $0 }).forEach { $0.selectedInk = selectedInk } } }
    private let identifier: String
    init(frame: CGRect = .zero, identifier: String = "keyboard.panel.ribbon") {
        self.identifier = identifier
        super.init(frame: frame)
        scroll.showsVerticalScrollIndicator = false; scroll.hideEdgeEffects()
        edge.backgroundColor = .separator; edge.isUserInteractionEnabled = false
        addSubview(scroll); addSubview(edge)
        accessibilityIdentifier = identifier
    }
    required init?(coder: NSCoder) { fatalError() }
    func show(_ items: [RibbonItem], selected: String?, settings: RibbonItem? = nil) {
        if items != self.items {
            self.items = items
            buttons.forEach { $0.removeFromSuperview() }
            buttons = items.map { item in
                let button = RibbonButton(item); button.selectedInk = selectedInk
                button.accessibilityIdentifier = "\(identifier).\(item.id)"
                let hold = UILongPressGestureRecognizer(target: self, action: #selector(held(_:))); hold.minimumPressDuration = 0.45; hold.delegate = self
                button.addGestureRecognizer(hold)
                button.accessibilityHint = onHold == nil ? nil : holdHint
                button.addAction(UIAction { [weak self] _ in self?.onPress?() }, for: .touchDown)
                button.addAction(UIAction { [weak self] _ in self?.onSelect?(item.id) }, for: .touchUpInside)
                scroll.addSubview(button); return button
            }
            setNeedsLayout()
        }
        if settings != self.settings {
            self.settings = settings
            settingsButton?.removeFromSuperview()
            settingsButton = settings.map { item in
                let button = RibbonButton(item); button.selectedInk = selectedInk
                button.accessibilityIdentifier = "\(identifier).settings"
                button.addAction(UIAction { [weak self] _ in self?.onPress?() }, for: .touchDown)
                button.addAction(UIAction { [weak self] _ in self?.onSettings?() }, for: .touchUpInside)
                addSubview(button); return button
            }
            setNeedsLayout()
        }
        self.selected = selected
        for button in buttons { button.isSelected = button.item.id == selected }
        setNeedsLayout()
    }
    /// Items that cannot be chosen now stay in their places, dimmed.
    func setEnabled(_ enabled: (String) -> Bool) {
        for button in buttons { let on = enabled(button.item.id); if button.isEnabled != on { button.isEnabled = on } }
    }
    /// Without a use for a hold, a long touch is still a tap when it lifts.
    override func gestureRecognizerShouldBegin(_ recognizer: UIGestureRecognizer) -> Bool {
        recognizer is UILongPressGestureRecognizer ? onHold != nil && (recognizer.view as? RibbonButton)?.isEnabled == true : super.gestureRecognizerShouldBegin(recognizer)
    }
    @objc private func held(_ recognizer: UILongPressGestureRecognizer) {
        guard recognizer.state == .began, let onHold, let button = recognizer.view as? RibbonButton, button.isEnabled else { return }
        // The finger is still down: lifting it must not also choose the item.
        button.cancelTracking(with: nil); button.isHighlighted = false
        onHold(button.item.id)
    }
    override func layoutSubviews() {
        super.layoutSubviews()
        // A narrower column (the Buffer's on a small phone) keeps a margin beside its icons.
        let side: CGFloat = min(36, max(24, bounds.width - 6)), x = (bounds.width - side) / 2
        // A short panel (landscape) squeezes the icons before it scrolls them.
        let roomy = bounds.height - (settingsButton == nil ? 0 : side + 8) >= CGFloat(buttons.count) * 32 + 4
        let gap: CGFloat = roomy ? 4 : 2
        let foot: CGFloat = settingsButton == nil ? 0 : side + 2 * gap
        settingsButton?.frame = CGRect(x: x, y: bounds.height - side - gap, width: side, height: side)
        scroll.frame = CGRect(x: 0, y: 0, width: bounds.width, height: max(0, bounds.height - foot))
        let count = CGFloat(buttons.count)
        let fitted = count == 0 ? side : (scroll.bounds.height - gap * (count + 1)) / count
        let height = min(side, max(24, fitted))
        var y = gap
        for button in buttons { button.frame = CGRect(x: x, y: y, width: side, height: height); y += height + gap }
        scroll.contentSize = CGSize(width: bounds.width, height: y)
        if let chosen = buttons.first(where: { $0.isSelected }) { scroll.scrollRectToVisible(chosen.frame.insetBy(dx: 0, dy: -gap), animated: false) }
        let hairline = 1 / max(1, traitCollection.displayScale)
        edge.frame = CGRect(x: bounds.width - hairline, y: 6, width: hairline, height: max(0, bounds.height - 12))
    }
}
