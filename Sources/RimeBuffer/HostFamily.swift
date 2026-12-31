import Cocoa

/// One vocabulary for the four hosts and their pages, as on the phones:
/// the top chooses where to go, the left column chooses what to use, the
/// right is the content.
enum HostNames {
    static let buffer = "缓冲区"
    static let capsule = "胶囊"
    static let mailbox = "信箱"
    static let settings = "设置"
    static let builtInExtensions = "内置扩展"
    static let official = "XSIME 官方"
    static let clipboard = "剪贴板"

    /// The clipboard page keeps its stored module identity and only shows the
    /// phone's name.
    static func title(for module: CapsuleModuleID) -> String {
        module == .temporary ? clipboard : module.title
    }
}

enum HostDestination: String, CaseIterable {
    case buffer, capsule, mailbox, settings

    var title: String {
        switch self {
        case .buffer: return HostNames.buffer
        case .capsule: return HostNames.capsule
        case .mailbox: return HostNames.mailbox
        case .settings: return HostNames.settings
        }
    }

    /// Opens the host and never closes one: the hotkeys remain the toggles.
    /// Each case takes the route its hotkey or input-menu command takes.
    func open() {
        dispatchPrecondition(condition: .onQueue(.main))
        switch self {
        case .buffer:
            let buffer = BufferWindowController.shared
            guard !buffer.isVisible else { return }
            RimeInputSourceSelection.open("Buffer", awaitsFocus: true) {
                buffer.openAndResume()
            }
        case .capsule:
            CapsuleWindowController.shared.show()
        case .mailbox:
            RimeInputSourceSelection.open("Mailbox", awaitsFocus: false) {
                MailboxWindowController.shared.show()
            }
        case .settings:
            RimeInputSourceSelection.open("Settings", awaitsFocus: false) {
                _ = SettingsWindowController.shared.show()
            }
        }
        IMELog.write("host switcher opened \(rawValue)")
    }
}

/// Colours stay each host's own; geometry and states are shared.
struct HostFamilyPalette {
    var accent: NSColor
    var onAccent: NSColor
    var text: NSColor
    var hover: NSColor

    static var theme: HostFamilyPalette {
        // White on the accent, as the phones draw the chosen page.
        HostFamilyPalette(accent: RimeUI.accentGreen,
                          onAccent: .white,
                          text: RimeUI.textSecondary,
                          hover: RimeUI.surface3)
    }

    /// Mailbox keeps its own quieter palette.
    static var mailbox: HostFamilyPalette {
        HostFamilyPalette(accent: MailboxUI.accent, onAccent: .textBackgroundColor,
                          text: .secondaryLabelColor, hover: MailboxUI.selection)
    }
}

enum HostRailMetrics {
    static let width: CGFloat = 64
    static let itemWidth: CGFloat = 48
    static let itemHeight: CGFloat = 56
    static let iconSize: CGFloat = 18
    static let labelSize: CGFloat = 11
    static let spacing: CGFloat = 6
    static let cornerRadius: CGFloat = 8
    static let footerSize: CGFloat = 28
}

/// How tall the rail's tiles are. Settings has the most pages and uses the
/// compact tiles so that all of them show at its usual window size.
enum HostRailDensity {
    case regular, compact

    var itemHeight: CGFloat { self == .regular ? HostRailMetrics.itemHeight : 42 }
    var spacing: CGFloat { self == .regular ? HostRailMetrics.spacing : 4 }
    var iconSize: CGFloat { self == .regular ? HostRailMetrics.iconSize : 16 }
    var inset: CGFloat { self == .regular ? 8 : 6 }
    fileprivate var iconBottom: CGFloat { self == .regular ? 29 : 21 }
    fileprivate var labelBottom: CGFloat { self == .regular ? 7 : 3 }
    fileprivate var captionGaps: (line: CGFloat, label: CGFloat) { self == .regular ? (6, 10) : (4, 6) }
}

