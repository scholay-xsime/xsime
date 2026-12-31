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

/// The idle candidate row: 键盘 · 缓冲区 · 胶囊 · 信箱. Exactly one is selected and shows in the accent.
final class KeyboardEntryBar: UIView {
    struct Tool: Equatable { var symbol: String, title: String }
    private(set) var caps: [(entry: KeyboardEntry, button: EntryCapButton)] = []
    var onSelect: ((KeyboardEntry) -> Void)?
    /// Holding 键盘 opens its settings.
    var onHold: ((KeyboardEntry) -> Void)?
    var onPress: (() -> Void)?
    var selected = KeyboardEntry.keyboard { didSet { if oldValue != selected { refresh() } } }
    /// Texts in 信箱 no list has shown yet.
    var unread = 0 { didSet { if oldValue != unread { refresh() } } }
    /// The Buffer's plug-in, shown on 缓冲区 while it is selected; nil for the plain Buffer.
    var tool: Tool? { didSet { if oldValue != tool { refresh() } } }
    var theme: StatusSkin = .rhino { didSet { if oldValue != theme { caps.forEach { $0.button.theme = theme } } } }
    var legacyKey = false { didSet { if oldValue != legacyKey { caps.forEach { $0.button.legacyKey = legacyKey } } } }
    static let gap: CGFloat = 4
    override init(frame: CGRect) {
        super.init(frame: frame)
        for entry in KeyboardEntry.allCases {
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
    func button(_ entry: KeyboardEntry) -> EntryCapButton { caps.first { $0.entry == entry }!.button }
    /// The row's end keys sit in the container's rounded corners.
    func setOuterCorners(left: KeycapStyle.OuterCorner?, right: KeycapStyle.OuterCorner?) {
        caps.first?.button.outerCorner = left; caps.last?.button.outerCorner = right
    }
    @objc private func held(_ recognizer: UILongPressGestureRecognizer) {
        guard recognizer.state == .began, let entry = caps.first(where: { $0.button === recognizer.view })?.entry else { return }
        onHold?(entry)
    }
    private func refresh() {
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
            case .buffer:
                if on, let tool { glyph = tool.symbol }
                button.accessibilityValue = on ? tool?.title : nil
            case .capsule: break
            case .mailbox:
                button.showsDot = unread > 0
                if unread > 0 { button.accessibilityLabel = L("信箱，\(unread) 条新的", "Mailbox, \(unread) new") }
            }
            button.setImage(UIImage(systemName: glyph), for: .normal)
        }
    }
    override func layoutSubviews() {
        super.layoutSubviews()
        let count = CGFloat(caps.count), width = max(0, (bounds.width - Self.gap * (count - 1)) / count)
        let scale = max(1, traitCollection.displayScale)
        for (index, cap) in caps.enumerated() {
            let x = (CGFloat(index) * (width + Self.gap) * scale).rounded() / scale
            let end = index == caps.count - 1 ? bounds.width : ((CGFloat(index) * (width + Self.gap) + width) * scale).rounded() / scale
            cap.button.frame = CGRect(x: x, y: 0, width: end - x, height: bounds.height)
        }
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
