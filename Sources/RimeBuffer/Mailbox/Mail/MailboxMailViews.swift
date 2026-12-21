import Cocoa

/// Visual vocabulary of the 邮箱 module. It builds on `MailboxUI` tokens
/// (accent, sidebar, selection) so mail reads as part of Mailbox.
enum MailStyle {
    static let rowHeight: CGFloat = 74
    static let readerMeasure: CGFloat = 680
    static let cornerRadius: CGFloat = 10

    static func dynamic(_ light: NSColor, _ dark: NSColor) -> NSColor {
        NSColor(name: nil) { $0.bestMatch(from: [.aqua, .darkAqua]) == .darkAqua ? dark : light }
    }
    private static func rgb(_ r: CGFloat, _ g: CGFloat, _ b: CGFloat) -> NSColor { NSColor(srgbRed: r, green: g, blue: b, alpha: 1) }

    /// Muted hues that sit next to the Mailbox green without shouting.
    /// Deep enough for white initials in both appearances.
    static let palette: [NSColor] = [
        rgb(0.33, 0.53, 0.45), rgb(0.33, 0.47, 0.66), rgb(0.66, 0.45, 0.31), rgb(0.53, 0.40, 0.60),
        rgb(0.68, 0.38, 0.40), rgb(0.36, 0.52, 0.58), rgb(0.58, 0.52, 0.28), rgb(0.42, 0.44, 0.60),
    ]

    static func color(for seed: String) -> NSColor {
        var hash: UInt32 = 2166136261
        for byte in seed.lowercased().utf8 { hash = (hash ^ UInt32(byte)) &* 16777619 }
        return palette[Int(hash % UInt32(palette.count))]
    }

    static func providerColor(_ id: String?) -> NSColor {
        switch id {
        case "qq", "exmail": return dynamic(rgb(0.24, 0.52, 0.78), rgb(0.42, 0.66, 0.92))
        case "163", "126", "yeah", "qiye163": return dynamic(rgb(0.76, 0.30, 0.30), rgb(0.90, 0.48, 0.48))
        case "sina": return dynamic(rgb(0.84, 0.46, 0.20), rgb(0.94, 0.60, 0.36))
        case "gmail": return dynamic(rgb(0.80, 0.34, 0.28), rgb(0.92, 0.52, 0.46))
        case "aliyun", "aliyun-qiye": return dynamic(rgb(0.90, 0.52, 0.16), rgb(0.98, 0.66, 0.32))
        default: return palette[0]
        }
    }

    /// One or two characters for an avatar: the first CJK character, or ASCII initials.
    static func initials(_ name: String) -> String {
        let trimmed = name.trimmingCharacters(in: .whitespacesAndNewlines.union(CharacterSet(charactersIn: "\"'<>")))
        guard let first = trimmed.first else { return "?" }
        if first.unicodeScalars.first.map({ $0.value > 0x2E80 }) == true { return String(first) }
        let words = trimmed.split(whereSeparator: { $0 == " " || $0 == "." || $0 == "_" || $0 == "-" || $0 == "@" })
        let letters = words.prefix(2).compactMap(\.first).map { String($0).uppercased() }
        return letters.isEmpty ? String(first).uppercased() : letters.joined()
    }

    static func listTime(_ date: Date, now: Date = Date()) -> String {
        let calendar = Calendar.current
        let formatter = DateFormatter()
        formatter.locale = Locale(identifier: "zh_CN")
        if calendar.isDateInToday(date) { formatter.dateFormat = "HH:mm" }
        else if calendar.isDateInYesterday(date) { return "昨天" }
        else if let days = calendar.dateComponents([.day], from: calendar.startOfDay(for: date), to: calendar.startOfDay(for: now)).day,
                days < 7 { formatter.dateFormat = "EEE" }
        else if calendar.isDate(date, equalTo: now, toGranularity: .year) { formatter.dateFormat = "M月d日" }
        else { formatter.dateFormat = "yyyy/M/d" }
        return formatter.string(from: date)
    }

    static func fullTime(_ date: Date) -> String {
        let formatter = DateFormatter()
        formatter.locale = Locale(identifier: "zh_CN")
        formatter.dateFormat = "yyyy年M月d日 EEE HH:mm"
        return formatter.string(from: date)
    }

    enum Day: Int, CaseIterable { case today, yesterday, week, earlier
        var title: String { ["今天", "昨天", "本周", "更早"][rawValue] }
    }
    static func day(_ date: Date, now: Date = Date()) -> Day {
        let calendar = Calendar.current
        if calendar.isDateInToday(date) { return .today }
        if calendar.isDateInYesterday(date) { return .yesterday }
        let days = calendar.dateComponents([.day], from: calendar.startOfDay(for: date), to: calendar.startOfDay(for: now)).day ?? 99
        return days < 7 ? .week : .earlier
    }