struct HostRailItem: Equatable {
    let id: String
    let title: String
    let symbolName: String
}

enum HostRailEntry: Equatable {
    case item(HostRailItem)
    case caption(String)
}

private func hostFamilyDrawSymbol(_ image: NSImage, in rect: NSRect, color: NSColor) {
    let symbol = image.withSymbolConfiguration(.init(paletteColors: [color])) ?? image
    let scale = min(rect.width / max(1, symbol.size.width), rect.height / max(1, symbol.size.height))
    let size = NSSize(width: symbol.size.width * scale, height: symbol.size.height * scale)
    symbol.draw(in: NSRect(x: rect.midX - size.width / 2, y: rect.midY - size.height / 2,
                           width: size.width, height: size.height))
}

/// Icon and label sit in fixed slots, so a badge or a longer name never moves
/// either. The chosen tile is filled with the accent.
final class HostRailButton: RimePointingHandButton {
    let item: HostRailItem
    var isChosen = false { didSet { if oldValue != isChosen { needsDisplay = true } } }
    var badgeCount = 0 { didSet { if oldValue != badgeCount { needsDisplay = true } } }
    private var hovered = false { didSet { if oldValue != hovered { needsDisplay = true } } }
    private let palette: () -> HostFamilyPalette
    private let handler: (String) -> Void
    private let density: HostRailDensity

    override var isFlipped: Bool { false }
    override var alignmentRectInsets: NSEdgeInsets { NSEdgeInsetsZero }

    init(_ item: HostRailItem, density: HostRailDensity = .regular,
         palette: @escaping () -> HostFamilyPalette, action: @escaping (String) -> Void) {
        self.item = item
        self.density = density
        self.palette = palette
        handler = action
        super.init(frame: .zero)
        title = item.title
        image = NSImage(systemSymbolName: item.symbolName, accessibilityDescription: nil)
        isBordered = false
        target = self
        self.action = #selector(invoke)
        toolTip = item.title
        identifier = NSUserInterfaceItemIdentifier("host-rail.\(item.id)")
        translatesAutoresizingMaskIntoConstraints = false
        widthAnchor.constraint(equalToConstant: HostRailMetrics.itemWidth).isActive = true
        heightAnchor.constraint(equalToConstant: density.itemHeight).isActive = true
        setAccessibilityLabel(item.title)
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) unavailable") }

    @objc private func invoke() { handler(item.id) }

    override func mouseEntered(with event: NSEvent) {
        super.mouseEntered(with: event)
        hovered = true
    }
    override func mouseExited(with event: NSEvent) {
        hovered = false
        super.mouseExited(with: event)
    }
    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        needsDisplay = true
    }

    /// Where the icon and the label are drawn, for layout checks.
    var iconRect: NSRect {
        NSRect(x: (bounds.width - density.iconSize) / 2, y: density.iconBottom,
               width: density.iconSize, height: density.iconSize)
    }
    var labelRect: NSRect { NSRect(x: 2, y: density.labelBottom, width: bounds.width - 4, height: 16) }

    override func draw(_ dirtyRect: NSRect) {
        let colors = palette()
        let shape = NSBezierPath(roundedRect: bounds, xRadius: HostRailMetrics.cornerRadius,
                                 yRadius: HostRailMetrics.cornerRadius)
        if isChosen {
            colors.accent.setFill(); shape.fill()
        } else if hovered || cell?.isHighlighted == true {
            colors.hover.setFill(); shape.fill()
        }
        let color = isChosen ? colors.onAccent : colors.text
        if let image { hostFamilyDrawSymbol(image, in: iconRect, color: color) }
        let paragraph = NSMutableParagraphStyle()
        paragraph.alignment = .center
        paragraph.lineBreakMode = .byTruncatingTail
        (title as NSString).draw(in: labelRect, withAttributes: [
            .font: NSFont.systemFont(ofSize: HostRailMetrics.labelSize,
                                     weight: isChosen ? .semibold : .regular),
            .foregroundColor: color, .paragraphStyle: paragraph,
        ])
        if badgeCount > 0 {
            // On the chosen tile the badge swaps the two colours to stay visible.
            (isChosen ? colors.onAccent : colors.accent).setFill()
            let badge = NSRect(x: 30, y: density.iconBottom + 8, width: 16, height: 14)
            NSBezierPath(roundedRect: badge, xRadius: 7, yRadius: 7).fill()
            ((badgeCount > 9 ? "9+" : String(badgeCount)) as NSString).draw(
                in: badge.offsetBy(dx: 0, dy: -1),
                withAttributes: [.font: NSFont.systemFont(ofSize: 9, weight: .semibold),
                                 .foregroundColor: isChosen ? colors.accent : colors.onAccent,
                                 .paragraphStyle: paragraph])
        }
    }

    override var focusRingMaskBounds: NSRect { bounds }
    override func drawFocusRingMask() {
        NSBezierPath(roundedRect: bounds, xRadius: HostRailMetrics.cornerRadius,
                     yRadius: HostRailMetrics.cornerRadius).fill()
    }
}

private final class HostRailFooterButton: RimePointingHandButton {
    private var hovered = false { didSet { needsDisplay = true } }
    private let palette: () -> HostFamilyPalette
    private let handler: () -> Void
    init(symbolName: String, title: String, palette: @escaping () -> HostFamilyPalette,
         action: @escaping () -> Void) {
        self.palette = palette
        handler = action
        super.init(frame: .zero)
        self.title = ""
        image = NSImage(systemSymbolName: symbolName, accessibilityDescription: title)
        isBordered = false
        target = self
        self.action = #selector(invoke)
        toolTip = title
        identifier = NSUserInterfaceItemIdentifier("host-rail.footer")
        translatesAutoresizingMaskIntoConstraints = false
        widthAnchor.constraint(equalToConstant: HostRailMetrics.footerSize).isActive = true
        heightAnchor.constraint(equalToConstant: HostRailMetrics.footerSize).isActive = true
        setAccessibilityLabel(title)
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) unavailable") }
    @objc private func invoke() { handler() }
    override func mouseEntered(with event: NSEvent) { super.mouseEntered(with: event); hovered = true }
    override func mouseExited(with event: NSEvent) { hovered = false; super.mouseExited(with: event) }
    override func draw(_ dirtyRect: NSRect) {
        let colors = palette()
        if hovered || cell?.isHighlighted == true {
            colors.hover.setFill()
            NSBezierPath(roundedRect: bounds, xRadius: 6, yRadius: 6).fill()
        }
        if let image {
            hostFamilyDrawSymbol(image, in: bounds.insetBy(dx: 6, dy: 6), color: colors.text)
        }
    }
    override var focusRingMaskBounds: NSRect { bounds }
    override func drawFocusRingMask() { NSBezierPath(roundedRect: bounds, xRadius: 6, yRadius: 6).fill() }
}

private final class HostRailDocumentView: NSView {
    override var isFlipped: Bool { true }
}

/// The left column of every host window: what to use. The host supplies the
/// entries and its colours and draws its own background behind the rail.
final class HostRailView: NSView {
    var onSelect: ((String) -> Void)?
    private(set) var entries: [HostRailEntry] = []
    private(set) var buttons: [String: HostRailButton] = [:]
    var selectedID: String? { didSet { applySelection() } }

    let density: HostRailDensity
    private let palette: () -> HostFamilyPalette
    private let scroll = NSScrollView()
    private let document = HostRailDocumentView()
    private let stack = NSStackView()
    private let footerHost = NSView()
    private var footerHeight: NSLayoutConstraint!
    private var needsReveal = false
    private var revealedHeight: CGFloat = 0