    static func textField(_ placeholder: String, secure: Bool = false, borderless: Bool = false, size: CGFloat = 13) -> NSTextField {
        let field: NSTextField = secure ? NSSecureTextField() : NSTextField()
        field.placeholderString = placeholder
        field.font = .systemFont(ofSize: size)
        field.lineBreakMode = .byTruncatingTail
        field.usesSingleLineMode = true
        if borderless {
            field.isBordered = false; field.drawsBackground = false; field.focusRingType = .none
        } else {
            field.bezelStyle = .roundedBezel; field.controlSize = .large
        }
        field.translatesAutoresizingMaskIntoConstraints = false
        return field
    }

    static func symbol(_ name: String, size: CGFloat = 12, color: NSColor = .secondaryLabelColor, weight: NSFont.Weight = .regular) -> NSImageView {
        let view = NSImageView()
        view.image = NSImage(systemSymbolName: name, accessibilityDescription: nil)?
            .withSymbolConfiguration(.init(pointSize: size, weight: weight))
        view.contentTintColor = color
        view.translatesAutoresizingMaskIntoConstraints = false
        view.setContentHuggingPriority(.required, for: .horizontal)
        return view
    }
}

/// A filled circle with initials.
final class MailAvatarView: NSView {
    var text: String { didSet { needsDisplay = true } }
    var color: NSColor { didSet { needsDisplay = true } }
    private let diameter: CGFloat
    override var isFlipped: Bool { true }
    init(text: String, color: NSColor, diameter: CGFloat) {
        self.text = text; self.color = color; self.diameter = diameter
        super.init(frame: NSRect(x: 0, y: 0, width: diameter, height: diameter))
        translatesAutoresizingMaskIntoConstraints = false
        widthAnchor.constraint(equalToConstant: diameter).isActive = true
        heightAnchor.constraint(equalToConstant: diameter).isActive = true
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) unavailable") }
    override func draw(_ dirtyRect: NSRect) { MailAvatarView.draw(text: text, color: color, in: bounds) }
    static func draw(text: String, color: NSColor, in rect: NSRect) {
        color.setFill()
        NSBezierPath(ovalIn: rect).fill()
        let size = rect.height * (text.count > 1 ? 0.36 : 0.44)
        let attributes: [NSAttributedString.Key: Any] = [.font: NSFont.systemFont(ofSize: size, weight: .semibold), .foregroundColor: NSColor.white]
        let textSize = (text as NSString).size(withAttributes: attributes)
        (text as NSString).draw(at: NSPoint(x: rect.midX - textSize.width / 2, y: rect.midY - textSize.height / 2), withAttributes: attributes)
    }
}

/// One message in the list: avatar, sender and time, subject, account.
final class MailMessageRow: RimePointingHandButton {
    struct Content {
        var sender: String
        var subject: String
        var time: String
        var account: String
        var accountColor: NSColor
        var avatarSeed: String
        var unread: Bool
        var attachment: Bool
    }
    private let content: Content
    private let selected: Bool
    private let handler: () -> Void
    private var hovering = false { didSet { needsDisplay = true } }
    override var isFlipped: Bool { true }