    init(density: HostRailDensity = .regular, palette: @escaping () -> HostFamilyPalette = { .theme }) {
        self.density = density
        self.palette = palette
        super.init(frame: .zero)
        identifier = NSUserInterfaceItemIdentifier("host-rail")
        translatesAutoresizingMaskIntoConstraints = false
        widthAnchor.constraint(equalToConstant: HostRailMetrics.width).isActive = true

        stack.orientation = .vertical
        stack.alignment = .centerX
        stack.spacing = density.spacing
        stack.edgeInsets = NSEdgeInsets(top: density.inset, left: 0, bottom: density.inset, right: 0)
        stack.translatesAutoresizingMaskIntoConstraints = false
        document.translatesAutoresizingMaskIntoConstraints = false
        document.addSubview(stack)
        scroll.drawsBackground = false
        scroll.borderType = .noBorder
        scroll.hasVerticalScroller = false
        scroll.hasHorizontalScroller = false
        scroll.horizontalScrollElasticity = .none
        scroll.verticalScrollElasticity = .allowed
        scroll.documentView = document
        scroll.translatesAutoresizingMaskIntoConstraints = false
        footerHost.translatesAutoresizingMaskIntoConstraints = false
        addSubview(scroll)
        addSubview(footerHost)
        footerHeight = footerHost.heightAnchor.constraint(equalToConstant: 0)
        NSLayoutConstraint.activate([
            scroll.leadingAnchor.constraint(equalTo: leadingAnchor),
            scroll.trailingAnchor.constraint(equalTo: trailingAnchor),
            scroll.topAnchor.constraint(equalTo: topAnchor),
            scroll.bottomAnchor.constraint(equalTo: footerHost.topAnchor),
            footerHost.leadingAnchor.constraint(equalTo: leadingAnchor),
            footerHost.trailingAnchor.constraint(equalTo: trailingAnchor),
            footerHost.bottomAnchor.constraint(equalTo: bottomAnchor),
            footerHeight,
            document.leadingAnchor.constraint(equalTo: scroll.contentView.leadingAnchor),
            document.trailingAnchor.constraint(equalTo: scroll.contentView.trailingAnchor),
            document.topAnchor.constraint(equalTo: scroll.contentView.topAnchor),
            stack.leadingAnchor.constraint(equalTo: document.leadingAnchor),
            stack.trailingAnchor.constraint(equalTo: document.trailingAnchor),
            stack.topAnchor.constraint(equalTo: document.topAnchor),
            stack.bottomAnchor.constraint(equalTo: document.bottomAnchor),
        ])
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) unavailable") }

    func setEntries(_ next: [HostRailEntry]) {
        entries = next
        stack.arrangedSubviews.forEach { stack.removeArrangedSubview($0); $0.removeFromSuperview() }
        buttons.removeAll()
        for entry in next {
            switch entry {
            case let .item(item):
                let button = HostRailButton(item, density: density, palette: palette) { [weak self] id in
                    self?.onSelect?(id)
                }
                stack.addArrangedSubview(button)
                buttons[item.id] = button
            case let .caption(text):
                stack.addArrangedSubview(caption(text))
            }
        }
        applySelection()
    }

    /// One action under the pages, such as managing the host's plug-ins.
    func setFooter(symbolName: String, title: String, action: @escaping () -> Void) {
        footerHost.subviews.forEach { $0.removeFromSuperview() }
        let button = HostRailFooterButton(symbolName: symbolName, title: title,
                                          palette: palette, action: action)
        footerHost.addSubview(button)
        footerHeight.constant = HostRailMetrics.footerSize + 16
        NSLayoutConstraint.activate([
            button.centerXAnchor.constraint(equalTo: footerHost.centerXAnchor),
            button.centerYAnchor.constraint(equalTo: footerHost.centerYAnchor),
        ])
    }

    func setBadge(_ count: Int, for id: String, accessibilityLabel: String) {
        guard let button = buttons[id] else { return }
        button.badgeCount = count
        button.setAccessibilityLabel(accessibilityLabel)
    }

    func refreshAppearance() {
        func invalidate(_ view: NSView) { view.needsDisplay = true; view.subviews.forEach(invalidate) }
        invalidate(self)
        for case let label as NSTextField in stack.arrangedSubviews.flatMap(\.subviews) {
            label.textColor = palette().text
        }
    }

    /// Scrolls the chosen tile into view once the rail has its size; before
    /// that there is nothing to scroll within.
    func revealSelection() {
        needsReveal = true
        needsLayout = true
    }

    /// Whether every tile shows without scrolling, for layout checks.
    var showsEveryTile: Bool {
        layoutSubtreeIfNeeded()
        return document.frame.height <= scroll.contentView.bounds.height + 0.5
    }

    /// Whether the chosen tile is wholly in view, for layout checks.
    var showsSelection: Bool {
        layoutSubtreeIfNeeded()
        guard let selectedID, let button = buttons[selectedID] else { return false }
        return scroll.contentView.bounds.insetBy(dx: 0, dy: -0.5).contains(button.convert(button.bounds, to: document))
    }

    override func layout() {
        super.layout()
        // A window made smaller must not leave the chosen tile out of view.
        let height = scroll.contentView.bounds.height
        if abs(height - revealedHeight) > 0.5 { needsReveal = true }
        revealedHeight = height
        guard needsReveal, scroll.contentView.bounds.height > 1,
              let selectedID, let button = buttons[selectedID] else { return }
        needsReveal = false
        document.layoutSubtreeIfNeeded()
        let clip = scroll.contentView
        let wanted = button.convert(button.bounds, to: document).insetBy(dx: 0, dy: -8)
        var top = clip.bounds.minY
        if wanted.minY < top {
            top = wanted.minY
        } else if wanted.maxY > top + clip.bounds.height {
            top = wanted.maxY - clip.bounds.height
        }
        top = max(0, min(top, document.frame.height - clip.bounds.height))
        guard abs(top - clip.bounds.minY) > 0.5 else { return }
        clip.scroll(to: NSPoint(x: 0, y: top))
        scroll.reflectScrolledClipView(clip)
    }

    private func applySelection() {
        for (id, button) in buttons { button.isChosen = id == selectedID }
    }

    private func caption(_ text: String) -> NSView {
        let label = NSTextField(labelWithString: text)
        label.font = .systemFont(ofSize: 10, weight: .semibold)
        label.textColor = palette().text
        label.alignment = .center
        label.lineBreakMode = .byTruncatingTail
        label.translatesAutoresizingMaskIntoConstraints = false
        let line = NSBox()
        line.boxType = .separator
        line.translatesAutoresizingMaskIntoConstraints = false
        let host = NSView()
        host.identifier = NSUserInterfaceItemIdentifier("host-rail.caption")
        host.translatesAutoresizingMaskIntoConstraints = false
        host.addSubview(line)
        host.addSubview(label)
        NSLayoutConstraint.activate([
            host.widthAnchor.constraint(equalToConstant: HostRailMetrics.width),
            line.leadingAnchor.constraint(equalTo: host.leadingAnchor, constant: 12),
            line.trailingAnchor.constraint(equalTo: host.trailingAnchor, constant: -12),
            line.topAnchor.constraint(equalTo: host.topAnchor, constant: density.captionGaps.line),
            label.leadingAnchor.constraint(equalTo: host.leadingAnchor, constant: 2),
            label.trailingAnchor.constraint(equalTo: host.trailingAnchor, constant: -2),
            label.topAnchor.constraint(equalTo: line.bottomAnchor, constant: density.captionGaps.label),
            label.bottomAnchor.constraint(equalTo: host.bottomAnchor, constant: -2),
        ])
        return host
    }
}

private final class HostSwitcherButton: RimePointingHandButton {
    let destination: HostDestination
    var isCurrent = false { didSet { needsDisplay = true } }
    private var hovered = false { didSet { needsDisplay = true } }
    private let palette: () -> HostFamilyPalette
    private let handler: (HostDestination) -> Void
    private static let font = NSFont.systemFont(ofSize: 12, weight: .medium)