    init(_ content: Content, selected: Bool, action: @escaping () -> Void) {
        self.content = content; self.selected = selected; handler = action
        super.init(frame: .zero)
        isBordered = false; title = ""
        target = self; self.action = #selector(invoke)
        translatesAutoresizingMaskIntoConstraints = false
        heightAnchor.constraint(equalToConstant: MailStyle.rowHeight).isActive = true
        setAccessibilityLabel([content.unread ? "未读" : nil, content.sender, content.subject, content.time, content.account]
            .compactMap { $0 }.joined(separator: "，"))
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) unavailable") }
    @objc private func invoke() { handler() }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        trackingAreas.forEach(removeTrackingArea)
        addTrackingArea(NSTrackingArea(rect: bounds, options: [.mouseEnteredAndExited, .activeInActiveApp, .inVisibleRect], owner: self))
    }
    override func mouseEntered(with event: NSEvent) { hovering = true }
    override func mouseExited(with event: NSEvent) { hovering = false }

    override func draw(_ dirtyRect: NSRect) {
        let card = bounds.insetBy(dx: 8, dy: 2)
        if selected || cell?.isHighlighted == true {
            MailboxUI.selection.setFill(); NSBezierPath(roundedRect: card, xRadius: 9, yRadius: 9).fill()
        } else if hovering {
            NSColor.labelColor.withAlphaComponent(0.045).setFill(); NSBezierPath(roundedRect: card, xRadius: 9, yRadius: 9).fill()
        }
        if content.unread {
            MailboxUI.accent.setFill()
            NSBezierPath(ovalIn: NSRect(x: 11, y: 25, width: 6, height: 6)).fill()
        }
        let avatar = NSRect(x: 20, y: 14, width: 36, height: 36)
        MailAvatarView.draw(text: MailStyle.initials(content.sender), color: MailStyle.color(for: content.avatarSeed), in: avatar)

        let left: CGFloat = 66, right = bounds.width - 16
        let truncating = NSMutableParagraphStyle(); truncating.lineBreakMode = .byTruncatingTail
        let timeAttributes: [NSAttributedString.Key: Any] = [
            .font: NSFont.monospacedDigitSystemFont(ofSize: 11, weight: content.unread ? .semibold : .regular),
            .foregroundColor: content.unread ? MailboxUI.accent : NSColor.tertiaryLabelColor]
        let timeWidth = ceil((content.time as NSString).size(withAttributes: timeAttributes).width)
        (content.time as NSString).draw(at: NSPoint(x: right - timeWidth, y: 13), withAttributes: timeAttributes)
        (content.sender as NSString).draw(in: NSRect(x: left, y: 11, width: max(0, right - timeWidth - 8 - left), height: 18), withAttributes: [
            .font: NSFont.systemFont(ofSize: 13, weight: content.unread ? .semibold : .medium),
            .foregroundColor: NSColor.labelColor, .paragraphStyle: truncating])
        (content.subject.replacingOccurrences(of: "\n", with: " ") as NSString).draw(
            in: NSRect(x: left, y: 31, width: max(0, right - left), height: 17), withAttributes: [
                .font: NSFont.systemFont(ofSize: 12, weight: content.unread ? .medium : .regular),
                .foregroundColor: content.unread ? NSColor.labelColor : NSColor.secondaryLabelColor, .paragraphStyle: truncating])
        var x = left
        content.accountColor.setFill()
        NSBezierPath(ovalIn: NSRect(x: x, y: 55, width: 6, height: 6)).fill()
        x += 10
        var accountWidth = max(0, right - x)
        if content.attachment, let clip = NSImage(systemSymbolName: "paperclip", accessibilityDescription: "有附件") {
            MailboxUI.drawSymbol(clip, in: NSRect(x: right - 11, y: 52, width: 11, height: 11), color: .tertiaryLabelColor)
            accountWidth -= 16
        }
        (content.account as NSString).draw(in: NSRect(x: x, y: 51, width: accountWidth, height: 14), withAttributes: [
            .font: NSFont.systemFont(ofSize: 10.5), .foregroundColor: NSColor.tertiaryLabelColor, .paragraphStyle: truncating])
    }
}

/// A rounded panel with a hairline border.
final class MailCardView: NSView {
    var fill: NSColor { didSet { needsDisplay = true } }
    var border = true
    init(fill: NSColor = MailStyle.dynamic(NSColor(white: 1, alpha: 1), NSColor(white: 1, alpha: 0.045))) {
        self.fill = fill
        super.init(frame: .zero)
        translatesAutoresizingMaskIntoConstraints = false
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) unavailable") }
    override func draw(_ dirtyRect: NSRect) {
        let shape = NSBezierPath(roundedRect: bounds.insetBy(dx: 0.5, dy: 0.5), xRadius: MailStyle.cornerRadius, yRadius: MailStyle.cornerRadius)
        fill.setFill(); shape.fill()
        if border { NSColor.separatorColor.withAlphaComponent(0.55).setStroke(); shape.lineWidth = 1; shape.stroke() }
    }
    static func wrapping(_ content: NSView, inset: CGFloat = 16, fill: NSColor? = nil) -> MailCardView {
        let card = fill.map { MailCardView(fill: $0) } ?? MailCardView()
        MailboxUI.pin(content, to: card, inset: inset)
        return card
    }
}

/// A small capsule with an optional symbol, e.g. an attachment name.
final class MailChip: NSView {
    init(_ text: String, symbol: String? = nil, tint: NSColor = .secondaryLabelColor) {
        super.init(frame: .zero)
        translatesAutoresizingMaskIntoConstraints = false
        wantsLayer = true
        layer?.cornerRadius = 11
        let label = MailboxUI.label(text, size: 11)
        label.textColor = tint
        var views: [NSView] = []
        if let symbol { views.append(MailStyle.symbol(symbol, size: 10, color: tint)) }
        views.append(label)
        let row = MailboxUI.stack(views, vertical: false, spacing: 4)
        addSubview(row)
        NSLayoutConstraint.activate([
            row.leadingAnchor.constraint(equalTo: leadingAnchor, constant: 9),
            row.trailingAnchor.constraint(equalTo: trailingAnchor, constant: -9),
            row.centerYAnchor.constraint(equalTo: centerYAnchor),
            heightAnchor.constraint(equalToConstant: 22),
        ])
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) unavailable") }
    override func updateLayer() { layer?.backgroundColor = NSColor.labelColor.withAlphaComponent(0.06).cgColor }
    override var wantsUpdateLayer: Bool { true }
}