    init(_ destination: HostDestination, palette: @escaping () -> HostFamilyPalette,
         action: @escaping (HostDestination) -> Void) {
        self.destination = destination
        self.palette = palette
        handler = action
        super.init(frame: .zero)
        title = destination.title
        isBordered = false
        target = self
        self.action = #selector(invoke)
        identifier = NSUserInterfaceItemIdentifier("host-switcher.\(destination.rawValue)")
        translatesAutoresizingMaskIntoConstraints = false
        let width = ceil((title as NSString).size(withAttributes: [.font: Self.font]).width) + 20
        widthAnchor.constraint(equalToConstant: width).isActive = true
        heightAnchor.constraint(equalToConstant: HostSwitcherView.height).isActive = true
        setAccessibilityLabel(destination.title)
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) unavailable") }
    @objc private func invoke() { handler(destination) }
    // A drag that starts on a name still moves the window only from the bar.
    override var mouseDownCanMoveWindow: Bool { false }
    override func mouseEntered(with event: NSEvent) { super.mouseEntered(with: event); hovered = true }
    override func mouseExited(with event: NSEvent) { hovered = false; super.mouseExited(with: event) }
    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        needsDisplay = true
    }
    override func draw(_ dirtyRect: NSRect) {
        let colors = palette()
        let shape = NSBezierPath(roundedRect: bounds, xRadius: 6, yRadius: 6)
        if isCurrent {
            colors.accent.setFill(); shape.fill()
        } else if hovered || cell?.isHighlighted == true {
            colors.hover.setFill(); shape.fill()
        }
        let attributes: [NSAttributedString.Key: Any] = [
            .font: Self.font, .foregroundColor: isCurrent ? colors.onAccent : colors.text,
        ]
        let size = (title as NSString).size(withAttributes: attributes)
        (title as NSString).draw(at: NSPoint(x: (bounds.width - size.width) / 2,
                                             y: (bounds.height - size.height) / 2 + (isFlipped ? -0.5 : 0.5)),
                                 withAttributes: attributes)
    }
    override var focusRingMaskBounds: NSRect { bounds }
    override func drawFocusRingMask() { NSBezierPath(roundedRect: bounds, xRadius: 6, yRadius: 6).fill() }
}

/// The four destinations, in the place of the window title. The window's own
/// host is filled and does nothing when pressed.
final class HostSwitcherView: NSView {
    static let height: CGFloat = 22
    /// Clear of the traffic lights in a window that shows them.
    static let leadingAfterWindowButtons: CGFloat = 78

    let current: HostDestination
    /// Asked before leaving; a host with unsaved work may refuse.
    var open: (HostDestination) -> Void = { $0.open() }
    private let stack = NSStackView()

    init(current: HostDestination, palette: @escaping () -> HostFamilyPalette = { .theme }) {
        self.current = current
        super.init(frame: .zero)
        identifier = NSUserInterfaceItemIdentifier("host-switcher")
        translatesAutoresizingMaskIntoConstraints = false
        setAccessibilityRole(.group)
        setAccessibilityLabel(ProductBrand.name)
        stack.orientation = .horizontal
        stack.alignment = .centerY
        stack.spacing = 2
        stack.translatesAutoresizingMaskIntoConstraints = false
        for destination in HostDestination.allCases {
            let button = HostSwitcherButton(destination, palette: palette) { [weak self] chosen in
                guard let self, chosen != self.current else { return }
                self.open(chosen)
            }
            button.isCurrent = destination == current
            stack.addArrangedSubview(button)
        }
        addSubview(stack)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: leadingAnchor),
            stack.trailingAnchor.constraint(equalTo: trailingAnchor),
            stack.topAnchor.constraint(equalTo: topAnchor),
            stack.bottomAnchor.constraint(equalTo: bottomAnchor),
            heightAnchor.constraint(equalToConstant: Self.height),
        ])
        setContentHuggingPriority(.required, for: .horizontal)
        setContentCompressionResistancePriority(.required, for: .horizontal)
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) unavailable") }

    func refreshAppearance() { stack.arrangedSubviews.forEach { $0.needsDisplay = true } }

    /// Puts the switcher where the window's title was: after the traffic
    /// lights, in the title bar. The title itself stays for the Window menu,
    /// Mission Control and assistive technologies.
    @discardableResult
    static func install(in window: NSWindow, current: HostDestination,
                        palette: @escaping () -> HostFamilyPalette = { .theme }) -> HostSwitcherView {
        window.titleVisibility = .hidden
        let switcher = HostSwitcherView(current: current, palette: palette)
        let width = switcher.fittingSize.width + 12
        let host = NSView(frame: NSRect(x: 0, y: 0, width: width, height: 28))
        host.addSubview(switcher)
        NSLayoutConstraint.activate([
            switcher.leadingAnchor.constraint(equalTo: host.leadingAnchor, constant: 6),
            switcher.centerYAnchor.constraint(equalTo: host.centerYAnchor),
        ])
        let accessory = NSTitlebarAccessoryViewController()
        accessory.view = host
        accessory.layoutAttribute = .leading
        window.addTitlebarAccessoryViewController(accessory)
        return switcher
    }

    var destinationTitles: [String] {
        stack.arrangedSubviews.compactMap { ($0 as? NSButton)?.title }
    }
}

/// A choice that narrows the list beside the rail. The chosen one is filled
/// like the chosen rail tile.
final class HostFilterChip: RimePointingHandButton {
    static let height: CGFloat = 22
    private static let font = NSFont.systemFont(ofSize: 11, weight: .medium)
    var isChosen = false { didSet { needsDisplay = true } }
    private var hovered = false { didSet { needsDisplay = true } }
    private let palette: () -> HostFamilyPalette

    init(title: String, target: AnyObject?, action: Selector?,
         palette: @escaping () -> HostFamilyPalette = { .theme }) {
        self.palette = palette
        super.init(frame: .zero)
        self.title = title
        self.target = target
        self.action = action
        isBordered = false
        translatesAutoresizingMaskIntoConstraints = false
        let width = ceil((title as NSString).size(withAttributes: [.font: Self.font]).width) + 12
        let preferred = widthAnchor.constraint(equalToConstant: width)
        preferred.priority = .defaultHigh
        preferred.isActive = true
        heightAnchor.constraint(equalToConstant: Self.height).isActive = true
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) unavailable") }
    override func mouseEntered(with event: NSEvent) { super.mouseEntered(with: event); hovered = true }
    override func mouseExited(with event: NSEvent) { hovered = false; super.mouseExited(with: event) }
    override func draw(_ dirtyRect: NSRect) {
        let colors = palette()
        let shape = NSBezierPath(roundedRect: bounds, xRadius: 6, yRadius: 6)
        if isChosen {
            colors.accent.setFill(); shape.fill()
        } else if hovered || cell?.isHighlighted == true {
            colors.hover.setFill(); shape.fill()
        }
        let paragraph = NSMutableParagraphStyle()
        paragraph.alignment = .center
        paragraph.lineBreakMode = .byTruncatingTail
        let attributes: [NSAttributedString.Key: Any] = [
            .font: Self.font, .foregroundColor: isChosen ? colors.onAccent : colors.text,
            .paragraphStyle: paragraph,
        ]
        let height = ceil((title as NSString).size(withAttributes: attributes).height)
        (title as NSString).draw(in: NSRect(x: 2, y: (bounds.height - height) / 2,
                                            width: bounds.width - 4, height: height),
                                 withAttributes: attributes)
    }
    override var focusRingMaskBounds: NSRect { bounds }
    override func drawFocusRingMask() { NSBezierPath(roundedRect: bounds, xRadius: 6, yRadius: 6).fill() }
}