/// A selectable provider in account setup.
final class MailProviderTile: RimePointingHandButton {
    let providerID: String
    private let name: String
    private let mark: String
    private let color: NSColor
    var selectedTile = false { didSet { needsDisplay = true } }
    private let handler: () -> Void
    override var isFlipped: Bool { true }
    init(id: String, name: String, mark: String, color: NSColor, action: @escaping () -> Void) {
        providerID = id; self.name = name; self.mark = mark; self.color = color; handler = action
        super.init(frame: .zero)
        isBordered = false; title = ""
        target = self; self.action = #selector(invoke)
        translatesAutoresizingMaskIntoConstraints = false
        heightAnchor.constraint(equalToConstant: 48).isActive = true
        setAccessibilityLabel(name)
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) unavailable") }
    @objc private func invoke() { handler() }
    override func draw(_ dirtyRect: NSRect) {
        let shape = NSBezierPath(roundedRect: bounds.insetBy(dx: 0.5, dy: 0.5), xRadius: 9, yRadius: 9)
        (selectedTile ? MailboxUI.selection : cell?.isHighlighted == true ? NSColor.labelColor.withAlphaComponent(0.06)
            : MailStyle.dynamic(.white, NSColor(white: 1, alpha: 0.045))).setFill()
        shape.fill()
        (selectedTile ? MailboxUI.accent : NSColor.separatorColor.withAlphaComponent(0.35)).setStroke()
        shape.lineWidth = selectedTile ? 1.5 : 1; shape.stroke()
        MailAvatarView.draw(text: mark, color: color, in: NSRect(x: 10, y: 10, width: 28, height: 28))
        let truncating = NSMutableParagraphStyle(); truncating.lineBreakMode = .byTruncatingTail
        (name as NSString).draw(in: NSRect(x: 46, y: 15, width: bounds.width - 52, height: 18), withAttributes: [
            .font: NSFont.systemFont(ofSize: 12.5, weight: selectedTile ? .semibold : .regular),
            .foregroundColor: NSColor.labelColor, .paragraphStyle: truncating])
    }
}

/// Body text with a comfortable maximum line length.
final class MailReaderTextView: NSTextView {
    var measure: CGFloat = MailStyle.readerMeasure
    var horizontalInset: CGFloat = 32
    override func setFrameSize(_ newSize: NSSize) {
        super.setFrameSize(newSize)
        let width = max(200, min(measure, newSize.width - 2 * horizontalInset))
        textContainer?.widthTracksTextView = false
        textContainer?.containerSize = NSSize(width: width, height: .greatestFiniteMagnitude)
    }
}

/// A view that fills a grid of equal columns, reflowing by available width.
final class MailTileGrid: NSView {
    private var tiles: [NSView] = []
    var minimumColumnWidth: CGFloat = 150
    var spacing: CGFloat = 8
    var rowHeight: CGFloat = 48
    override var isFlipped: Bool { true }
    private var height: NSLayoutConstraint!
    init(_ tiles: [NSView]) {
        super.init(frame: .zero)
        translatesAutoresizingMaskIntoConstraints = false
        self.tiles = tiles
        tiles.forEach { $0.translatesAutoresizingMaskIntoConstraints = true; addSubview($0) }
        height = heightAnchor.constraint(equalToConstant: rowHeight)
        height.isActive = true
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) unavailable") }
    override func layout() {
        super.layout()
        guard !tiles.isEmpty, bounds.width > 0 else { return }
        let columns = max(1, min(tiles.count, Int((bounds.width + spacing) / (minimumColumnWidth + spacing))))
        let width = (bounds.width - CGFloat(columns - 1) * spacing) / CGFloat(columns)
        for (index, tile) in tiles.enumerated() {
            let row = index / columns, column = index % columns
            tile.frame = NSRect(x: CGFloat(column) * (width + spacing), y: CGFloat(row) * (rowHeight + spacing), width: width, height: rowHeight)
        }
        let rows = (tiles.count + columns - 1) / columns
        let wanted = CGFloat(rows) * rowHeight + CGFloat(rows - 1) * spacing
        if height.constant != wanted { height.constant = wanted }
    }
}
