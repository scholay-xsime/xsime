import Cocoa
import QuartzCore

/// Dense, shared chrome metrics for passive text blocks. A block is marked by
/// an underline, not wrapped in a bubble, so it needs no padding and the only
/// chrome between two blocks is `blockSpacing`. Keeping these values together
/// prevents ordinary, preedit, message, and translation blocks from drifting
/// back to different padding rules.
enum BufferInlineMetrics {
    static let blockSpacing: CGFloat = 5
    static let railHorizontalInset: CGFloat = 5
    static let itemHeight: CGFloat = 20
    static let blockUnderlineWidth: CGFloat = 1
    static let selectedBlockUnderlineWidth: CGFloat = 2
    static let messageCornerRadius: CGFloat = 5
    static let contentSpacing: CGFloat = 3
    static let originBadgeSize: CGFloat = 5
    static let messageHorizontalInset: CGFloat = 5
    static let pagerCountWidth: CGFloat = 28
    static let pagerButtonSize: CGFloat = 24
    static let maximumAlternativeCount = 5
    static let trailingActionSafetyGap: CGFloat = 6
    /// Widest one rail chip grows before eliding its oldest text: about 460
    /// CJK characters at 12pt, and under 16384px at 2x so the label's layer
    /// stays drawable.
    static let railChipMaximumWidth: CGFloat = 6000
    /// Narrowest the composing field gets once source text overflows the
    /// rail: its own hint (about 142pt at 13pt) plus the start of a phrase.
    static let composingFieldMinimumWidth: CGFloat = 160

    /// Width used by repeated block chrome, excluding text and the rail edge.
    static func packedBlockChromeWidth(blockCount: Int,
                                       badgedBlockCount: Int) -> CGFloat {
        let blocks = max(0, blockCount)
        let badges = min(max(0, badgedBlockCount), blocks)
        let gaps = max(0, blocks - 1)
        return CGFloat(gaps) * blockSpacing
            + CGFloat(badges) * (originBadgeSize + contentSpacing)
    }
}

/// Keeps the complete rail geometry while fading only its scrolling content
/// before the action buttons. A color overlay cannot blend with live Glass.
private final class BufferRailScrollView: NSScrollView {
    private let actionMask = CAGradientLayer()
    var trailingActionExclusion: CGFloat = 0 {
        didSet { updateActionMask() }
    }

    var visibleContentMaxX: CGFloat {
        max(0, bounds.width - trailingActionExclusion)
    }

    func updateActionMask() {
        guard RimeUI.isLiquidGlass, trailingActionExclusion > 0, bounds.width > 0 else {
            layer?.mask = nil
            return
        }
        let end = visibleContentMaxX / bounds.width
        let start = max(0, visibleContentMaxX - 8) / bounds.width
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        actionMask.frame = bounds
        actionMask.startPoint = CGPoint(x: 0, y: 0.5)
        actionMask.endPoint = CGPoint(x: 1, y: 0.5)
        actionMask.colors = [NSColor.black.cgColor, NSColor.black.cgColor,
                             NSColor.clear.cgColor, NSColor.clear.cgColor]
        actionMask.locations = [0, NSNumber(value: Double(start)),
                                NSNumber(value: Double(end)), 1]
        layer?.mask = actionMask
        CATransaction.commit()
    }

    override func layout() {
        super.layout()
        updateActionMask()
    }
}

/// What tells one Buffer block from the next: a rule along the block's bottom
/// edge, drawn in the accent colour when highlighted and thicker when the
/// block is the selected one. It sits below the text rather than on its
/// baseline, so it never reads as the composing text's marked underline.
private final class BlockUnderlineView: NSView {
    private var thicknessConstraint: NSLayoutConstraint!

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        wantsLayer = true
        translatesAutoresizingMaskIntoConstraints = false
        thicknessConstraint = heightAnchor.constraint(
            equalToConstant: BufferInlineMetrics.blockUnderlineWidth
        )
        thicknessConstraint.isActive = true
    }

    required init?(coder: NSCoder) { fatalError() }

    override func hitTest(_ point: NSPoint) -> NSView? { nil }

    /// Pins the rule along `host`'s full width and bottom edge.
    func attach(to host: NSView) {
        host.addSubview(self)
        NSLayoutConstraint.activate([
            leadingAnchor.constraint(equalTo: host.leadingAnchor),
            trailingAnchor.constraint(equalTo: host.trailingAnchor),
            bottomAnchor.constraint(equalTo: host.bottomAnchor),
        ])
    }

    func apply(selected: Bool, highlighted: Bool) {
        thicknessConstraint.constant = selected
            ? BufferInlineMetrics.selectedBlockUnderlineWidth
            : BufferInlineMetrics.blockUnderlineWidth
        layer?.backgroundColor = (selected || highlighted
            ? RimeUI.accentSecondary
            : RimeUI.borderStrong).cgColor
    }
}

/// Visual marked-text run for the Buffer's logical input surface. The
/// workbench deliberately remains a nonactivating panel, so the external host
/// keeps the real IMK marked-text guard; this view mirrors only Rime's current
/// preedit at the logical insertion point and exposes its caret as the anchor
/// for the independent candidate panel.
private final class BufferInlinePreeditView: NSView {
    private let prefixLabel = NSTextField(labelWithString: "")
    private let suffixLabel = NSTextField(labelWithString: "")
    private let caretView = NSView()
    private let row = NSStackView()

    private(set) var renderedText = ""
    private(set) var renderedPrefix = ""
    private(set) var renderedSuffix = ""

    override var intrinsicContentSize: NSSize {
        let textWidth = prefixLabel.intrinsicContentSize.width
            + suffixLabel.intrinsicContentSize.width
        return NSSize(
            width: min(max(textWidth + 2, 2), 360),
            height: BufferInlineMetrics.itemHeight
        )
    }

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        translatesAutoresizingMaskIntoConstraints = false

        for label in [prefixLabel, suffixLabel] {
            label.font = .systemFont(ofSize: 12, weight: .semibold)
            label.maximumNumberOfLines = 1
            label.drawsBackground = false
            label.isBezeled = false
            label.isEditable = false
            label.isSelectable = false
            label.translatesAutoresizingMaskIntoConstraints = false
            label.setContentCompressionResistancePriority(.defaultLow,
                                                          for: .horizontal)
        }
        prefixLabel.lineBreakMode = .byTruncatingHead
        suffixLabel.lineBreakMode = .byTruncatingTail

        caretView.wantsLayer = true
        caretView.layer?.cornerRadius = 1
        caretView.translatesAutoresizingMaskIntoConstraints = false

        row.orientation = .horizontal
        row.alignment = .centerY
        row.distribution = .fill
        row.spacing = 0
        row.detachesHiddenViews = true
        row.translatesAutoresizingMaskIntoConstraints = false
        row.addArrangedSubview(prefixLabel)
        row.addArrangedSubview(caretView)
        row.addArrangedSubview(suffixLabel)
        addSubview(row)

        NSLayoutConstraint.activate([
            row.leadingAnchor.constraint(equalTo: leadingAnchor),
            row.trailingAnchor.constraint(equalTo: trailingAnchor),
            row.topAnchor.constraint(equalTo: topAnchor),
            row.bottomAnchor.constraint(equalTo: bottomAnchor),
            caretView.widthAnchor.constraint(equalToConstant: 2),
            caretView.heightAnchor.constraint(equalToConstant: 18),
            heightAnchor.constraint(equalToConstant: BufferInlineMetrics.itemHeight),
            widthAnchor.constraint(lessThanOrEqualToConstant: 360),
        ])
        applyAppearance()
    }

    required init?(coder: NSCoder) { fatalError() }

    func update(text: String, cursorPosUTF8: Int) {
        renderedText = text
        let offset = Self.utf16Offset(ofUTF8: cursorPosUTF8, in: text)
        let value = text as NSString
        renderedPrefix = value.substring(to: min(max(offset, 0), value.length))
        renderedSuffix = value.substring(from: min(max(offset, 0), value.length))
        prefixLabel.isHidden = renderedPrefix.isEmpty
        suffixLabel.isHidden = renderedSuffix.isEmpty
        prefixLabel.attributedStringValue = markedString(renderedPrefix)
        suffixLabel.attributedStringValue = markedString(renderedSuffix)
        invalidateIntrinsicContentSize()
        toolTip = text
        setAccessibilityElement(true)
        setAccessibilityRole(.staticText)
        setAccessibilityLabel("正在组字")
        setAccessibilityValue(text)
        applyAppearance()
    }

    func scrub() {
        renderedText = ""
        renderedPrefix = ""
        renderedSuffix = ""
        prefixLabel.stringValue = ""
        suffixLabel.stringValue = ""
        prefixLabel.isHidden = true
        suffixLabel.isHidden = true
        toolTip = nil
        setAccessibilityValue(nil)
        invalidateIntrinsicContentSize()
        setCaretBlinking(false)
    }

    func applyAppearance() {
        prefixLabel.textColor = RimeUI.textPrimary
        suffixLabel.textColor = RimeUI.textPrimary
        if !renderedPrefix.isEmpty {
            prefixLabel.attributedStringValue = markedString(renderedPrefix)
        }
        if !renderedSuffix.isEmpty {
            suffixLabel.attributedStringValue = markedString(renderedSuffix)
        }
        caretView.layer?.backgroundColor = RimeUI.accentBlue.cgColor
    }

    func setCaretBlinking(_ blinking: Bool) {
        if blinking {
            guard caretView.layer?.animation(forKey: "bufferPreeditCaretBlink") == nil else {
                return
            }
            caretView.layer?.opacity = 1
            let animation = CABasicAnimation(keyPath: "opacity")
            animation.fromValue = 1
            animation.toValue = 0.15
            animation.duration = 0.58
            animation.autoreverses = true
            animation.repeatCount = .infinity
            animation.timingFunction = CAMediaTimingFunction(name: .easeInEaseOut)
            caretView.layer?.add(animation, forKey: "bufferPreeditCaretBlink")
        } else {
            caretView.layer?.removeAnimation(forKey: "bufferPreeditCaretBlink")
            caretView.layer?.opacity = 1
        }
    }

    func caretRect(convertedTo target: NSView) -> NSRect? {
        guard caretView.superview != nil else { return nil }
        return caretView.convert(caretView.bounds, to: target)
    }

    private func markedString(_ text: String) -> NSAttributedString {
        NSAttributedString(
            string: text,
            attributes: [
                .font: NSFont.systemFont(ofSize: 12, weight: .semibold),
                .foregroundColor: RimeUI.textPrimary,
                .underlineStyle: NSUnderlineStyle.single.rawValue,
                .underlineColor: RimeUI.accentBlue,
            ]
        )
    }

    private static func utf16Offset(ofUTF8 byteOffset: Int, in text: String) -> Int {
        guard byteOffset > 0 else { return 0 }
        let bytes = Array(text.utf8)
        var boundary = min(byteOffset, bytes.count)
        if boundary == bytes.count { return (text as NSString).length }
        while boundary > 0,
              String(bytes: bytes[..<boundary], encoding: .utf8) == nil {
            boundary -= 1
        }
        return String(bytes: bytes[..<boundary], encoding: .utf8)?.utf16.count ?? 0
    }
}

struct BufferInlineCompositionSnapshot {
    let renderedText: String
    let renderedPrefix: String
    let renderedSuffix: String
    let caretBetweenRuns: Bool
    let height: CGFloat
}

struct BufferDerivedInlineCompositionSnapshot {
    let renderedText: String
    let sourceRailVisible: Bool
    let attachedToSourceRail: Bool
    let placeholderAbsent: Bool
    let caretVisibleInSourceClip: Bool
}

struct BufferBlockUnderlineSnapshot {
    /// Per rendered block: ordinary, selected ordinary, result, selected result.
    let bubbleFree: [Bool]
    let underlineAlongBottom: [Bool]
    let textClearsUnderline: [Bool]
    let thickness: [CGFloat]
    let accent: [Bool]
}

/// Empty-source copy is a placeholder, not part of the logical input value.
/// Once Buffer owns keyboard input, the placeholder leaves the hierarchy and
/// the caret occupies the empty insertion point by itself.
///
/// A composing field shown in the row is that input under another input
/// method, and it carries its own hint. Keeping the source copy beside it
/// left two hints in one row and pushed the field into a sliver.
enum BufferInputPlaceholderRules {
    static func shouldShow(contentIsEmpty: Bool,
                           preeditIsEmpty: Bool,
                           inputActive: Bool,
                           composingFieldShown: Bool = false) -> Bool {
        contentIsEmpty && preeditIsEmpty && !inputActive && !composingFieldShown
    }
}

enum BufferAlternativePagerRules {
    static let maximumCount = BufferInlineMetrics.maximumAlternativeCount

    static func boundedCount(_ count: Int) -> Int {
        min(max(count, 0), maximumCount)
    }

    static func selectedIndex(
        selectedRows: [Bool],
        count: Int
    ) -> Int {
        let bounded = boundedCount(count)
        guard bounded > 0 else { return 0 }
        return min(selectedRows.prefix(bounded).firstIndex(of: true) ?? 0,
                   bounded - 1)
    }
}

struct TranslationRailRoleSymbol: Equatable {
    let name: String
    let accessibilityLabel: String
}

enum TranslationRailRoleSymbolRules {
    static func resolve(_ role: String, target: Bool) -> TranslationRailRoleSymbol {
        switch role {
        case "原": return .init(name: "text.bubble", accessibilityLabel: "原始内容")
        case "译": return .init(name: "globe", accessibilityLabel: "翻译结果")
        case "答": return .init(name: "sparkles", accessibilityLabel: "AI 回答")
        case "拼": return .init(name: "keyboard", accessibilityLabel: "拼音输入")
        case "文": return .init(name: "text.bubble.fill", accessibilityLabel: "转换结果")
        case "搜": return .init(name: "magnifyingglass", accessibilityLabel: "提示词查询")
        case "词": return .init(name: "doc.text.magnifyingglass", accessibilityLabel: "提示词结果")
        default:
            return target
                ? .init(name: "sparkles", accessibilityLabel: "处理结果")
                : .init(name: "text.bubble", accessibilityLabel: "原始内容")
        }
    }
}

/// Mutable translation chip used by keyed rail reconciliation. Keeping the
/// view and label alive across snapshots avoids stack-view teardown flicker and
/// lets consciousness-stream input distinguish a confirmed prefix from an
/// inert tail retained while the next full-context request catches up.
private final class TranslationRailChipView: NSStackView {
    private let valueLabel = NSTextField(labelWithString: "")
    private let underline = BlockUnderlineView()
    private let target: Bool
    private var activationHandler: (() -> Void)?
    private var pointerTrackingArea: NSTrackingArea?
    private var pointerHovered = false
    private var pointerPressed = false
    private var renderedSelected = false
    private var renderedStale = false
    private var autoSendProgress: Double = 0
    private(set) var renderedRetainedTailStart: Int?
    var acceptsPointerActivation: Bool { activationHandler != nil }
    /// True while the whole text is laid out, i.e. nothing is elided.
    var renderedTextFits: Bool {
        valueLabel.frame.width + 0.5 >= valueLabel.intrinsicContentSize.width
    }

    init(target: Bool) {
        self.target = target
        super.init(frame: .zero)
        orientation = .horizontal
        alignment = .centerY
        spacing = BufferInlineMetrics.contentSpacing
        edgeInsets = NSEdgeInsets(top: 0, left: 0, bottom: 0, right: 0)
        wantsLayer = true
        translatesAutoresizingMaskIntoConstraints = false
        underline.attach(to: self)

        valueLabel.font = .systemFont(ofSize: 12)
        // The whole source (and each streamed segment) is one chip. A tight
        // cap elided the text being typed and left the rail nothing more to
        // scroll to. Past the layer-safe cap, drop the oldest text instead.
        valueLabel.lineBreakMode = .byTruncatingHead
        valueLabel.maximumNumberOfLines = 1
        valueLabel.translatesAutoresizingMaskIntoConstraints = false
        addArrangedSubview(valueLabel)
        NSLayoutConstraint.activate([
            valueLabel.widthAnchor.constraint(
                lessThanOrEqualToConstant: BufferInlineMetrics.railChipMaximumWidth
            ),
            heightAnchor.constraint(equalToConstant: BufferInlineMetrics.itemHeight),
        ])
    }

    required init?(coder: NSCoder) { fatalError() }

    override func hitTest(_ point: NSPoint) -> NSView? {
        guard !isHidden, alphaValue > 0, frame.contains(point) else { return nil }
        let localPoint = convert(point, from: superview)
        if activationHandler != nil, bounds.contains(localPoint) {
            return self
        }
        return super.hitTest(point)
    }

    override func mouseDown(with event: NSEvent) {
        guard let activationHandler else {
            super.mouseDown(with: event)
            return
        }
        pointerPressed = true
        applySurfaceAppearance()
        DispatchQueue.main.async { [weak self] in
            guard let self else { return }
            self.pointerPressed = false
            self.applySurfaceAppearance()
            activationHandler()
        }
    }

    override func acceptsFirstMouse(for event: NSEvent?) -> Bool {
        activationHandler != nil
    }

    override func updateTrackingAreas() {
        if let pointerTrackingArea {
            removeTrackingArea(pointerTrackingArea)
        }
        let area = NSTrackingArea(
            rect: .zero,
            options: [.mouseEnteredAndExited, .activeAlways, .inVisibleRect],
            owner: self,
            userInfo: nil
        )
        addTrackingArea(area)
        pointerTrackingArea = area
        super.updateTrackingAreas()
    }

    override func mouseEntered(with event: NSEvent) {
        guard activationHandler != nil else { return }
        pointerHovered = true
        NSCursor.pointingHand.set()
        applySurfaceAppearance()
    }

    override func mouseExited(with event: NSEvent) {
        pointerHovered = false
        pointerPressed = false
        NSCursor.arrow.set()
        applySurfaceAppearance()
    }

    override func resetCursorRects() {
        super.resetCursorRects()
        if activationHandler != nil {
            addCursorRect(bounds, cursor: .pointingHand)
        }
    }

    func update(text: String,
                ordinal: Int? = nil,
                selected: Bool = false,
                retainedTailStart: Int? = nil,
                stale: Bool,
                activationHandler: (() -> Void)? = nil) {
        let wasPointerHovered = pointerHovered
        self.activationHandler = activationHandler
        renderedSelected = selected
        renderedStale = stale
        if activationHandler == nil {
            pointerHovered = false
            pointerPressed = false
            if wasPointerHovered { NSCursor.arrow.set() }
        }
        window?.invalidateCursorRects(for: self)
        renderedRetainedTailStart = nil
        let prefix: String
        if let ordinal {
            prefix = selected ? "✓ \(ordinal) · " : "\(ordinal) · "
        } else {
            prefix = ""
        }
        let combined = prefix + text
        let attributed = NSMutableAttributedString(
            string: combined,
            attributes: [
                .font: NSFont.systemFont(ofSize: 12),
                .foregroundColor: RimeUI.textPrimary,
            ]
        )
        if !prefix.isEmpty {
            attributed.addAttributes([
                .font: NSFont.systemFont(ofSize: 11, weight: .semibold),
                .foregroundColor: selected ? RimeUI.accentTextColor : RimeUI.textSecondary,
            ], range: NSRange(location: 0, length: prefix.utf16.count))
        }
        if let retainedTailStart {
            let textLength = text.utf16.count
            let start = min(max(retainedTailStart, 0), textLength)
            if start < textLength {
                renderedRetainedTailStart = start
                attributed.addAttribute(
                    .foregroundColor,
                    value: RimeUI.textMuted.withAlphaComponent(0.58),
                    range: NSRange(location: prefix.utf16.count + start,
                                   length: textLength - start)
                )
            }
        }
        valueLabel.attributedStringValue = attributed
        valueLabel.toolTip = text
        toolTip = activationHandler == nil ? text : "\(text)\n点击选择"
        applySurfaceAppearance()
    }

    func setAutoSendProgress(_ progress: Double) {
        autoSendProgress = min(max(progress, 0), 1)
        applySurfaceAppearance()
    }

    private func applySurfaceAppearance() {
        let selectable = activationHandler != nil && !renderedStale
        let stateOpacity: CGFloat = renderedStale ? 0.70 : (pointerPressed ? 0.82 : 1)
        alphaValue = stateOpacity * (1 - 0.55 * CGFloat(autoSendProgress))
        underline.apply(selected: target && renderedSelected,
                        highlighted: renderedSelected || (selectable && pointerHovered))
    }

    func scrub() {
        activationHandler = nil
        pointerHovered = false
        pointerPressed = false
        renderedSelected = false
        renderedStale = false
        window?.invalidateCursorRects(for: self)
        renderedRetainedTailStart = nil
        valueLabel.stringValue = ""
        valueLabel.maximumNumberOfLines = 1
        valueLabel.toolTip = nil
        toolTip = nil
    }
}

private final class TranslationRailMessageView: NSView {
    private let iconView = NSImageView()

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        wantsLayer = true
        layer?.cornerRadius = BufferInlineMetrics.messageCornerRadius
        iconView.imageScaling = .scaleProportionallyDown
        iconView.translatesAutoresizingMaskIntoConstraints = false
        addSubview(iconView)
        translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            iconView.centerXAnchor.constraint(equalTo: centerXAnchor),
            iconView.centerYAnchor.constraint(equalTo: centerYAnchor),
            iconView.widthAnchor.constraint(equalToConstant: 13),
            iconView.heightAnchor.constraint(equalToConstant: 13),
            widthAnchor.constraint(equalToConstant: BufferInlineMetrics.itemHeight),
            heightAnchor.constraint(equalToConstant: BufferInlineMetrics.itemHeight),
        ])
    }

    required init?(coder: NSCoder) { fatalError() }

    func update(_ text: String, phase: TranslationRailSnapshot.Phase) {
        let isError = phase == .failed || phase == .unavailable
        iconView.image = RimeUI.symbol(
            isError ? "exclamationmark.triangle.fill" : "info.circle.fill",
            pointSize: 12, weight: .semibold
        )
        iconView.contentTintColor = isError ? .systemRed : .systemOrange
        iconView.toolTip = text
        iconView.setAccessibilityLabel(text)
        toolTip = text
        layer?.backgroundColor = (isError ? NSColor.systemRed : .systemOrange)
            .withAlphaComponent(0.12).cgColor
    }

    func scrub() {
        iconView.image = nil
        iconView.toolTip = nil
        iconView.setAccessibilityLabel(nil)
        toolTip = nil
    }
}

/// One independently scrollable target row. The stable row key lets a stream
/// candidate keep its row while partial text grows or the selection changes.
private final class TranslationTargetRail: NSObject {
    let key: Int
    let scroll = BufferRailScrollView()
    let row = NSStackView()
    let sectionLabel = NSTextField(labelWithString: "")
    let copyButton = FirstMouseButton(title: "", target: nil, action: nil)
    let leadingPlaceholder = NSView()
    let trailingSpacer = NSView()
    var onCopy: (() -> Void)?
    /// Status text sits here rather than in the row. As a flow item it landed
    /// wherever the content ended — at the far left in an empty box — and it
    /// scrolled away with the content. Pinned to the scroll view itself, it
    /// stays at the trailing edge and covers only the width it needs, so the
    /// rest of the result stays readable underneath.
    let statusOverlay = NSStackView()
    private let trailingClearanceConstraint: NSLayoutConstraint
    private var statusOverlayTrailingConstraint: NSLayoutConstraint?

    init(key: Int) {
        self.key = key
        trailingClearanceConstraint = trailingSpacer.widthAnchor.constraint(
            greaterThanOrEqualToConstant: 0
        )
        super.init()
        sectionLabel.font = .systemFont(ofSize: 10, weight: .semibold)
        sectionLabel.textColor = RimeUI.textSecondary
        sectionLabel.setContentHuggingPriority(.required, for: .horizontal)
        copyButton.image = RimeUI.symbol("doc.on.doc", pointSize: 11,
                                          weight: .semibold)
        copyButton.image?.isTemplate = true
        copyButton.imagePosition = .imageOnly
        copyButton.isBordered = false
        copyButton.focusRingType = .none
        copyButton.target = self
        copyButton.action = #selector(copyTapped)
        copyButton.translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            copyButton.widthAnchor.constraint(equalToConstant: 22),
            copyButton.heightAnchor.constraint(equalToConstant: 22),
        ])
        statusOverlay.orientation = .horizontal
        statusOverlay.alignment = .centerY
        statusOverlay.spacing = 5
        statusOverlay.edgeInsets = NSEdgeInsets(top: 0, left: 8,
                                                bottom: 0, right: 6)
        statusOverlay.translatesAutoresizingMaskIntoConstraints = false
        statusOverlay.wantsLayer = true
        statusOverlay.layer?.cornerRadius = 5
        leadingPlaceholder.translatesAutoresizingMaskIntoConstraints = false
        trailingSpacer.translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            leadingPlaceholder.widthAnchor.constraint(equalToConstant: 14),
            leadingPlaceholder.heightAnchor.constraint(equalToConstant: 14),
            trailingClearanceConstraint,
        ])
        leadingPlaceholder.setContentHuggingPriority(.required, for: .horizontal)
        leadingPlaceholder.setContentCompressionResistancePriority(.required,
                                                                   for: .horizontal)
        trailingSpacer.setContentHuggingPriority(.defaultLow, for: .horizontal)
        trailingSpacer.setContentCompressionResistancePriority(.defaultLow,
                                                               for: .horizontal)
    }

    func setTrailingClearance(_ width: CGFloat) {
        trailingClearanceConstraint.constant = max(0, width)
        scroll.trailingActionExclusion = max(0, width)
    }

    @objc private func copyTapped() { onCopy?() }

    /// Added to the scroll view rather than to its document, so it is drawn
    /// above the content and stays put while the row scrolls beneath it.
    /// Attached to the scroll view's *parent*, not the scroll view: NSScrollView
    /// owns the layout of its own subviews and left an overlay added there at
    /// zero size. Anchored to the scroll's edges it still reads as part of the
    /// box, while staying outside the scrolling content so a long result
    /// cannot carry the status off-screen.
    func syncStatusOverlayAttachment(trailingInset: CGFloat) {
        guard let container = scroll.superview else { return }
        guard statusOverlay.superview !== container else {
            statusOverlayTrailingConstraint?.constant = -max(3, trailingInset)
            return
        }
        statusOverlay.removeFromSuperview()
        container.addSubview(statusOverlay, positioned: .above, relativeTo: scroll)
        let trailing = statusOverlay.trailingAnchor.constraint(
            equalTo: scroll.trailingAnchor,
            constant: -max(3, trailingInset)
        )
        statusOverlayTrailingConstraint = trailing
        NSLayoutConstraint.activate([
            trailing,
            statusOverlay.centerYAnchor.constraint(
                equalTo: scroll.centerYAnchor
            ),
            statusOverlay.leadingAnchor.constraint(
                greaterThanOrEqualTo: scroll.leadingAnchor,
                constant: 3
            ),
        ])
    }

    /// Keeps the status clear of the trailing action cluster, which floats
    /// over the same corner of the box.
    func setStatusOverlayInset(_ inset: CGFloat) {
        syncStatusOverlayAttachment(trailingInset: inset)
    }

    func setStatusViews(_ views: [NSView], background: CGColor?) {
        for view in statusOverlay.arrangedSubviews where !views.contains(view) {
            statusOverlay.removeArrangedSubview(view)
            view.removeFromSuperview()
        }
        for (index, view) in views.enumerated() {
            if view.superview !== statusOverlay {
                (view.superview as? NSStackView)?.removeArrangedSubview(view)
                view.removeFromSuperview()
                statusOverlay.insertArrangedSubview(view, at: index)
            } else if statusOverlay.arrangedSubviews.firstIndex(of: view) != index {
                statusOverlay.removeArrangedSubview(view)
                statusOverlay.insertArrangedSubview(view, at: index)
            }
        }
        statusOverlay.isHidden = views.isEmpty
        // Opaque only while it actually overlaps content; an empty box needs
        // no plate behind one line of grey text.
        statusOverlay.layer?.backgroundColor = views.isEmpty ? nil : background
    }
}

/// In-rail alternative navigation from the React Buffer master. One stable
/// target viewport presents up to five mutually-exclusive results; paging
/// changes selection only and never bypasses the workspace's delivery lease.
private final class TranslationRailPagerView: NSStackView {
    private let countLabel = NSTextField(labelWithString: "")
    private let previousButton = FirstMouseButton(title: "", target: nil, action: nil)
    private let nextButton = FirstMouseButton(title: "", target: nil, action: nil)
    private var onStep: ((Int) -> Void)?

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        orientation = .horizontal
        alignment = .centerY
        distribution = .fill
        spacing = 1
        edgeInsets = NSEdgeInsets(top: 0, left: 4, bottom: 0, right: 1)
        wantsLayer = true
        layer?.cornerRadius = 5
        translatesAutoresizingMaskIntoConstraints = false

        countLabel.font = .monospacedDigitSystemFont(ofSize: 9, weight: .bold)
        countLabel.alignment = .center
        countLabel.lineBreakMode = .byClipping
        countLabel.translatesAutoresizingMaskIntoConstraints = false
        countLabel.widthAnchor.constraint(
            equalToConstant: BufferInlineMetrics.pagerCountWidth
        ).isActive = true

        configure(previousButton, symbol: "chevron.up", action: #selector(previous))
        configure(nextButton, symbol: "chevron.down", action: #selector(next))
        addArrangedSubview(countLabel)
        addArrangedSubview(previousButton)
        addArrangedSubview(nextButton)
        heightAnchor.constraint(equalToConstant: BufferInlineMetrics.pagerButtonSize)
            .isActive = true
        applyAppearance()
    }

    required init?(coder: NSCoder) { fatalError() }

    func update(index: Int,
                count: Int,
                enabled: Bool,
                onStep: ((Int) -> Void)?) {
        let boundedCount = BufferAlternativePagerRules.boundedCount(count)
        let boundedIndex = min(max(index, 0), max(0, boundedCount - 1))
        countLabel.stringValue = "\(boundedIndex + 1)/\(boundedCount)"
        toolTip = "\(boundedCount) 条候选"
        self.onStep = onStep
        previousButton.isEnabled = enabled && boundedCount > 1 && onStep != nil
        nextButton.isEnabled = enabled && boundedCount > 1 && onStep != nil
        applyAppearance()
    }

    func scrub() {
        countLabel.stringValue = ""
        toolTip = nil
        onStep = nil
        previousButton.isEnabled = false
        nextButton.isEnabled = false
    }

    func applyAppearance() {
        countLabel.textColor = RimeUI.accentBlue
        layer?.backgroundColor = RimeUI.surface2.cgColor
        layer?.borderColor = RimeUI.border.cgColor
        layer?.borderWidth = 1 / max(window?.backingScaleFactor ?? 2, 1)
        previousButton.contentTintColor = previousButton.isEnabled
            ? RimeUI.textSecondary : RimeUI.textMuted
        nextButton.contentTintColor = nextButton.isEnabled
            ? RimeUI.textSecondary : RimeUI.textMuted
        previousButton.refreshInteractionAppearance()
        nextButton.refreshInteractionAppearance()
    }

    private func configure(_ button: FirstMouseButton,
                           symbol: String,
                           action: Selector) {
        button.image = RimeUI.symbol(symbol, pointSize: 8, weight: .bold)
        button.image?.isTemplate = true
        button.imagePosition = .imageOnly
        button.isBordered = false
        button.focusRingType = .none
        button.target = self
        button.action = action
        button.translatesAutoresizingMaskIntoConstraints = false
        button.widthAnchor.constraint(
            equalToConstant: BufferInlineMetrics.pagerButtonSize
        ).isActive = true
        button.heightAnchor.constraint(
            equalToConstant: BufferInlineMetrics.pagerButtonSize
        ).isActive = true
    }

    @objc private func previous() { onStep?(-1) }
    @objc private func next() { onStep?(1) }
}

struct BufferTranslationRailLayoutProbe {
    struct Rail {
        let key: Int?
        let viewportFrame: NSRect
        let viewportHeight: CGFloat
        let documentHeight: CGFloat
    }

    let boundsHeight: CGFloat
    let containerHeight: CGFloat
    let rails: [Rail]
}

/// Compact block-level logical input surface used by the independent
/// workbench. It never becomes first responder or stores an IMK client; a
/// first-mouse click only requests capture for the still-focused host token.
final class BufferInlineView: NSView, NSGestureRecognizerDelegate {
    var onDerivedTargetSelection: ((UUID) -> Void)?
    /// A plug-in whose input is not text (Morse) draws its own upper rail.
    /// While set, it replaces the source text, preedit and caret.
    var sourceReplacementView: NSView? {
        didSet {
            guard oldValue !== sourceReplacementView else { return }
            sourceReplacementWidth?.isActive = false
            sourceReplacementWidth = nil
            oldValue?.removeFromSuperview()
        }
    }
    private var sourceReplacementWidth: NSLayoutConstraint?
    var onDerivedTargetCopy: ((UUID) -> Void)?
    var onDerivedTargetOpenMailbox: ((UUID) -> Void)?
    /// Set while translation read-aloud is on: a click on a translated block
    /// reads that block. Result navigation, when a plug-in owns it, wins.
    var speaksTranslationBlocks = false
    var onDerivedTargetSpeak: ((UUID) -> Void)?
    var onDerivedTargetStep: ((Int) -> Void)?
    var onCaptureRequested: ((Int) -> Void)?
    var onImageAttachmentRemove: ((UUID) -> Void)?

    static let standardPreferredHeight: CGFloat = 32
    static let translationPreferredHeight: CGFloat = 64
    static let additionalTranslationTargetRowHeight: CGFloat = 32

    static func translationPreferredHeight(targetRows: Int,
                                            showsSourceRail: Bool = true) -> CGFloat {
        let visibleRails = (showsSourceRail ? 1 : 0) + (targetRows > 0 ? 1 : 0)
        return visibleRails > 1 ? translationPreferredHeight : standardPreferredHeight
    }

    private struct RenderedBlock: Equatable {
        let id: UUID
        let text: String
        let origin: Origin
        let pluginMetadata: BufferModel.PluginMetadata?
    }

    private struct RenderSignature: Equatable {
        let blocks: [RenderedBlock]
        let insertionIndex: Int
        let allContentSelected: Bool
        let active: Bool
        let preedit: String
        let preeditCursorPosUTF8: Int
        let loadingMessage: String?
        let loadingActive: Bool
        let translation: TranslationRailSnapshot?
        let presentationStyle: BufferDerivedPresentationStyle
        /// Decides the source placeholder and the source row's layout, so an
        /// input method switch alone must not be skipped as an unchanged render.
        let composingFieldEnabled: Bool
        let shielded: Bool
        let appearance: RimeAppearanceMode
    }

    private let chipScroll = BufferRailScrollView()
    private let chipRow = NSStackView()
    private let normalRailContainer = NSStackView()
    /// Where another input method composes. An ordinary text field in a key
    /// window is a normal text client, so whichever IME the user has active
    /// composes into it with no interception on our side — which is the whole
    /// reason this mode can exist at all.
    private let composingField = NSTextField()
    private var composingFieldEnabled = false
    /// Fires when the user finishes a phrase in the field. The text becomes a
    /// block through the same path a Rime commit takes.
    var onComposingFieldCommit: ((String) -> Void)?
    private let translationContainer = NSStackView()
    private let translationSourceScroll = BufferRailScrollView()
    private let translationSourceRow = NSStackView()
    private let leadingSpacer = NSView()
    private let translationSourceSpacer = NSView()
    private lazy var standardTrailingClearanceConstraint = leadingSpacer.widthAnchor
        .constraint(greaterThanOrEqualToConstant: 0)
    private lazy var sourceTrailingClearanceConstraint = translationSourceSpacer.widthAnchor
        .constraint(greaterThanOrEqualToConstant: 0)

    /// An editable text field has no intrinsic width and a rail document
    /// shrinks to its fitting width, so a field in a row gets no more than
    /// its minimum, however much of the rail is free. While the field shares
    /// a row, the row spans at least the visible rail and the row's spacer
    /// keeps only its clearance, which leaves the remainder to the field. Off
    /// whenever the field is elsewhere, so rails without it lay out exactly
    /// as before.
    private struct ComposingFieldRowRules {
        let row: NSStackView
        let constraints: [NSLayoutConstraint]

        init(row: NSStackView, scroll: NSScrollView, spacer: NSView) {
            self.row = row
            let fill = row.widthAnchor.constraint(
                greaterThanOrEqualTo: scroll.contentView.widthAnchor
            )
            fill.priority = NSLayoutConstraint.Priority(999)
            // Below every content hugging priority, so blocks never stretch.
            let spacerPreference = spacer.widthAnchor
                .constraint(lessThanOrEqualToConstant: 0)
            spacerPreference.priority = NSLayoutConstraint.Priority(240)
            constraints = [fill, spacerPreference]
        }

        var isActive: Bool { constraints.contains(where: \.isActive) }

        func sync(fieldHost: NSView?) {
            let hosted = fieldHost === row
            constraints.forEach { $0.isActive = hosted }
        }
    }
    private lazy var sourceRowComposingFieldRules = ComposingFieldRowRules(
        row: translationSourceRow,
        scroll: translationSourceScroll,
        spacer: translationSourceSpacer
    )
    private lazy var standardRowComposingFieldRules = ComposingFieldRowRules(
        row: chipRow,
        scroll: chipScroll,
        spacer: leadingSpacer
    )
    private let caretView = NSView()
    private let preeditView = BufferInlinePreeditView(frame: .zero)
    private let emptyLabel = NSTextField(labelWithString: "等待暂存内容")
    private let translationSourceEmptyLabel = NSTextField(labelWithString: "等待原文")
    private let translationTargetEmptyIcon = NSImageView()
    private let translationThoughtLabel = NSTextField(labelWithString: "")
    private let loadingIndicator = NSProgressIndicator()
    private let enterHoldProgressLayer = CALayer()
    private var renderedBlockIDs: [UUID] = []
    private var standardBlockViews: [UUID: NSView] = [:]
    private var translationSourceRoleView: NSImageView?
    private var translationTargetRoleView: NSImageView?
    private var translationSourceChipView: TranslationRailChipView?
    private var translationTargetRails: [Int: TranslationTargetRail] = [:]
    private var renderedTranslationTargetRowKeys: [Int] = []
    private var renderedIndependentOutputRows = false
    private var renderedShowsSourceRail = true
    private var translationTargetChipViews: [UUID: TranslationRailChipView] = [:]
    private var translationMessageView: TranslationRailMessageView?
    private let translationPagerView = TranslationRailPagerView(frame: .zero)
    private var translationLoadingActive = false
    private var lastRenderSignature: RenderSignature?
    private var contentShielded = false
    private var trailingActionExclusionWidth: CGFloat = 0
    /// Auto-send dims chips in place through `standardBlockViews`; re-rendering
    /// ten times a second just to change an alpha would fight the caret, the
    /// scroll position, and the preedit projection.
    private var autoSendFade: [UUID: Double] = [:]
    private var sourceTrailingActionExclusionWidth: CGFloat = 0
    private var enterHoldProgress: CGFloat?
    private(set) var renderPassCount = 0
    private(set) var renderedSelectedStandardBlockCount = 0
    private(set) var renderedTranslationSourceSelected = false
    private(set) var renderedAlternativeCount = 0
    private(set) var renderedAlternativeIndex = 0
    private(set) var renderedInputPlaceholderVisible = false
    var renderedLeadingInputControlCount: Int { 0 }
    var renderedBlockCount: Int { renderedBlockIDs.count }
    var renderedInputCaretVisible: Bool {
        caretView.superview === chipRow
            || caretView.superview === translationSourceRow
    }
    var renderedTranslationTargetViewIdentities: [ObjectIdentifier] {
        renderedBlockIDs.compactMap {
            translationTargetChipViews[$0].map(ObjectIdentifier.init)
        }
    }
    var renderedTranslationTargetOpacities: [UUID: CGFloat] {
        translationTargetChipViews.mapValues(\.alphaValue)
    }
    var renderedTranslationRetainedTailStarts: [UUID: Int] {
        Dictionary(uniqueKeysWithValues: translationTargetChipViews.compactMap { id, chip in
            chip.renderedRetainedTailStart.map { (id, $0) }
        })
    }
    /// Status placement, for assertions. A flow item cannot be distinguished
    /// from an overlay by reading text alone, and placement is the whole point
    /// of the change.
    struct RenderedStatusPlacement: Equatable {
        let texts: [String]
        let isTrailingOverlay: Bool
        let overlapsContent: Bool
        /// Distance from the status's leading edge to the box's leading edge.
        /// A left-aligned status reports ~0; a trailing one reports the width
        /// it left clear.
        let leadingClearance: CGFloat
    }

    var renderedStatusPlacement: RenderedStatusPlacement? {
        guard let key = renderedTranslationTargetRowKeys.sorted().last,
              let rail = translationTargetRails[key] else { return nil }
        let overlay = rail.statusOverlay
        guard !overlay.isHidden, overlay.superview != nil else { return nil }
        // Geometry is the assertion here, so the whole subtree must settle
        // first; a rail measured before layout reports a zero-width box.
        layoutSubtreeIfNeeded()
        rail.scroll.layoutSubtreeIfNeeded()
        func collect(_ view: NSView) -> [String] {
            let own = (view as? NSTextField).map { [$0.stringValue] } ?? []
            return own + view.subviews.flatMap(collect)
        }
        let frame = overlay.convert(overlay.bounds, to: rail.scroll)
        let trailingGap = rail.scroll.bounds.maxX - frame.maxX
        return RenderedStatusPlacement(
            texts: collect(overlay).filter { !$0.isEmpty },
            isTrailingOverlay: trailingGap < frame.minX,
            overlapsContent: rail.row.arrangedSubviews.contains {
                $0 !== rail.trailingSpacer
                    && $0.convert($0.bounds, to: rail.scroll).maxX > frame.minX
            },
            leadingClearance: frame.minX
        )
    }

    /// Shows or hides the composing field. Focus is the caller's to move: the
    /// panel has to be key first, and only the controller knows whether it is.
    func setComposingFieldEnabled(_ enabled: Bool) {
        guard composingFieldEnabled != enabled else { return }
        composingFieldEnabled = enabled
        composingField.isHidden = !enabled
        if !enabled {
            composingField.stringValue = ""
            (composingField.superview as? NSStackView)?
                .removeArrangedSubview(composingField)
            composingField.removeFromSuperview()
            syncComposingFieldRowLayout()
        }
        needsLayout = true
    }

    /// Lets the field fill whichever row holds it: the translation source
    /// row, or the Default rail's block row.
    private func syncComposingFieldRowLayout() {
        let host = composingField.superview
        sourceRowComposingFieldRules.sync(fieldHost: host)
        standardRowComposingFieldRules.sync(fieldHost: host)
    }

    /// Moving the field between rails takes it out of the window, which ends
    /// editing. Taking first responder back selects the whole field, so the
    /// caret goes back to the end: the next keystroke continues the phrase
    /// instead of replacing it.
    private func restoreComposingFieldFocus(ifHeld held: Bool) {
        guard held, !composingFieldHasFocus,
              let window, composingField.window === window,
              window.makeFirstResponder(composingField),
              let editor = composingField.currentEditor() else { return }
        let end = (editor.string as NSString).length
        editor.selectedRange = NSRange(location: end, length: 0)
    }

    @discardableResult
    func focusComposingField() -> Bool {
        guard composingFieldEnabled, let window, window.isKeyWindow else {
            return false
        }
        return window.makeFirstResponder(composingField)
    }

    fileprivate var composingFieldControl: NSControl { composingField }

    fileprivate func clearComposingField() {
        composingField.stringValue = ""
    }

    /// True while the field owns first responder. A field editor stands in
    /// for the field once editing starts, so the responder is not the field
    /// itself and a naive comparison would report focus lost on every
    /// keystroke.
    var composingFieldHasFocus: Bool {
        guard composingFieldEnabled, let window else { return false }
        guard let responder = window.firstResponder else { return false }
        if responder === composingField { return true }
        return (responder as? NSTextView)?.delegate === composingField
    }

    /// Places the field without a full model render, so focus behaviour can
    /// be asserted on its own.
    func renderStandaloneFieldForPreview() {
        guard composingFieldEnabled,
              composingField.superview !== chipRow else { return }
        chipRow.addArrangedSubview(composingField)
        syncComposingFieldRowLayout()
        layoutSubtreeIfNeeded()
    }

    var renderedComposingFieldVisible: Bool { !composingField.isHidden }
    var renderedComposingText: String { composingField.stringValue }

    fileprivate func composingFieldCommitted() {
        let text = composingField.stringValue
        guard !text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
            return
        }
        composingField.stringValue = ""
        onComposingFieldCommit?(text)
    }

    var isEnterHoldProgressVisible: Bool { enterHoldProgress != nil }
    var renderedTextFragments: [String] {
        func collect(_ view: NSView) -> [String] {
            let own = (view as? NSTextField).map { [$0.stringValue] } ?? []
            return own + view.subviews.flatMap(collect)
        }
        // Status text is pinned beside the row rather than inside it, but it
        // is still text the box is showing, so it belongs in this inventory.
        return collect(chipRow)
            + (renderedShowsSourceRail ? collect(translationSourceRow) : [])
            + renderedTranslationTargetRowKeys.flatMap { key -> [String] in
                guard let rail = translationTargetRails[key] else { return [] }
                return collect(rail.row)
                    + (rail.statusOverlay.isHidden
                        ? []
                        : collect(rail.statusOverlay))
            }
    }

    var renderedTargetStatusDescriptions: [String] {
        renderedTranslationTargetRowKeys.flatMap { key -> [String] in
            guard let rail = translationTargetRails[key] else { return [] }
            // The loading indicator flows in the row; other status overlays it.
            let inRow = loadingIndicator.superview === rail.row
                ? [loadingIndicator.toolTip].compactMap { $0 } : []
            guard !rail.statusOverlay.isHidden else { return inRow }
            return inRow + rail.statusOverlay.arrangedSubviews.compactMap(\.toolTip)
        }
    }

    var preferredHeight: CGFloat {
        if translationContainer.isHidden { return Self.standardPreferredHeight }
        if renderedIndependentOutputRows,
           renderedTranslationTargetRowKeys.count == 2,
           !renderedShowsSourceRail {
            return Self.translationPreferredHeight
        }
        return Self.translationPreferredHeight(
                targetRows: renderedTranslationTargetRowKeys.count,
                showsSourceRail: renderedShowsSourceRail
            )
    }

    var usesStackedTranslationLayout: Bool { !translationContainer.isHidden }
    var translationRailCount: Int {
        usesStackedTranslationLayout
            ? (renderedShowsSourceRail ? 1 : 0)
                + renderedTranslationTargetRowKeys.count
            : 0
    }
    var renderedTranslationTargetRowCount: Int {
        usesStackedTranslationLayout ? renderedTranslationTargetRowKeys.count : 0
    }
    var renderedIndependentCopyButtonCount: Int {
        renderedTranslationTargetRowKeys.filter { key in
            guard let rail = translationTargetRails[key] else { return false }
            return rail.copyButton.superview === rail.statusOverlay
                && !rail.statusOverlay.isHidden
        }.count
    }

    func triggerIndependentCopyForSmoke(rowKey: Int) -> Bool {
        guard let rail = translationTargetRails[rowKey],
              rail.copyButton.superview === rail.statusOverlay,
              rail.onCopy != nil else { return false }
        rail.copyButton.performClick(nil)
        return true
    }
    var translationLayoutProbe: BufferTranslationRailLayoutProbe {
        let source = BufferTranslationRailLayoutProbe.Rail(
            key: nil,
            viewportFrame: translationSourceScroll.convert(
                translationSourceScroll.bounds,
                to: self
            ),
            viewportHeight: translationSourceScroll.contentSize.height,
            documentHeight: translationSourceRow.frame.height
        )
        let targets = renderedTranslationTargetRowKeys.compactMap { key in
            translationTargetRails[key].map { rail in
                BufferTranslationRailLayoutProbe.Rail(
                    key: key,
                    viewportFrame: rail.scroll.convert(
                        rail.scroll.bounds,
                        to: self
                    ),
                    viewportHeight: rail.scroll.contentSize.height,
                    documentHeight: rail.row.frame.height
                )
            }
        }
        return BufferTranslationRailLayoutProbe(
            boundsHeight: bounds.height,
            containerHeight: translationContainer.bounds.height,
            rails: (renderedShowsSourceRail ? [source] : []) + targets
        )
    }

    /// Screen-space caret for the logical Buffer input surface. Callers must
    /// still validate the exact FocusToken before and after reading it; this
    /// view intentionally knows nothing about IMK clients or delivery rights.
    var inputCaretScreenRect: NSRect? {
        guard let window,
              window.isVisible,
              window.isOnActiveSpace,
              !contentShielded,
              BufferModel.shared.active else { return nil }

        let scroll: NSScrollView
        let row: NSStackView
        if translationContainer.isHidden {
            guard !normalRailContainer.isHidden else { return nil }
            scroll = chipScroll
            row = chipRow
        } else {
            guard renderedShowsSourceRail,
                  !translationSourceScroll.isHidden else { return nil }
            scroll = translationSourceScroll
            row = translationSourceRow
        }

        let caretRectInSelf: NSRect
        let caretRectInClip: NSRect
        if !preeditView.renderedText.isEmpty {
            guard preeditView.superview === row,
                  let localRect = preeditView.caretRect(convertedTo: self),
                  let clipRect = preeditView.caretRect(convertedTo: scroll.contentView) else {
                return nil
            }
            caretRectInSelf = localRect
            caretRectInClip = clipRect
        } else {
            guard caretView.superview === row else { return nil }
            caretRectInSelf = caretView.convert(caretView.bounds, to: self)
            caretRectInClip = caretView.convert(caretView.bounds, to: scroll.contentView)
        }
        guard scroll.contentView.bounds.intersects(caretRectInClip) else { return nil }
        return window.convertToScreen(convert(caretRectInSelf, to: nil))
    }

    static func inlineCompositionSnapshotForSmoke(
        text: String,
        cursorPosUTF8: Int
    ) -> BufferInlineCompositionSnapshot {
        let preedit = BufferInlinePreeditView(frame: .zero)
        let host = NSView(frame: NSRect(x: 0, y: 0, width: 480, height: 24))
        host.addSubview(preedit)
        NSLayoutConstraint.activate([
            preedit.leadingAnchor.constraint(equalTo: host.leadingAnchor),
            preedit.centerYAnchor.constraint(equalTo: host.centerYAnchor),
        ])
        preedit.update(text: text, cursorPosUTF8: cursorPosUTF8)
        host.layoutSubtreeIfNeeded()
        let caret = preedit.caretRect(convertedTo: preedit)
        return BufferInlineCompositionSnapshot(
            renderedText: preedit.renderedText,
            renderedPrefix: preedit.renderedPrefix,
            renderedSuffix: preedit.renderedSuffix,
            caretBetweenRuns: caret.map {
                $0.minX >= 0 && $0.maxX <= preedit.bounds.maxX + 0.5
            } ?? false,
            height: preedit.frame.height
        )
    }

    /// Lays out ordinary and result blocks, plain and selected, exactly as a
    /// rail renders them, and reports how each one is marked.
    static func blockUnderlineSnapshotForSmoke() -> BufferBlockUnderlineSnapshot {
        let view = BufferInlineView(frame: .zero)
        let block = BufferModel.Block(text: "缓冲块")
        let plainResult = TranslationRailChipView(target: true)
        plainResult.update(text: "Result", stale: false)
        let selectedResult = TranslationRailChipView(target: true)
        selectedResult.update(text: "Result", ordinal: 1, selected: true, stale: false)
        let blocks = [
            view.chip(for: block, index: 0),
            view.chip(for: block, index: 1, selected: true),
            plainResult,
            selectedResult,
        ]
        let host = NSView(frame: NSRect(x: 0, y: 0, width: 480, height: 40))
        for box in blocks {
            host.addSubview(box)
            box.translatesAutoresizingMaskIntoConstraints = false
            NSLayoutConstraint.activate([
                box.leadingAnchor.constraint(equalTo: host.leadingAnchor),
                box.centerYAnchor.constraint(equalTo: host.centerYAnchor),
            ])
        }
        host.layoutSubtreeIfNeeded()
        let underlines = blocks.map { box in
            box.subviews.first { $0 is BlockUnderlineView }
        }
        return BufferBlockUnderlineSnapshot(
            bubbleFree: blocks.map { box in
                box.layer?.backgroundColor == nil
                    && (box.layer?.cornerRadius ?? 0) == 0
                    && (box.layer?.borderWidth ?? 0) == 0
            },
            underlineAlongBottom: zip(blocks, underlines).map { box, underline in
                guard let underline else { return false }
                return underline.frame.minY == box.bounds.minY
                    && underline.frame.width == box.bounds.width
                    && box.bounds.width > 0
            },
            textClearsUnderline: zip(blocks, underlines).map { box, underline in
                guard let underline else { return false }
                return box.subviews
                    .filter { !($0 is BlockUnderlineView) }
                    .allSatisfy { $0.frame.minY >= underline.frame.maxY }
            },
            thickness: underlines.map { $0?.frame.height ?? 0 },
            accent: underlines.map {
                $0?.layer?.backgroundColor == RimeUI.accentSecondary.cgColor
            }
        )
    }

    static func derivedInlineCompositionSnapshotForSmoke()
        -> BufferDerivedInlineCompositionSnapshot {
        let view = BufferInlineView(frame: .zero)
        let host = NSView(frame: NSRect(x: 0, y: 0, width: 420, height: 68))
        host.addSubview(view)
        NSLayoutConstraint.activate([
            view.leadingAnchor.constraint(equalTo: host.leadingAnchor),
            view.trailingAnchor.constraint(equalTo: host.trailingAnchor),
            view.topAnchor.constraint(equalTo: host.topAnchor),
            view.bottomAnchor.constraint(equalTo: host.bottomAnchor),
        ])
        host.layoutSubtreeIfNeeded()
        let snapshot = TranslationRailSnapshot(
            sourceText: "",
            showsSourceRail: true,
            outputBlocks: [
                TranslationOutputBlock(id: UUID(), text: "上一轮结果"),
            ],
            phase: .ready
        )
        _ = view.renderTranslationForPreview(
            snapshot,
            active: true,
            preedit: "zhong'jian",
            preeditCursorPosUTF8: 5,
            presentationStyle: .singleExchange
        )
        host.layoutSubtreeIfNeeded()
        view.layoutSubtreeIfNeeded()
        let caretInClip = view.preeditView.caretRect(
            convertedTo: view.translationSourceScroll.contentView
        )
        return BufferDerivedInlineCompositionSnapshot(
            renderedText: view.preeditView.renderedText,
            sourceRailVisible: view.renderedShowsSourceRail
                && !view.translationSourceScroll.isHidden,
            attachedToSourceRail: view.preeditView.superview
                === view.translationSourceRow,
            placeholderAbsent: view.translationSourceEmptyLabel.superview
                !== view.translationSourceRow,
            caretVisibleInSourceClip: caretInClip.map {
                view.translationSourceScroll.contentView.bounds.intersects($0)
            } ?? false
        )
    }

    static func runNoLeadingControlProbe() -> Bool {
        let host = NSView(frame: NSRect(x: 0, y: 0, width: 520, height: 50))
        let view = BufferInlineView(
            frame: NSRect(x: 37, y: 8, width: 460, height: 34)
        )
        host.addSubview(view)
        NSLayoutConstraint.activate([
            view.leadingAnchor.constraint(equalTo: host.leadingAnchor, constant: 37),
            view.trailingAnchor.constraint(equalTo: host.trailingAnchor, constant: -23),
            view.topAnchor.constraint(equalTo: host.topAnchor, constant: 8),
            view.bottomAnchor.constraint(equalTo: host.bottomAnchor, constant: -8),
        ])
        host.layoutSubtreeIfNeeded()
        _ = view.renderStandardForPreview()
        host.layoutSubtreeIfNeeded()
        view.layoutSubtreeIfNeeded()
        let ordinaryRailPoint = NSPoint(
            x: view.bounds.minX + 12,
            y: view.bounds.midY
        )
        let acceptsRail = view.shouldAttemptLogicalRailClick(at: ordinaryRailPoint)
        let standardHasNoLeadingControl = !view.chipRow.arrangedSubviews.contains {
            $0 is NSButton
        }

        let outputID = UUID()
        _ = view.renderTranslationForPreview(
            TranslationRailSnapshot(
                sourceText: "source chip remains a rail capture target",
                outputBlocks: [
                    TranslationOutputBlock(
                        id: outputID,
                        text: "interactive target chip"
                    ),
                ],
                phase: .ready
            )
        )
        host.layoutSubtreeIfNeeded()
        view.layoutSubtreeIfNeeded()
        let sourceHasNoLeadingControl = !view.translationSourceRow
            .arrangedSubviews.contains { $0 is NSButton }
        let targetHasNoLeadingControl = view.translationTargetRails.values.allSatisfy {
            !$0.row.arrangedSubviews.contains { $0 is NSButton }
        }
        let sourceChipAccepted: Bool
        if let sourceChip = view.translationSourceChipView {
            let rect = sourceChip.convert(sourceChip.bounds, to: view)
            sourceChipAccepted = view.shouldAttemptLogicalRailClick(
                at: NSPoint(x: rect.midX, y: rect.midY)
            )
        } else {
            sourceChipAccepted = false
        }
        let interactiveChip = TranslationRailChipView(target: true)
        interactiveChip.translatesAutoresizingMaskIntoConstraints = true
        interactiveChip.frame = NSRect(x: 180, y: 7, width: 160, height: 20)
        interactiveChip.update(
            text: "interactive target chip",
            stale: false,
            activationHandler: {}
        )
        view.addSubview(interactiveChip, positioned: .above, relativeTo: nil)
        let targetChipExcluded = !view.shouldAttemptLogicalRailClick(
            at: NSPoint(
                x: interactiveChip.frame.midX,
                y: interactiveChip.frame.midY
            )
        )
        interactiveChip.removeFromSuperview()
        let passed = view.renderedLeadingInputControlCount == 0
            && standardHasNoLeadingControl
            && sourceHasNoLeadingControl
            && targetHasNoLeadingControl
            && acceptsRail
            && sourceChipAccepted
            && targetChipExcluded
        if !passed {
            print(
                "FAILED: buffer rail must have no leading control",
                "standard=\(standardHasNoLeadingControl)",
                "source=\(sourceHasNoLeadingControl)",
                "target=\(targetHasNoLeadingControl)",
                "rail=\(acceptsRail)",
                "sourceClick=\(sourceChipAccepted)",
                "targetClick=\(targetChipExcluded)"
            )
        }
        return passed
    }

    static func runTrailingActionExclusionProbe() -> Bool {
        let host = NSView(frame: NSRect(x: 0, y: 0, width: 520, height: 80))
        let view = BufferInlineView(
            frame: NSRect(x: 8, y: 8, width: 504, height: 64)
        )
        host.addSubview(view)
        NSLayoutConstraint.activate([
            view.leadingAnchor.constraint(equalTo: host.leadingAnchor, constant: 8),
            view.trailingAnchor.constraint(equalTo: host.trailingAnchor, constant: -8),
            view.topAnchor.constraint(equalTo: host.topAnchor, constant: 8),
            view.bottomAnchor.constraint(equalTo: host.bottomAnchor, constant: -8),
        ])
        host.layoutSubtreeIfNeeded()
        let longPreedit = String(repeating: "buffer-tail-", count: 32)
        _ = view.renderStandardForPreview(
            preedit: longPreedit,
            preeditCursorPosUTF8: longPreedit.utf8.count
        )
        host.layoutSubtreeIfNeeded()
        view.layoutSubtreeIfNeeded()
        let railWidthBefore = view.bounds.width
        let standardScrollWidthBefore = view.chipScroll.frame.width
        let requestedWidth: CGFloat = 92
        let expectedClearance = requestedWidth
            + BufferInlineMetrics.trailingActionSafetyGap
        view.setTrailingActionExclusion(width: requestedWidth)
        host.layoutSubtreeIfNeeded()
        view.layoutSubtreeIfNeeded()
        let standardStable = abs(view.bounds.width - railWidthBefore) < 0.5
            && abs(view.chipScroll.frame.width - standardScrollWidthBefore) < 0.5
            && abs(view.standardTrailingClearanceConstraint.constant
                - expectedClearance) < 0.5
        let standardCaretClearsOverlay: Bool
        if let caret = view.preeditView.caretRect(
            convertedTo: view.chipScroll.contentView
        ) {
            let safeVisibleMaxX = view.chipScroll.contentView.bounds.maxX
                - expectedClearance
            standardCaretClearsOverlay = caret.minX
                    >= view.chipScroll.contentView.bounds.minX - 1
                && caret.maxX <= safeVisibleMaxX + 1
        } else {
            standardCaretClearsOverlay = false
        }

        _ = view.renderTranslationForPreview(
            TranslationRailSnapshot(
                sourceText: "原文",
                outputBlocks: [
                    TranslationOutputBlock(id: UUID(), text: "translated result"),
                ],
                phase: .ready
            )
        )
        host.layoutSubtreeIfNeeded()
        view.layoutSubtreeIfNeeded()
        guard let rail = view.translationTargetRails.values.first else {
            print("FAILED: trailing action exclusion missing target rail")
            return false
        }
        let targetStable = abs(view.bounds.width - railWidthBefore) < 0.5
            && view.sourceTrailingClearanceConstraint.constant == 0
            && rail.trailingSpacer === rail.row.arrangedSubviews.last
            && rail.trailingSpacer.frame.width + 0.5 >= expectedClearance
            && !rail.row.arrangedSubviews.contains(where: { $0 is NSButton })
        // A split source/target layout carries its own source-row overlay; its
        // clearance is independent of the target one and must not resize either
        // rail.
        let sourceOverlayWidth: CGFloat = 22
        let expectedSourceClearance = sourceOverlayWidth
            + BufferInlineMetrics.trailingActionSafetyGap
        view.setSourceTrailingActionExclusion(width: sourceOverlayWidth)
        host.layoutSubtreeIfNeeded()
        view.layoutSubtreeIfNeeded()
        let sourceRowStable = abs(view.bounds.width - railWidthBefore) < 0.5
            && abs(view.sourceTrailingClearanceConstraint.constant
                - expectedSourceClearance) < 0.5
            && rail.trailingSpacer.frame.width + 0.5 >= expectedClearance

        let passed = standardStable && standardCaretClearsOverlay && targetStable
            && sourceRowStable
        if !passed {
            print(
                "FAILED: trailing action exclusion must not shrink rail",
                "standard=\(standardStable)",
                "caretClear=\(standardCaretClearsOverlay)",
                "target=\(targetStable)",
                "sourceRow=\(sourceRowStable)",
                "sourceClearance=\(view.sourceTrailingClearanceConstraint.constant)",
                "expectedSource=\(expectedSourceClearance)",
                "clearance=\(rail.trailingSpacer.frame.width)",
                "expected=\(expectedClearance)"
            )
        }
        return passed
    }

    /// Under another input method the composing field is where the user
    /// types. In a live-translation source rail it used to follow the source
    /// placeholder with no width of its own, so typing showed in a sliver
    /// about one character wide.
    /// Long rail content must stay scrollable to its end, and the output
    /// rail's single loading indicator must flow in the row (left when the
    /// row is empty, right after the newest result otherwise) rather than
    /// float over the result on a backing plate.
    static func runLongRailAndLoadingProbe() -> Bool {
        let host = NSView(frame: NSRect(x: 0, y: 0, width: 520, height: 80))
        let view = BufferInlineView(
            frame: NSRect(x: 8, y: 8, width: 504, height: 64)
        )
        host.addSubview(view)
        NSLayoutConstraint.activate([
            view.leadingAnchor.constraint(equalTo: host.leadingAnchor, constant: 8),
            view.trailingAnchor.constraint(equalTo: host.trailingAnchor, constant: -8),
            view.topAnchor.constraint(equalTo: host.topAnchor, constant: 8),
            view.bottomAnchor.constraint(equalTo: host.bottomAnchor, constant: -8),
        ])
        host.layoutSubtreeIfNeeded()
        func settle() {
            host.layoutSubtreeIfNeeded()
            view.layoutSubtreeIfNeeded()
            view.updateTranslationDocumentSizes()
        }
        func endVisible(_ row: NSView, in scroll: NSScrollView) -> Bool {
            row.frame.width > scroll.contentSize.width + 1
                && scroll.contentView.bounds.maxX + 1 >= row.frame.width
        }

        // About 300 CJK characters: well past the rail and past the old
        // per-chip caps (1200pt source, 900pt target).
        let longText = String(repeating: "长段原文继续输入", count: 38)
        _ = view.renderTranslationForPreview(
            TranslationRailSnapshot(
                sourceText: longText,
                outputBlocks: [TranslationOutputBlock(id: UUID(), text: longText)],
                phase: .translating
            )
        )
        settle()
        view.scrollTranslationRails(for: .translating)
        let sourceFits = view.translationSourceChipView?.renderedTextFits == true
        let sourceScrollsToEnd = endVisible(view.translationSourceRow,
                                            in: view.translationSourceScroll)
        let targetChip = view.translationTargetChipViews.values.first
        let targetFits = targetChip?.renderedTextFits == true
        let targetRail = view.translationTargetRails.values.first
        let targetScrollsToEnd = targetRail.map {
            endVisible($0.row, in: $0.scroll)
        } ?? false

        // Waiting for the first result: the indicator leads the empty row.
        _ = view.renderTranslationForPreview(
            TranslationRailSnapshot(sourceText: "原文", outputBlocks: [],
                                    phase: .translating)
        )
        settle()
        let emptyRail = view.translationTargetRails.values.first
        let emptyLeads = emptyRail.map {
            view.loadingIndicator.superview === $0.row
                && $0.row.arrangedSubviews.first === view.loadingIndicator
                && $0.statusOverlay.isHidden
        } ?? false

        // Updating existing results: it follows the newest chip and never
        // overlaps a result, and no plate is drawn over the row.
        _ = view.renderTranslationForPreview(
            TranslationRailSnapshot(
                sourceText: "原文",
                outputBlocks: [
                    TranslationOutputBlock(id: UUID(), text: "first result"),
                    TranslationOutputBlock(id: UUID(), text: "second result"),
                ],
                phase: .translating
            )
        )
        settle()
        let updatingRail = view.translationTargetRails.values.first
        let updatingFollows: Bool
        if let rail = updatingRail,
           let index = rail.row.arrangedSubviews.firstIndex(of: view.loadingIndicator),
           index > 0 {
            let chips = rail.row.arrangedSubviews.filter { $0 is TranslationRailChipView }
            let indicatorFrame = view.loadingIndicator.frame
            updatingFollows = rail.row.arrangedSubviews[index - 1] === chips.last
                && !chips.contains { $0.frame.intersects(indicatorFrame) }
                && rail.statusOverlay.isHidden
        } else {
            updatingFollows = false
        }

        let passed = sourceFits && sourceScrollsToEnd && targetFits
            && targetScrollsToEnd && emptyLeads && updatingFollows
        if !passed {
            print(
                "FAILED: buffer long rail scroll and loading indicator",
                "sourceFits=\(sourceFits)",
                "sourceEnd=\(sourceScrollsToEnd)",
                "targetFits=\(targetFits)",
                "targetEnd=\(targetScrollsToEnd)",
                "emptyLeads=\(emptyLeads)",
                "updatingFollows=\(updatingFollows)"
            )
        }
        return passed
    }

    static func runComposingFieldSourceRowProbe() -> Bool {
        let host = NSView(frame: NSRect(x: 0, y: 0, width: 520, height: 80))
        let view = BufferInlineView(
            frame: NSRect(x: 8, y: 8, width: 504, height: 64)
        )
        host.addSubview(view)
        NSLayoutConstraint.activate([
            view.leadingAnchor.constraint(equalTo: host.leadingAnchor, constant: 8),
            view.trailingAnchor.constraint(equalTo: host.trailingAnchor, constant: -8),
            view.topAnchor.constraint(equalTo: host.topAnchor, constant: 8),
            view.bottomAnchor.constraint(equalTo: host.bottomAnchor, constant: -8),
        ])
        host.layoutSubtreeIfNeeded()
        let field = view.composingField
        let row = view.translationSourceRow
        let clip = view.translationSourceScroll.contentView
        let minimum = BufferInlineMetrics.composingFieldMinimumWidth
        let safetyGap = BufferInlineMetrics.trailingActionSafetyGap
        var failures: [String] = []

        func settle() {
            host.layoutSubtreeIfNeeded()
            view.layoutSubtreeIfNeeded()
        }
        // No IMK capture exists under another input method, so the logical
        // Buffer input is inactive while the field holds the caret.
        func render(source: String, output: Bool) {
            _ = view.renderTranslationForPreview(
                TranslationRailSnapshot(
                    sourceText: source,
                    outputBlocks: output
                        ? [TranslationOutputBlock(id: UUID(), text: "translated result")]
                        : [],
                    phase: output ? .ready : .idle
                ),
                active: false
            )
            settle()
        }
        // The field replaces the placeholder, follows any source content, and
        // ends where the visible rail does, less the spacer's clearance. It is
        // fully on screen and never narrower than its minimum.
        func checkFills(_ label: String, clearance: CGFloat) {
            let arranged = row.arrangedSubviews
            guard field.superview === row,
                  arranged.count >= 2,
                  arranged[arranged.count - 1] === view.translationSourceSpacer,
                  arranged[arranged.count - 2] === field,
                  view.translationSourceEmptyLabel.superview !== row,
                  !view.renderedInputPlaceholderVisible else {
                failures.append("\(label): placement")
                return
            }
            let box = row.convert(field.alignmentRect(forFrame: field.frame), to: clip)
            let visible = clip.bounds.intersection(box).width
            let trailingGap = clip.bounds.maxX - box.maxX
            let expectedGap = row.spacing + clearance
            if box.width < minimum - 0.5
                || visible < box.width - 0.5
                || abs(trailingGap - expectedGap) > 1 {
                failures.append(
                    "\(label): width=\(box.width) visible=\(visible) "
                        + "gap=\(trailingGap) expected=\(expectedGap)"
                )
            }
        }

        if BufferInputPlaceholderRules.shouldShow(
            contentIsEmpty: true, preeditIsEmpty: true, inputActive: false,
            composingFieldShown: true
        ) || !BufferInputPlaceholderRules.shouldShow(
            contentIsEmpty: true, preeditIsEmpty: true, inputActive: false
        ) {
            failures.append("placeholder rule")
        }

        view.setComposingFieldEnabled(true)
        render(source: "", output: false)
        checkFills("empty source", clearance: 0)
        // A lone source rail owns the action overlay's clearance.
        view.setTrailingActionExclusion(width: 28)
        settle()
        checkFills("empty source beside the actions", clearance: 28 + safetyGap)
        view.setTrailingActionExclusion(width: 0)

        render(source: "原文", output: true)
        checkFills("short source", clearance: 0)
        view.setSourceTrailingActionExclusion(width: 22)
        settle()
        checkFills("short source beside its overlay", clearance: 22 + safetyGap)
        view.setSourceTrailingActionExclusion(width: 0)

        // Source wider than the rail scrolls; the field keeps its minimum at
        // the visible end instead of being squeezed to nothing.
        render(source: String(repeating: "很长的原文", count: 40), output: true)
        checkFills("source wider than the rail", clearance: 0)
        if row.frame.width <= clip.bounds.width + 0.5 {
            failures.append("long source did not overflow the rail")
        }

        // Without the field (RIMES owns the keyboard) the rail is unchanged:
        // the placeholder returns and the row rules are off.
        view.setComposingFieldEnabled(false)
        render(source: "", output: false)
        if field.superview != nil
            || view.translationSourceEmptyLabel.superview !== row
            || !view.renderedInputPlaceholderVisible
            || view.sourceRowComposingFieldRules.isActive {
            failures.append("rail without the field changed")
        }

        // Switching input method changes only the field, so the refresh that
        // follows must still render it rather than skip an unchanged rail.
        let unchanged = TranslationRailSnapshot(
            sourceText: "", outputBlocks: [], phase: .idle
        )
        _ = view.refresh(shielded: false, translationSnapshot: unchanged)
        view.setComposingFieldEnabled(true)
        _ = view.refresh(shielded: false, translationSnapshot: unchanged)
        settle()
        if field.superview !== row {
            failures.append("enabling the field did not re-render the rail")
        }
        view.setComposingFieldEnabled(false)

        if !failures.isEmpty {
            print(
                "FAILED: composing field must fill the source rail:",
                failures.joined(separator: "; ")
            )
        }
        return failures.isEmpty
    }

    /// Under another input method with no plug-in selected, the Default rail
    /// is the only place to type, and it never hosted the composing field:
    /// focus went to a field that was in no window.
    static func runComposingFieldDefaultRailProbe() -> Bool {
        let model = BufferModel.shared
        let oldEnabled = model.enabled
        let oldOnChange = model.onChange
        model.onChange = nil
        model.discardForPrivacy()
        // No IMK capture exists under another input method, so the logical
        // Buffer input is inactive while the field holds the caret.
        model.enabled = false
        defer {
            model.discardForPrivacy()
            model.enabled = oldEnabled
            model.onChange = oldOnChange
        }
        let local = Origin.localInput(inputSourceID: "com.apple.inputmethod.SCIM")

        // First responder needs a window, not a key or visible one, so this
        // one is never ordered in.
        _ = NSApplication.shared
        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 520, height: 48),
            styleMask: [.borderless],
            backing: .buffered,
            defer: true
        )
        let host = NSView(frame: NSRect(x: 0, y: 0, width: 520, height: 48))
        window.contentView = host
        let view = BufferInlineView(
            frame: NSRect(x: 8, y: 8, width: 504, height: 32)
        )
        host.addSubview(view)
        NSLayoutConstraint.activate([
            view.leadingAnchor.constraint(equalTo: host.leadingAnchor, constant: 8),
            view.trailingAnchor.constraint(equalTo: host.trailingAnchor, constant: -8),
            view.topAnchor.constraint(equalTo: host.topAnchor, constant: 8),
            view.bottomAnchor.constraint(equalTo: host.bottomAnchor, constant: -8),
        ])
        host.layoutSubtreeIfNeeded()
        let field = view.composingField
        let row = view.chipRow
        let clip = view.chipScroll.contentView
        let minimum = BufferInlineMetrics.composingFieldMinimumWidth
        let safetyGap = BufferInlineMetrics.trailingActionSafetyGap
        var failures: [String] = []
        func report() -> Bool {
            if !failures.isEmpty {
                print(
                    "FAILED: composing field must fill the Default rail:",
                    failures.joined(separator: "; ")
                )
            }
            return failures.isEmpty
        }

        func settle() {
            host.layoutSubtreeIfNeeded()
            view.layoutSubtreeIfNeeded()
        }
        func render() {
            _ = view.renderStandardForPreview()
            settle()
        }
        /// In row coordinates, where clicks are mapped.
        func blockFrame(_ index: Int) -> NSRect? {
            view.standardBlockViews[model.blocks[index].id]?.frame
        }
        func blockWidths() -> [CGFloat] {
            model.blocks.indices.compactMap { blockFrame($0)?.width }
        }
        func pointInView(_ rowX: CGFloat) -> NSPoint {
            view.convert(NSPoint(x: rowX, y: row.bounds.midY), from: row)
        }
        // The field stands in the gap the next phrase lands in, replaces the
        // placeholder, is entirely on screen and never below its minimum.
        // With `trailingGap`, it is the row's last item and ends where the
        // visible rail does, less the spacing and the overlay clearance.
        func checkField(_ label: String, gap: Int, trailingGap: CGFloat? = nil) {
            let arranged = row.arrangedSubviews
            guard field.superview === row,
                  arranged.firstIndex(where: { $0 === field }) == gap,
                  arranged.last === view.leadingSpacer,
                  view.emptyLabel.superview !== row,
                  !view.renderedInputPlaceholderVisible,
                  view.standardRowComposingFieldRules.isActive else {
                failures.append("\(label): placement")
                return
            }
            let box = row.convert(field.alignmentRect(forFrame: field.frame), to: clip)
            let visible = clip.bounds.intersection(box).width
            let measuredGap = clip.bounds.maxX - box.maxX
            let gapMismatch = trailingGap.map { abs(measuredGap - $0) > 1 } ?? false
            if box.width < minimum - 0.5 || visible < box.width - 0.5 || gapMismatch {
                failures.append(
                    "\(label): width=\(box.width) visible=\(visible) "
                        + "gap=\(measuredGap) expected=\(trailingGap ?? -1)"
                )
            }
        }

        // RIMES owns the keyboard: the Default rail is unchanged.
        render()
        guard field.superview == nil,
              view.emptyLabel.superview === row,
              view.renderedInputPlaceholderVisible,
              !view.standardRowComposingFieldRules.isActive else {
            failures.append("rail without the field changed")
            return report()
        }

        // Switching input method changes nothing else, so this render must
        // not be skipped as unchanged. The field fills the empty rail.
        view.setComposingFieldEnabled(true)
        render()
        checkField("empty rail", gap: 0, trailingGap: row.spacing)
        view.setTrailingActionExclusion(width: 28)
        settle()
        checkField("empty rail beside the actions", gap: 0,
                   trailingGap: row.spacing + 28 + safetyGap)
        view.setTrailingActionExclusion(width: 0)

        // Blocks keep their own widths; the field takes what is left.
        view.setComposingFieldEnabled(false)
        model.append("你好", origin: local)
        model.append("世界", origin: local)
        render()
        let plainWidths = blockWidths()
        view.setComposingFieldEnabled(true)
        render()
        checkField("after the blocks", gap: 2, trailingGap: row.spacing)
        let fieldWidths = blockWidths()
        if plainWidths.count != 2 || fieldWidths.count != 2
            || zip(plainWidths, fieldWidths).contains(where: { abs($0 - $1) > 0.5 }) {
            failures.append("blocks stretched beside the field")
        }

        // A click between the blocks moves the gap, and the field with it.
        // Clicks still map by block halves, and a click on the field keeps
        // its gap.
        _ = model.setInsertionPoint(1)
        render()
        checkField("between the blocks", gap: 1)
        if let first = blockFrame(0), let second = blockFrame(1) {
            let lastGap = clip.bounds.maxX - row.convert(second, to: clip).maxX
            if abs(lastGap - row.spacing) > 1 {
                failures.append("between the blocks: last block gap=\(lastGap)")
            }
            let expectations: [(CGFloat, Int)] = [
                (first.minX + 1, 0), (first.maxX - 1, 1),
                (field.frame.midX, 1),
                (second.minX + 1, 1), (second.maxX - 1, 2),
            ]
            let mapped = expectations.map {
                view.standardInsertionIndex(at: pointInView($0.0))
            }
            if mapped != expectations.map(\.1) {
                failures.append("click mapping \(mapped)")
            }
        } else {
            failures.append("between the blocks: blocks missing")
        }

        // Blocks wider than the rail scroll; the field keeps its minimum and
        // stays in view, also when it stands before later blocks.
        _ = model.setInsertionPoint(model.blocks.count)
        for index in 0..<14 { model.append("很长的暂存内容\(index)", origin: local) }
        render()
        checkField("blocks wider than the rail", gap: model.blocks.count,
                   trailingGap: row.spacing)
        if row.frame.width <= clip.bounds.width + 0.5 {
            failures.append("long blocks did not overflow the rail")
        }
        _ = model.setInsertionPoint(3)
        render()
        checkField("before later blocks in a scrolled rail", gap: 3)

        // A commit re-renders the rail from inside the field's own Return
        // handling. The field stays in the window, so it keeps focus, and so
        // does another input method's composition when a block arrives.
        guard window.makeFirstResponder(field),
              let editor = window.firstResponder as? NSTextView,
              editor.delegate === field else {
            failures.append("field could not take first responder")
            return report()
        }
        view.onComposingFieldCommit = { text in
            model.append(text, origin: local)
            render()
        }
        defer { view.onComposingFieldCommit = nil }
        let noReplacement = NSRange(location: NSNotFound, length: 0)
        editor.insertText("短句", replacementRange: noReplacement)
        let countBeforeCommit = model.blocks.count
        _ = view.control(field, textView: editor,
                         doCommandBy: #selector(NSResponder.insertNewline(_:)))
        if model.blocks.count != countBeforeCommit + 1
            || !field.stringValue.isEmpty
            || !view.composingFieldHasFocus
            || window.firstResponder !== editor {
            failures.append("commit lost the field's focus")
        }
        checkField("after a commit", gap: 4)
        editor.setMarkedText("ni", selectedRange: NSRange(location: 2, length: 0),
                             replacementRange: noReplacement)
        model.append("到达的块", origin: local)
        render()
        if !view.composingFieldHasFocus || !editor.hasMarkedText() {
            failures.append("a re-render ended the composition")
        }
        editor.unmarkText()

        // Changing rails moves the field to another row, which ends editing;
        // the caret comes back at the end rather than selecting the phrase.
        func focusedAtEnd() -> Bool {
            guard view.composingFieldHasFocus,
                  let current = field.currentEditor() else { return false }
            let length = (current.string as NSString).length
            return length > 0
                && current.selectedRange == NSRange(location: length, length: 0)
        }
        _ = view.refresh(shielded: false, translationSnapshot: TranslationRailSnapshot(
            sourceText: "", outputBlocks: [], phase: .idle
        ))
        if field.superview !== view.translationSourceRow || !focusedAtEnd() {
            failures.append("switching to the source rail lost focus")
        }
        _ = view.refresh(shielded: false, translationSnapshot: nil)
        if field.superview !== row || !focusedAtEnd() {
            failures.append("switching back to the Default rail lost focus")
        }

        // Back to RIMES: no field, no row rules, the placeholder returns.
        view.setComposingFieldEnabled(false)
        model.discardForPrivacy()
        render()
        if field.superview != nil
            || view.composingFieldHasFocus
            || view.emptyLabel.superview !== row
            || !view.renderedInputPlaceholderVisible
            || view.standardRowComposingFieldRules.isActive {
            failures.append("leaving the mode left the field behind")
        }
        return report()
    }

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        translatesAutoresizingMaskIntoConstraints = false
        wantsLayer = true
        layer?.cornerRadius = 6
        layer?.masksToBounds = true
        enterHoldProgressLayer.cornerRadius = 1
        enterHoldProgressLayer.zPosition = 50
        enterHoldProgressLayer.opacity = 0
        layer?.addSublayer(enterHoldProgressLayer)
        updateHairlineWidth()
        let inputClick = NSClickGestureRecognizer(
            target: self,
            action: #selector(logicalInputClicked(_:))
        )
        inputClick.delegate = self
        addGestureRecognizer(inputClick)

        emptyLabel.font = .systemFont(ofSize: 12)
        emptyLabel.lineBreakMode = .byTruncatingTail
        translationSourceEmptyLabel.font = .systemFont(ofSize: 11, weight: .medium)
        translationSourceEmptyLabel.lineBreakMode = .byTruncatingTail
        translationTargetEmptyIcon.image = RimeUI.symbol(
            "clock", pointSize: 12, weight: .medium
        )
        translationTargetEmptyIcon.imageScaling = .scaleProportionallyDown
        translationTargetEmptyIcon.translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            translationTargetEmptyIcon.widthAnchor.constraint(equalToConstant: 16),
            translationTargetEmptyIcon.heightAnchor.constraint(equalToConstant: 16),
        ])
        translationThoughtLabel.font = .systemFont(ofSize: 11)
        translationThoughtLabel.lineBreakMode = .byTruncatingHead
        translationThoughtLabel.maximumNumberOfLines = 1
        translationThoughtLabel.setContentCompressionResistancePriority(
            .defaultLow, for: .horizontal
        )
        translationThoughtLabel.widthAnchor.constraint(
            lessThanOrEqualToConstant: 600
        ).isActive = true

        loadingIndicator.style = .spinning
        loadingIndicator.controlSize = .small
        loadingIndicator.isDisplayedWhenStopped = false
        loadingIndicator.translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            loadingIndicator.widthAnchor.constraint(equalToConstant: 12),
            loadingIndicator.heightAnchor.constraint(equalToConstant: 12),
        ])

        chipRow.orientation = .horizontal
        chipRow.spacing = BufferInlineMetrics.blockSpacing
        chipRow.alignment = .centerY
        chipRow.distribution = .fill
        for spacer in [leadingSpacer, translationSourceSpacer] {
            spacer.translatesAutoresizingMaskIntoConstraints = false
            spacer.setContentHuggingPriority(.defaultLow, for: .horizontal)
            spacer.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        }
        NSLayoutConstraint.activate([
            standardTrailingClearanceConstraint,
            sourceTrailingClearanceConstraint,
        ])

        caretView.wantsLayer = true
        caretView.layer?.cornerRadius = 1
        caretView.translatesAutoresizingMaskIntoConstraints = false
        caretView.widthAnchor.constraint(equalToConstant: 2).isActive = true
        caretView.heightAnchor.constraint(equalToConstant: 18).isActive = true

        configureHorizontalRail(chipScroll, row: chipRow)
        chipScroll.heightAnchor.constraint(equalToConstant: 24).isActive = true

        normalRailContainer.addArrangedSubview(chipScroll)
        normalRailContainer.orientation = .horizontal
        normalRailContainer.alignment = .centerY
        normalRailContainer.edgeInsets = NSEdgeInsets(
            top: 5,
            left: BufferInlineMetrics.railHorizontalInset,
            bottom: 5,
            right: BufferInlineMetrics.railHorizontalInset
        )
        normalRailContainer.translatesAutoresizingMaskIntoConstraints = false

        composingField.font = .systemFont(ofSize: 13)
        composingField.placeholderString = "在此输入，回车加入缓冲"
        composingField.isBordered = false
        composingField.isBezeled = false
        composingField.drawsBackground = false
        composingField.focusRingType = .none
        composingField.lineBreakMode = .byTruncatingTail
        composingField.usesSingleLineMode = true
        composingField.delegate = self
        composingField.isHidden = true
        composingField.translatesAutoresizingMaskIntoConstraints = false
        // The field, never its neighbours, takes a row's remaining width, and
        // a long source can only push it to the minimum, not to nothing.
        composingField.setContentHuggingPriority(
            NSLayoutConstraint.Priority(1), for: .horizontal
        )
        let minimumFieldWidth = composingField.widthAnchor.constraint(
            greaterThanOrEqualToConstant: BufferInlineMetrics.composingFieldMinimumWidth
        )
        minimumFieldWidth.priority = NSLayoutConstraint.Priority(999)
        minimumFieldWidth.isActive = true

        addSubview(normalRailContainer)

        configureHorizontalRail(translationSourceScroll, row: translationSourceRow)
        let initialTargetRail = makeTranslationTargetRail(key: 0)
        translationTargetRails[0] = initialTargetRail
        renderedTranslationTargetRowKeys = [0]
        translationContainer.orientation = .vertical
        translationContainer.alignment = .width
        translationContainer.distribution = .fillEqually
        translationContainer.spacing = 4
        translationContainer.translatesAutoresizingMaskIntoConstraints = false
        translationContainer.addArrangedSubview(translationSourceScroll)
        translationContainer.addArrangedSubview(initialTargetRail.scroll)
        translationContainer.isHidden = true
        addSubview(translationContainer)
        NSLayoutConstraint.activate([
            normalRailContainer.leadingAnchor.constraint(equalTo: leadingAnchor),
            normalRailContainer.trailingAnchor.constraint(equalTo: trailingAnchor),
            normalRailContainer.topAnchor.constraint(equalTo: topAnchor),
            normalRailContainer.bottomAnchor.constraint(equalTo: bottomAnchor),
            translationContainer.leadingAnchor.constraint(
                equalTo: leadingAnchor,
                constant: BufferInlineMetrics.railHorizontalInset
            ),
            translationContainer.trailingAnchor.constraint(
                equalTo: trailingAnchor,
                constant: -BufferInlineMetrics.railHorizontalInset
            ),
            translationContainer.topAnchor.constraint(equalTo: topAnchor, constant: 5),
            translationContainer.bottomAnchor.constraint(equalTo: bottomAnchor, constant: -5),
        ])

        applyAppearance()
    }

    required init?(coder: NSCoder) { fatalError() }

    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    @objc private func logicalInputClicked(_ recognizer: NSClickGestureRecognizer) {
        guard recognizer.state == .ended, !contentShielded else { return }
        let point = recognizer.location(in: self)
        guard !interactiveDescendantContains(pointInSelf: point) else { return }
        if !translationContainer.isHidden {
            guard renderedShowsSourceRail,
                  translationSourceScroll.convert(
                    translationSourceScroll.bounds,
                    to: self
                  ).contains(point) else { return }
            onCaptureRequested?(BufferModel.shared.blocks.count)
            return
        }

        guard normalRailContainer.convert(
            normalRailContainer.bounds,
            to: self
        ).contains(point) else { return }
        onCaptureRequested?(standardInsertionIndex(at: point))
    }

    /// The gap a click on the Default rail picks: before the first block
    /// whose middle lies right of the click, or after the block it lands on.
    /// Block frames alone decide it, so the composing field, which stands in
    /// the current gap, keeps that gap when clicked.
    private func standardInsertionIndex(at point: NSPoint) -> Int {
        let rowPoint = chipRow.convert(point, from: self)
        let orderedIDs = BufferModel.shared.blocks.map(\.id)
        var insertion = orderedIDs.count
        for (index, id) in orderedIDs.enumerated() {
            guard let blockView = standardBlockViews[id] else { continue }
            if rowPoint.x < blockView.frame.midX {
                insertion = index
                break
            }
            if blockView.frame.contains(rowPoint) {
                insertion = index + 1
                break
            }
        }
        return insertion
    }

    func gestureRecognizer(
        _ gestureRecognizer: NSGestureRecognizer,
        shouldAttemptToRecognizeWith event: NSEvent
    ) -> Bool {
        let point = convert(event.locationInWindow, from: nil)
        return shouldAttemptLogicalRailClick(at: point)
    }

    private func shouldAttemptLogicalRailClick(at point: NSPoint) -> Bool {
        !contentShielded && !interactiveDescendantContains(pointInSelf: point)
    }

    private func interactiveDescendantContains(pointInSelf point: NSPoint) -> Bool {
        guard let superview else { return false }
        let pointForHitTest = convert(point, to: superview)
        var candidate = hitTest(pointForHitTest)
        while let view = candidate, view !== self {
            if let control = view as? NSControl,
               control.isEnabled,
               control.action != nil {
                return true
            }
            if let chip = view as? TranslationRailChipView,
               chip.acceptsPointerActivation {
                return true
            }
            candidate = view.superview
        }
        return false
    }

    private func configureHorizontalRail(_ scroll: NSScrollView, row: NSStackView) {
        row.orientation = .horizontal
        row.spacing = BufferInlineMetrics.blockSpacing
        row.alignment = .centerY
        row.distribution = .fill
        // NSScrollView owns the document frame, which this view updates from
        // fittingSize/contentSize. An autoresizing-mask width/height constraint
        // would freeze a newly inserted third row at its initial 0×0 frame and
        // conflict with every chip before the host rail finishes resizing.
        row.translatesAutoresizingMaskIntoConstraints = false
        scroll.drawsBackground = false
        scroll.hasHorizontalScroller = false
        scroll.hasVerticalScroller = false
        scroll.horizontalScrollElasticity = .allowed
        scroll.verticalScrollElasticity = .none
        scroll.documentView = row
        // Horizontal rails scroll only along x; pinning the document height to
        // the clip viewport centers the 20pt chips inside each 27pt rail and
        // prevents AppKit from collapsing the document back to fittingSize.
        row.heightAnchor.constraint(
            equalTo: scroll.contentView.heightAnchor
        ).isActive = true
        scroll.translatesAutoresizingMaskIntoConstraints = false
        scroll.setContentHuggingPriority(.defaultLow, for: .horizontal)
        scroll.wantsLayer = true
        scroll.layer?.cornerRadius = 5
        scroll.layer?.masksToBounds = true
    }

    private func makeTranslationTargetRail(key: Int) -> TranslationTargetRail {
        let rail = TranslationTargetRail(key: key)
        configureHorizontalRail(rail.scroll, row: rail.row)
        return rail
    }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        updateHairlineWidth()
    }

    override func layout() {
        super.layout()
        updateHairlineWidth()
        updateEnterHoldProgressLayer()
        if !translationContainer.isHidden {
            updateTranslationDocumentSizes()
        }
    }

    /// Host geometry changes and row reconciliation are deliberately separate
    /// operations. Recompute every document frame after the panel has reached
    /// its final height so exchange/live transitions cannot retain stale sizes.
    func reconcileTranslationDocumentGeometry() {
        guard !translationContainer.isHidden else { return }
        layoutSubtreeIfNeeded()
        updateTranslationDocumentSizes()
    }

    /// Keeps the logical rail full width while reserving scrollable tail room
    /// beneath the sibling action overlay. The overlay never participates in
    /// the rail's outer Auto Layout width; only the document tail changes, so
    /// the caret and final chip can scroll clear of the buttons.
    func setTrailingActionExclusion(width: CGFloat) {
        let bounded = max(0, width) + (width > 0
            ? BufferInlineMetrics.trailingActionSafetyGap
            : 0)
        guard abs(trailingActionExclusionWidth - bounded) >= 0.5 else { return }
        trailingActionExclusionWidth = bounded
        applyTrailingActionExclusion()
        if translationContainer.isHidden {
            updateChipDocumentSize()
            if contentShielded {
                scrollToStart(in: chipScroll)
            } else if lastRenderSignature != nil {
                // The copy action can appear without changing rail content.
                // Reconcile the logical insertion point against the new safe
                // width so the tail never remains underneath the overlay.
                scrollChipsToInsertionPoint()
            }
        } else {
            updateTranslationDocumentSizes()
            if let phase = lastRenderSignature?.translation?.phase {
                scrollTranslationRails(for: phase)
            }
        }
    }

    /// The split layout gives the source rail its own trailing overlay, so this
    /// clearance is tracked separately from the target/standard one.
    func setSourceTrailingActionExclusion(width: CGFloat) {
        let bounded = max(0, width) + (width > 0
            ? BufferInlineMetrics.trailingActionSafetyGap
            : 0)
        guard abs(sourceTrailingActionExclusionWidth - bounded) >= 0.5 else { return }
        sourceTrailingActionExclusionWidth = bounded
        applyTrailingActionExclusion()
        guard !translationContainer.isHidden else { return }
        updateTranslationDocumentSizes()
        if let phase = lastRenderSignature?.translation?.phase {
            scrollTranslationRails(for: phase)
        }
    }

    private func applyTrailingActionExclusion() {
        standardTrailingClearanceConstraint.constant = 0
        sourceTrailingClearanceConstraint.constant = 0
        chipScroll.trailingActionExclusion = 0
        translationSourceScroll.trailingActionExclusion = 0
        translationTargetRails.values.forEach { $0.setTrailingClearance(0) }

        for key in renderedTranslationTargetRowKeys {
            translationTargetRails[key]?.setStatusOverlayInset(
                trailingActionExclusionWidth + 3
            )
        }
        if trailingActionExclusionWidth > 0 {
            if translationContainer.isHidden {
                standardTrailingClearanceConstraint.constant = trailingActionExclusionWidth
                chipScroll.trailingActionExclusion = trailingActionExclusionWidth
            } else if renderedTranslationTargetRowKeys.isEmpty {
                sourceTrailingClearanceConstraint.constant = trailingActionExclusionWidth
                translationSourceScroll.trailingActionExclusion = trailingActionExclusionWidth
            } else {
                for key in renderedTranslationTargetRowKeys {
                    translationTargetRails[key]?.setTrailingClearance(
                        trailingActionExclusionWidth
                    )
                }
            }
        }

        // Only a rendered target row means the source rail is a distinct row
        // with its own overlay; otherwise the single visible row already owns
        // the combined clearance above.
        guard sourceTrailingActionExclusionWidth > 0,
              !translationContainer.isHidden,
              !renderedTranslationTargetRowKeys.isEmpty else { return }
        sourceTrailingClearanceConstraint.constant = max(
            sourceTrailingClearanceConstraint.constant,
            sourceTrailingActionExclusionWidth
        )
        translationSourceScroll.trailingActionExclusion = sourceTrailingClearanceConstraint.constant
    }

    private func updateHairlineWidth() {
        let scale = window?.backingScaleFactor ?? NSScreen.main?.backingScaleFactor ?? 2
        layer?.borderWidth = 1 / max(scale, 1)
    }

    func setEnterHoldProgress(_ progress: Double?) {
        enterHoldProgress = progress.map { CGFloat(min(max($0, 0), 1)) }
        updateEnterHoldProgressLayer()
    }

    private func updateEnterHoldProgressLayer() {
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        if let enterHoldProgress {
            enterHoldProgressLayer.opacity = 1
            enterHoldProgressLayer.frame = NSRect(
                x: 0,
                y: 0,
                width: bounds.width * enterHoldProgress,
                height: 2
            )
        } else {
            enterHoldProgressLayer.opacity = 0
            enterHoldProgressLayer.frame = .zero
        }
        CATransaction.commit()
    }

    @discardableResult
    func refresh(preedit: String = "",
                 preeditCursorPosUTF8: Int = 0,
                 shielded: Bool = false) -> Bool {
        // The privacy branch must run before asking either the source model or
        // a derived workspace for text. Besides keeping the rail hidden, this
        // replaces the cached render signature with a plaintext-free value.
        if shielded { return refreshShielded() }
        let workspace = DerivedBufferWorkspaceRouter.selectedWorkspace
        return refresh(preedit: preedit,
                       preeditCursorPosUTF8: preeditCursorPosUTF8,
                       translation: workspace?.shownSnapshot,
                       presentationStyle: BufferDerivedPresentationRules.style(
                            for: workspace?.workspacePluginKey
                       ))
    }

    /// Runtime seam for callers that already froze a derived snapshot to size
    /// the panel. Using the exact same value for geometry and rendering avoids
    /// a one-frame row-count mismatch during streaming updates.
    @discardableResult
    func refresh(preedit: String = "",
                 preeditCursorPosUTF8: Int = 0,
                 shielded: Bool,
                 translationSnapshot: TranslationRailSnapshot?,
                 presentationStyle: BufferDerivedPresentationStyle = .liveExpand) -> Bool {
        if shielded { return refreshShielded() }
        return refresh(preedit: preedit,
                       preeditCursorPosUTF8: preeditCursorPosUTF8,
                       translation: translationSnapshot,
                       presentationStyle: presentationStyle)
    }

    /// Deterministic standard-rail seam for CLI smoke tests and previews. It
    /// deliberately ignores the user's currently selected buffer plugin.
    @discardableResult
    func renderStandardForPreview(preedit: String = "",
                                  preeditCursorPosUTF8: Int = 0,
                                  shielded: Bool = false) -> Bool {
        if shielded { return refreshShielded() }
        return refresh(preedit: preedit,
                       preeditCursorPosUTF8: preeditCursorPosUTF8,
                       translation: nil,
                       presentationStyle: .liveExpand)
    }

    private func refresh(preedit: String,
                         preeditCursorPosUTF8: Int,
                         translation: TranslationRailSnapshot?,
                         presentationStyle: BufferDerivedPresentationStyle) -> Bool {
        let model = BufferModel.shared
        let preeditText = preedit
        let active = model.active
        let wasRenderingTranslation = !contentShielded
            && lastRenderSignature?.translation != nil
        contentShielded = false
        let signature = RenderSignature(
            blocks: model.blocks.map {
                RenderedBlock(id: $0.id,
                              text: $0.text,
                              origin: $0.origin,
                              pluginMetadata: $0.pluginMetadata)
            },
            insertionIndex: min(max(model.insertionIndex, 0), model.blocks.count),
            allContentSelected: model.allContentSelected,
            active: active,
            preedit: preeditText,
            preeditCursorPosUTF8: preeditCursorPosUTF8,
            loadingMessage: model.loadingMessage,
            loadingActive: model.transientLoadingActive,
            translation: translation,
            presentationStyle: presentationStyle,
            composingFieldEnabled: composingFieldEnabled,
            shielded: false,
            appearance: RimeUI.appearance
        )
        if signature == lastRenderSignature {
            isHidden = false
            applyAppearance()
            return false
        }
        lastRenderSignature = signature
        renderPassCount += 1
        // A render can move the field to the other rail, which ends editing.
        let composingFieldFocused = composingFieldHasFocus
        defer { restoreComposingFieldFocus(ifHeld: composingFieldFocused) }

        if let translation {
            if !wasRenderingTranslation { resetRailContents() }
            updatePreeditPresentation(
                text: preeditText,
                cursorPosUTF8: preeditCursorPosUTF8
            )
            normalRailContainer.isHidden = true
            translationContainer.isHidden = false
            renderedSelectedStandardBlockCount = 0
            renderedTranslationSourceSelected = translation.sourceSelected
            renderTranslation(translation,
                              active: active,
                              preedit: preeditText,
                              presentationStyle: presentationStyle)
            applyAppearance()
            layoutSubtreeIfNeeded()
            updateTranslationDocumentSizes()
            scrollTranslationRails(for: translation.phase)
            isHidden = false
            return true
        }

        // Under another input method the composing field is the Default
        // rail's input. It stands at the insertion point, where its phrase
        // will land, and takes the placeholder's place. The row is rebuilt
        // around it rather than through it: taking it out of the window would
        // end the other input method's composition and the field's focus on
        // every re-render, a commit's included.
        let hostsComposingField = composingFieldEnabled
        resetRailContents(keepingComposingField: hostsComposingField)
        updatePreeditPresentation(
            text: preeditText,
            cursorPosUTF8: preeditCursorPosUTF8
        )
        normalRailContainer.isHidden = false
        translationContainer.isHidden = true
        renderedSelectedStandardBlockCount = signature.allContentSelected
            ? model.blocks.count
            : 0
        renderedTranslationSourceSelected = false

        let insertionIndex = signature.insertionIndex
        if model.blocks.isEmpty, preeditText.isEmpty {
            let explicitMessage = model.loadingMessage?
                .trimmingCharacters(in: .whitespacesAndNewlines)
            if active {
                chipRow.addArrangedSubview(caretView)
            }
            if hostsComposingField {
                chipRow.addArrangedSubview(composingField)
            }
            if model.transientLoadingActive {
                chipRow.addArrangedSubview(loadingIndicator)
                loadingIndicator.startAnimation(nil)
            }
            if let explicitMessage, !explicitMessage.isEmpty {
                emptyLabel.stringValue = explicitMessage
                chipRow.addArrangedSubview(emptyLabel)
            } else if BufferInputPlaceholderRules.shouldShow(
                contentIsEmpty: true,
                preeditIsEmpty: true,
                inputActive: active,
                composingFieldShown: hostsComposingField
            ) {
                emptyLabel.stringValue = "等待暂存内容"
                chipRow.addArrangedSubview(emptyLabel)
                renderedInputPlaceholderVisible = true
            }
        } else if active {
            for index in 0...model.blocks.count {
                if index == insertionIndex {
                    if !preeditText.isEmpty {
                        chipRow.addArrangedSubview(preeditView)
                    }
                    if preeditText.isEmpty, !signature.allContentSelected {
                        chipRow.addArrangedSubview(caretView)
                    }
                    if hostsComposingField {
                        chipRow.addArrangedSubview(composingField)
                    }
                }
                if index < model.blocks.count {
                    chipRow.addArrangedSubview(chip(
                        for: model.blocks[index],
                        index: index,
                        selected: signature.allContentSelected
                    ))
                }
            }
        } else {
            for (index, block) in model.blocks.enumerated() {
                if hostsComposingField, index == insertionIndex {
                    chipRow.addArrangedSubview(composingField)
                }
                chipRow.addArrangedSubview(chip(
                    for: block,
                    index: index,
                    selected: signature.allContentSelected
                ))
            }
            if hostsComposingField, insertionIndex == model.blocks.count {
                chipRow.addArrangedSubview(composingField)
            }
            if !preeditText.isEmpty {
                chipRow.addArrangedSubview(preeditView)
            }
        }
        if let message = model.loadingMessage?.trimmingCharacters(in: .whitespacesAndNewlines),
           !message.isEmpty,
           !(model.blocks.isEmpty && preeditText.isEmpty) {
            if model.transientLoadingActive {
                chipRow.addArrangedSubview(loadingIndicator)
                loadingIndicator.startAnimation(nil)
            }
            chipRow.addArrangedSubview(messageChip(text: message))
        }
        chipRow.addArrangedSubview(leadingSpacer)
        syncComposingFieldRowLayout()
        applyTrailingActionExclusion()

        active ? startCaretBlinking() : stopCaretBlinking()
        applyAppearance()
        layoutSubtreeIfNeeded()
        updateChipDocumentSize()
        scrollChipsToInsertionPoint()
        isHidden = false
        return true
    }

    private func refreshShielded() -> Bool {
        contentShielded = true
        setEnterHoldProgress(nil)
        let signature = RenderSignature(
            blocks: [],
            insertionIndex: 0,
            allContentSelected: false,
            active: false,
            preedit: "",
            preeditCursorPosUTF8: 0,
            loadingMessage: nil,
            loadingActive: false,
            translation: nil,
            presentationStyle: .liveExpand,
            composingFieldEnabled: false,
            shielded: true,
            appearance: RimeUI.appearance
        )
        if signature == lastRenderSignature {
            isHidden = false
            applyAppearance()
            return false
        }
        lastRenderSignature = signature
        renderPassCount += 1
        resetRailContents()
        renderedSelectedStandardBlockCount = 0
        renderedTranslationSourceSelected = false
        normalRailContainer.isHidden = false
        translationContainer.isHidden = true
        emptyLabel.stringValue = "内容已隐藏"
        chipRow.addArrangedSubview(emptyLabel)
        chipRow.addArrangedSubview(leadingSpacer)
        applyTrailingActionExclusion()
        stopCaretBlinking()
        isHidden = false
        applyAppearance()
        return true
    }

    /// Cached runs include resolved colors. A system accent/appearance change
    /// must redraw them even though the selected theme and text did not change.
    func invalidateAppearance() {
        lastRenderSignature = nil
    }

    /// Dev-only render seam used by the CLI smoke and visual previews. Runtime
    /// Runtime derived rails still come exclusively from their selected,
    /// trusted workspace.
    @discardableResult
    func renderTranslationForPreview(_ snapshot: TranslationRailSnapshot,
                                     active: Bool = true,
                                     preedit: String = "",
                                     preeditCursorPosUTF8: Int = 0,
                                     presentationStyle: BufferDerivedPresentationStyle = .liveExpand) -> Bool {
        lastRenderSignature = nil
        contentShielded = false
        if translationContainer.isHidden { resetRailContents() }
        normalRailContainer.isHidden = true
        translationContainer.isHidden = false
        renderedSelectedStandardBlockCount = 0
        renderedTranslationSourceSelected = snapshot.sourceSelected
        updatePreeditPresentation(text: preedit,
                                  cursorPosUTF8: preeditCursorPosUTF8)
        renderTranslation(snapshot,
                          active: active,
                          preedit: preedit,
                          presentationStyle: presentationStyle)
        applyAppearance()
        layoutSubtreeIfNeeded()
        updateTranslationDocumentSizes()
        scrollTranslationRails(for: snapshot.phase)
        isHidden = false
        return usesStackedTranslationLayout && translationRailCount >= 1
    }

    private func renderTranslation(_ snapshot: TranslationRailSnapshot,
                                   active: Bool,
                                   preedit: String,
                                   presentationStyle: BufferDerivedPresentationStyle) {
        renderedBlockIDs.removeAll(keepingCapacity: true)
        renderedInputPlaceholderVisible = false
        let allRows: [TranslationOutputRow]
        if snapshot.outputRows.isEmpty {
            allRows = [TranslationOutputRow(key: 0,
                                            blocks: snapshot.outputBlocks)]
        } else {
            allRows = Array(snapshot.outputRows.prefix(
                BufferAlternativePagerRules.maximumCount
            ))
        }
        let independentRows = snapshot.outputRowsAreIndependent
        renderedIndependentOutputRows = independentRows
        let alternativeCount = independentRows
            ? 1 : BufferAlternativePagerRules.boundedCount(allRows.count)
        let activeAlternativeIndex = independentRows ? 0
            : BufferAlternativePagerRules.selectedIndex(
                selectedRows: allRows.map { row in
                    row.blocks.contains(where: { $0.selected })
                },
                count: alternativeCount
            )
        let visibility = BufferDerivedPresentationRules.visibleRails(
            style: presentationStyle,
            snapshot: snapshot
        )
        let showsTargetRail = visibility.showsTarget
        // A fresh composition is always edited in the source rail, even if a
        // single-exchange plugin was previously showing only its result.
        renderedShowsSourceRail = visibility.showsSource || (active && !preedit.isEmpty)
        renderedAlternativeCount = showsTargetRail ? alternativeCount : 0
        renderedAlternativeIndex = showsTargetRail ? activeAlternativeIndex : 0

        // Under another input method the composing field is the source input,
        // so it takes the placeholder's place instead of squeezing in beside it.
        let hostsComposingField = sourceReplacementView == nil
            && composingFieldEnabled
            && renderedShowsSourceRail
        var sourceViews: [NSView] = []
        if let replacement = sourceReplacementView, renderedShowsSourceRail {
            sourceViews.append(replacement)
        } else if renderedShowsSourceRail,
           BufferInputPlaceholderRules.shouldShow(
            contentIsEmpty: snapshot.sourceText.isEmpty && !snapshot.sourceRailPinned,
            preeditIsEmpty: preedit.isEmpty,
            inputActive: active,
            composingFieldShown: hostsComposingField
        ) {
            translationSourceEmptyLabel.stringValue = snapshot.sourceEmptyText
            sourceViews.append(translationSourceEmptyLabel)
            renderedInputPlaceholderVisible = true
        } else {
            let sourceBlocks = BufferModel.shared.blocks
            if sourceBlocks.contains(where: { $0.imageAttachment != nil }) {
                for block in sourceBlocks {
                    if let attachment = block.imageAttachment {
                        sourceViews.append(imageAttachmentChip(
                            id: block.id, attachment: attachment
                        ))
                    } else if !block.text.isEmpty {
                        let chip = TranslationRailChipView(target: false)
                        chip.update(text: block.text,
                                    selected: snapshot.sourceSelected,
                                    stale: false)
                        sourceViews.append(chip)
                    }
                }
            } else if !snapshot.sourceText.isEmpty {
                let sourceChip = translationSourceChipView
                    ?? TranslationRailChipView(target: false)
                translationSourceChipView = sourceChip
                sourceChip.update(
                    text: snapshot.sourceText,
                    selected: snapshot.sourceSelected,
                    stale: false
                )
                sourceViews.append(sourceChip)
            }
        }
        if sourceReplacementView == nil, renderedShowsSourceRail, active {
            if !preedit.isEmpty {
                // Marked text is a transient replacement preview. Preserve
                // source selection until commit/cancel, but keep its live caret
                // visible so candidates never lose their Buffer anchor.
                sourceViews.append(preeditView)
            } else if !snapshot.sourceSelected {
                sourceViews.append(caretView)
            }
        }
        if hostsComposingField {
            sourceViews.append(composingField)
        }
        sourceViews.append(translationSourceSpacer)
        reconcileArrangedSubviews(sourceViews, in: translationSourceRow)
        syncComposingFieldRowLayout()
        if let replacement = sourceReplacementView, replacement.superview != nil,
           sourceReplacementWidth == nil {
            // Fill the visible rail rather than growing the scroll document.
            let width = replacement.widthAnchor.constraint(
                equalTo: translationSourceScroll.contentView.widthAnchor,
                constant: -2 * BufferInlineMetrics.railHorizontalInset
            )
            width.priority = NSLayoutConstraint.Priority(999)
            width.isActive = true
            sourceReplacementWidth = width
        }

        let activeRow = allRows.indices.contains(activeAlternativeIndex)
            ? allRows[activeAlternativeIndex]
            : TranslationOutputRow(key: 0, blocks: snapshot.outputBlocks)
        // Keep one stable target viewport while the active alternative pages.
        let pagerRailKey = Int.min
        let rowSnapshots: [TranslationOutputRow] = showsTargetRail
            ? (independentRows ? allRows : [TranslationOutputRow(
                key: pagerRailKey, blocks: activeRow.blocks
            )])
            : []
        let hasSelectableResults =
            (DerivedBufferWorkspaceRouter.selectedWorkspace
                as? any DerivedResultSelectionControls)?
                .ownsResultNavigation == true
        let canPage = snapshot.phase == .ready
            && alternativeCount > 1
            && onDerivedTargetStep != nil
        let desiredRowKeys = rowSnapshots.map(\.key)
        let oldRowKeys = Set(renderedTranslationTargetRowKeys)
        for key in desiredRowKeys where translationTargetRails[key] == nil {
            translationTargetRails[key] = makeTranslationTargetRail(key: key)
        }
        renderedTranslationTargetRowKeys = desiredRowKeys
        let desiredTargetScrolls = desiredRowKeys.compactMap {
            translationTargetRails[$0]?.scroll
        }
        reconcileArrangedSubviews(
            (renderedShowsSourceRail ? [translationSourceScroll] : [])
                + desiredTargetScrolls,
            in: translationContainer
        )

        var loading = false
        var message: String?
        if showsTargetRail, snapshot.outputBlocks.isEmpty {
            switch snapshot.phase {
            case .waiting, .translating:
                loading = true
                message = snapshot.message ?? (snapshot.phase == .waiting
                    ? snapshot.waitingText
                    : snapshot.processingText)
            case .failed:
                message = snapshot.message ?? "处理失败"
            case .unavailable:
                message = snapshot.message ?? "插件不可用"
            case .idle, .ready:
                translationTargetEmptyIcon.toolTip = snapshot.targetEmptyText
                translationTargetEmptyIcon.setAccessibilityLabel(
                    snapshot.targetEmptyText
                )
            }
        } else if showsTargetRail {
            let liveIDs = Set(rowSnapshots.flatMap(\.blocks).map(\.id))
            let obsoleteIDs = translationTargetChipViews.keys.filter {
                !liveIDs.contains($0)
            }
            for id in obsoleteIDs {
                translationTargetChipViews[id]?.scrub()
                translationTargetChipViews.removeValue(forKey: id)
            }
            if snapshot.phase == .waiting || snapshot.phase == .translating {
                loading = true
                message = snapshot.message ?? snapshot.updatingText
            }
        }
        if snapshot.outputBlocks.isEmpty {
            for (_, chip) in translationTargetChipViews { chip.scrub() }
            translationTargetChipViews.removeAll()
        }
        if alternativeCount > 1, showsTargetRail {
            translationPagerView.update(
                index: activeAlternativeIndex,
                count: alternativeCount,
                enabled: canPage,
                onStep: onDerivedTargetStep
            )
        } else {
            translationPagerView.scrub()
        }
        if loading {
            loadingIndicator.toolTip = message ?? snapshot.processingText
            loadingIndicator.setAccessibilityLabel(
                message ?? snapshot.processingText
            )
            if !translationLoadingActive {
                loadingIndicator.startAnimation(nil)
                translationLoadingActive = true
            }
        } else if translationLoadingActive {
            loadingIndicator.stopAnimation(nil)
            translationLoadingActive = false
        }
        if let message, !loading {
            let messageView = translationMessageView ?? TranslationRailMessageView()
            translationMessageView = messageView
            messageView.update(message, phase: snapshot.phase)
        } else {
            translationMessageView?.scrub()
        }

        for (rowIndex, rowSnapshot) in rowSnapshots.enumerated() {
            guard let rail = translationTargetRails[rowSnapshot.key] else { continue }
            var targetViews: [NSView] = []
            if let title = rowSnapshot.title, !title.isEmpty {
                rail.sectionLabel.stringValue = title
                rail.sectionLabel.textColor = RimeUI.textSecondary
                targetViews.append(rail.sectionLabel)
            }
            if alternativeCount > 1 {
                targetViews.append(translationPagerView)
            }
            let contentStart = targetViews.count
            if snapshot.outputBlocks.isEmpty, rowIndex == 0 {
                // Reasoning summaries are presentation-only and never become
                // target blocks that copy or delivery can consume.
                if let thought = snapshot.transientThought,
                   !thought.isEmpty {
                    translationThoughtLabel.stringValue = thought
                        .replacingOccurrences(of: "\n", with: "  ·  ")
                    translationThoughtLabel.toolTip = thought
                    translationThoughtLabel.setAccessibilityLabel(thought)
                    targetViews.append(translationThoughtLabel)
                } else {
                    translationThoughtLabel.stringValue = ""
                    translationThoughtLabel.toolTip = nil
                    translationThoughtLabel.setAccessibilityLabel(nil)
                }
            } else {
                translationThoughtLabel.stringValue = ""
                translationThoughtLabel.toolTip = nil
                translationThoughtLabel.setAccessibilityLabel(nil)
                for block in rowSnapshot.blocks {
                    let targetIsCurrent = snapshot.phase == .ready || block.deliveryReady
                    renderedBlockIDs.append(block.id)
                    let chip = translationTargetChipViews[block.id]
                        ?? TranslationRailChipView(target: true)
                    translationTargetChipViews[block.id] = chip
                    chip.setAutoSendProgress(autoSendFade[block.id] ?? 0)
                    chip.update(
                        text: block.text,
                        ordinal: alternativeCount > 1 ? nil : block.ordinal,
                        selected: block.selected,
                        retainedTailStart: block.retainedTailStart,
                        stale: !targetIsCurrent,
                        activationHandler: hasSelectableResults ? { [weak self] in
                            self?.onDerivedTargetSelection?(block.id)
                        } : speaksTranslationBlocks ? { [weak self] in
                            self?.onDerivedTargetSpeak?(block.id)
                        } : nil
                    )
                    targetViews.append(chip)
                }
            }
            // Status is pinned to the trailing edge instead of flowing after
            // the result: as a flow item it sat at the far left of an empty
            // box and scrolled out of sight once a long result arrived.
            var statusViews: [NSView] = []
            if independentRows, snapshot.phase == .ready,
               let block = rowSnapshot.blocks.first,
               rowSnapshot.blocks.count == 1 {
                let label: String
                switch rowSnapshot.action {
                case .copy:
                    rail.onCopy = { [weak self] in
                        self?.onDerivedTargetCopy?(block.id)
                    }
                    rail.copyButton.image = RimeUI.symbol(
                        "doc.on.doc", pointSize: 11, weight: .regular
                    )
                    label = "复制\(rowSnapshot.title ?? "此结果")"
                case let .openMailbox(threadID):
                    rail.onCopy = { [weak self] in
                        self?.onDerivedTargetOpenMailbox?(threadID)
                    }
                    rail.copyButton.image = RimeUI.symbol(
                        "tray.full", pointSize: 11, weight: .regular
                    )
                    label = "打开 Mailbox 查看图片"
                }
                rail.copyButton.toolTip = label
                rail.copyButton.setAccessibilityLabel(label)
                rail.copyButton.contentTintColor = RimeUI.textSecondary
                statusViews.append(rail.copyButton)
            } else {
                rail.onCopy = nil
            }
            let lastRow = rowIndex == rowSnapshots.count - 1
            // The one loading indicator flows in the row: at the left while
            // the row is empty, then right after the newest result, where the
            // next text lands and where the end-following scroll keeps it in
            // view. It never floats over results on a plate.
            if lastRow, loading {
                if snapshot.outputBlocks.isEmpty {
                    targetViews.insert(loadingIndicator, at: contentStart)
                } else {
                    targetViews.append(loadingIndicator)
                }
            }
            if lastRow {
                if let messageView = translationMessageView,
                   message != nil, !loading {
                    statusViews.append(messageView)
                }
                if statusViews.isEmpty, !loading, snapshot.outputBlocks.isEmpty {
                    translationTargetEmptyIcon.toolTip = snapshot.targetEmptyText
                    translationTargetEmptyIcon.setAccessibilityLabel(
                        snapshot.targetEmptyText
                    )
                    statusViews.append(translationTargetEmptyIcon)
                }
            }
            rail.syncStatusOverlayAttachment(trailingInset: 3)
            rail.setStatusViews(
                statusViews,
                background: snapshot.outputBlocks.isEmpty
                    ? nil
                    : RimeUI.bufferTargetRail.withAlphaComponent(0.94).cgColor
            )
            targetViews.append(rail.trailingSpacer)
            reconcileArrangedSubviews(targetViews, in: rail.row)
        }

        let obsoleteRowKeys = oldRowKeys.subtracting(desiredRowKeys)
        for key in obsoleteRowKeys {
            guard let rail = translationTargetRails.removeValue(forKey: key) else { continue }
            rail.onCopy = nil
            clearArrangedSubviews(of: rail.row)
            rail.statusOverlay.removeFromSuperview()
            rail.scroll.removeFromSuperview()
        }
        applyTrailingActionExclusion()
        renderedShowsSourceRail && active
            ? startCaretBlinking()
            : stopCaretBlinking()
    }

    private func reconcileArrangedSubviews(_ desired: [NSView],
                                           in row: NSStackView) {
        let desiredIDs = Set(desired.map(ObjectIdentifier.init))
        for view in row.arrangedSubviews
            where !desiredIDs.contains(ObjectIdentifier(view)) {
            row.removeArrangedSubview(view)
            view.removeFromSuperview()
        }
        for (index, view) in desired.enumerated() {
            if view.superview !== row {
                if let previousRow = view.superview as? NSStackView {
                    previousRow.removeArrangedSubview(view)
                    view.removeFromSuperview()
                }
                row.insertArrangedSubview(view, at: index)
                continue
            }
            guard row.arrangedSubviews.indices.contains(index),
                  row.arrangedSubviews[index] !== view else { continue }
            row.removeArrangedSubview(view)
            row.insertArrangedSubview(view, at: index)
        }
    }

    private func translationRoleIcon(_ role: String, target: Bool) -> NSImageView {
        let icon = NSImageView()
        icon.imageScaling = .scaleProportionallyDown
        icon.translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            icon.widthAnchor.constraint(equalToConstant: 14),
            icon.heightAnchor.constraint(equalToConstant: 14),
        ])
        icon.setContentHuggingPriority(.required, for: .horizontal)
        icon.setContentCompressionResistancePriority(.required, for: .horizontal)
        updateTranslationRoleIcon(icon, role: role, target: target)
        return icon
    }

    private func updateTranslationRoleIcon(_ icon: NSImageView,
                                           role: String,
                                           target: Bool) {
        let descriptor = TranslationRailRoleSymbolRules.resolve(role, target: target)
        icon.image = RimeUI.symbol(descriptor.name, pointSize: 10, weight: .semibold)
        icon.image?.isTemplate = true
        icon.contentTintColor = target ? RimeUI.accentBlue : RimeUI.textSecondary
        icon.toolTip = descriptor.accessibilityLabel
        icon.setAccessibilityElement(true)
        icon.setAccessibilityRole(.image)
        icon.setAccessibilityLabel(descriptor.accessibilityLabel)
    }

    /// Colored provenance dot for a non-local block. Rime commits (local typing)
    /// stay unbadged so ordinary use looks exactly as before; external origins
    /// get a 6pt dot whose color matches the source family.
    private func originBadge(for origin: Origin) -> NSView? {
        let color: NSColor
        switch origin {
        // Local typing is ordinary use however it was composed, so it stays
        // unbadged; the dots mark text that came from somewhere else.
        case .rime, .localInput: return nil
        case .clipboard: color = RimeUI.color(0x10B981)          // local pasteboard — green
        case .remotePeer: color = RimeUI.color(0x9B8CFF)        // paired Mac — violet
        case .marine, .plugin, .processor, .mcp:
            color = RimeUI.color(0xF59E0B) // local action/transform/agent — amber
        case .http, .sse, .ssh: color = RimeUI.color(0x4A9FD8)  // network feed — blue
        }
        let dot = NSView()
        dot.wantsLayer = true
        dot.layer?.backgroundColor = color.cgColor
        dot.layer?.cornerRadius = BufferInlineMetrics.originBadgeSize / 2
        dot.translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            dot.widthAnchor.constraint(equalToConstant: BufferInlineMetrics.originBadgeSize),
            dot.heightAnchor.constraint(equalToConstant: BufferInlineMetrics.originBadgeSize),
        ])
        return dot
    }

    /// Dims each chip in proportion to how much of its life has passed, so an
    /// automatic send is visibly imminent rather than sudden. Values are
    /// clamped well short of invisible: a block the user can no longer read is
    /// worse than one that simply looks stale.
    func setAutoSendFade(_ fade: [UUID: Double]) {
        guard autoSendFade != fade else { return }
        autoSendFade = fade
        for (id, view) in standardBlockViews {
            let progress = fade[id] ?? 0
            view.alphaValue = 1 - 0.55 * CGFloat(min(max(progress, 0), 1))
        }
        for (id, view) in translationTargetChipViews {
            view.setAutoSendProgress(fade[id] ?? 0)
        }
    }

    private func chip(for block: BufferModel.Block,
                      index: Int,
                      selected: Bool = false) -> NSView {
        if renderedBlockIDs.count <= index {
            renderedBlockIDs.append(block.id)
        } else {
            renderedBlockIDs[index] = block.id
        }
        if let attachment = block.imageAttachment {
            let card = imageAttachmentChip(id: block.id, attachment: attachment)
            standardBlockViews[block.id] = card
            return card
        }
        let label = NSTextField(labelWithString: block.text)
        label.font = .systemFont(ofSize: 12)
        label.textColor = RimeUI.textPrimary
        label.lineBreakMode = .byTruncatingTail
        label.maximumNumberOfLines = 1
        label.toolTip = blockToolTip(block)

        let row = NSStackView(views: [label])
        row.spacing = BufferInlineMetrics.contentSpacing
        if let badge = originBadge(for: block.origin) {
            row.insertArrangedSubview(badge, at: 0)
            row.setCustomSpacing(BufferInlineMetrics.contentSpacing, after: badge)
        }
        if block.pluginMetadata?.incomplete == true {
            let progress = NSProgressIndicator()
            progress.style = .spinning
            progress.controlSize = .small
            progress.isDisplayedWhenStopped = false
            progress.toolTip = "插件正在生成，当前内容不可发送或编辑"
            progress.translatesAutoresizingMaskIntoConstraints = false
            NSLayoutConstraint.activate([
                progress.widthAnchor.constraint(equalToConstant: 10),
                progress.heightAnchor.constraint(equalToConstant: 10),
            ])
            row.addArrangedSubview(progress)
            progress.startAnimation(nil)
        }
        row.orientation = .horizontal
        row.alignment = .centerY

        let box = NSView()
        box.toolTip = blockToolTip(block)
        standardBlockViews[block.id] = box
        box.alphaValue = 1 - 0.55 * CGFloat(
            min(max(autoSendFade[block.id] ?? 0, 0), 1)
        )
        row.translatesAutoresizingMaskIntoConstraints = false
        box.addSubview(row)
        let underline = BlockUnderlineView()
        underline.apply(selected: selected, highlighted: false)
        underline.attach(to: box)
        NSLayoutConstraint.activate([
            row.leadingAnchor.constraint(equalTo: box.leadingAnchor),
            row.trailingAnchor.constraint(equalTo: box.trailingAnchor),
            row.centerYAnchor.constraint(equalTo: box.centerYAnchor),
            label.widthAnchor.constraint(lessThanOrEqualToConstant: 180),
            box.heightAnchor.constraint(equalToConstant: BufferInlineMetrics.itemHeight),
        ])
        return box
    }

    private func imageAttachmentChip(
        id: UUID, attachment: BufferModel.ImageAttachment
    ) -> NSView {
        let thumbnail = NSImageView()
        thumbnail.image = NSImage(data: attachment.pngData)
        thumbnail.imageScaling = .scaleProportionallyUpOrDown
        thumbnail.translatesAutoresizingMaskIntoConstraints = false
        thumbnail.widthAnchor.constraint(equalToConstant: 25).isActive = true
        thumbnail.heightAnchor.constraint(equalToConstant: 21).isActive = true

        let label = NSTextField(labelWithString: "公式图片")
        label.font = .systemFont(ofSize: 10, weight: .medium)
        label.textColor = RimeUI.textPrimary
        let remove = FirstMouseButton(title: "×", target: self,
                                      action: #selector(removeImageAttachment(_:)))
        remove.identifier = NSUserInterfaceItemIdentifier(id.uuidString)
        remove.isBordered = false
        remove.font = .systemFont(ofSize: 15)
        remove.toolTip = "移除图片"
        remove.setAccessibilityLabel("移除公式图片")
        let row = NSStackView(views: [thumbnail, label, remove])
        row.orientation = .horizontal
        row.alignment = .centerY
        row.spacing = 5
        row.edgeInsets = NSEdgeInsets(top: 2, left: 5, bottom: 2, right: 3)
        row.wantsLayer = true
        row.layer?.cornerRadius = 6
        row.layer?.backgroundColor = RimeUI.surface2.cgColor
        row.layer?.borderColor = RimeUI.border.cgColor
        row.layer?.borderWidth = 1
        row.toolTip = "\(attachment.pixelWidth) × \(attachment.pixelHeight) PNG · 点击 × 或按退格删除"
        return row
    }

    @objc private func removeImageAttachment(_ sender: NSButton) {
        guard let identifier = sender.identifier?.rawValue,
              let id = UUID(uuidString: identifier) else { return }
        onImageAttachmentRemove?(id)
    }

    private func blockToolTip(_ block: BufferModel.Block) -> String {
        guard let metadata = block.pluginMetadata else { return block.text }
        var lines = [metadata.title, metadata.targetSummary]
            .compactMap { value -> String? in
                guard let value,
                      !value.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
                    return nil
                }
                return value
            }
        if metadata.stale { lines.append("原投放目标已失效，接受前请重新确认") }
        if metadata.incomplete { lines.append("正在生成，完成并复核目标前不能发送") }
        if metadata.reviewedAsPlainText {
            lines.append("已人工确认并降级为普通文本；发送时不再绑定原目标")
        }
        lines.append(block.text)
        return lines.joined(separator: "\n")
    }

    private func messageChip(text: String) -> NSView {
        let label = NSTextField(labelWithString: text)
        label.font = .systemFont(ofSize: 11, weight: .semibold)
        label.textColor = .systemOrange
        label.lineBreakMode = .byTruncatingTail
        label.maximumNumberOfLines = 1
        label.toolTip = text

        let box = NSView()
        box.wantsLayer = true
        box.layer?.backgroundColor = NSColor.systemOrange.withAlphaComponent(0.12).cgColor
        box.layer?.cornerRadius = BufferInlineMetrics.messageCornerRadius
        label.translatesAutoresizingMaskIntoConstraints = false
        box.addSubview(label)
        NSLayoutConstraint.activate([
            label.leadingAnchor.constraint(
                equalTo: box.leadingAnchor,
                constant: BufferInlineMetrics.messageHorizontalInset
            ),
            label.trailingAnchor.constraint(
                equalTo: box.trailingAnchor,
                constant: -BufferInlineMetrics.messageHorizontalInset
            ),
            label.centerYAnchor.constraint(equalTo: box.centerYAnchor),
            label.widthAnchor.constraint(lessThanOrEqualToConstant: 240),
            box.heightAnchor.constraint(equalToConstant: BufferInlineMetrics.itemHeight),
        ])
        return box
    }

    private func configureIconButton(_ button: FirstMouseButton,
                                     symbolName: String,
                                     toolTip: String) {
        button.image = RimeUI.symbol(symbolName, pointSize: 13, weight: .semibold)
        button.image?.isTemplate = true
        button.imagePosition = .imageOnly
        button.imageScaling = .scaleProportionallyDown
        button.isBordered = false
        button.setButtonType(.momentaryChange)
        button.focusRingType = .none
        button.toolTip = toolTip
        button.contentTintColor = RimeUI.textSecondary
        button.wantsLayer = true
        button.layer?.cornerRadius = 6
        button.layer?.backgroundColor = NSColor.clear.cgColor
        button.translatesAutoresizingMaskIntoConstraints = false
        button.widthAnchor.constraint(equalToConstant: 24).isActive = true
        button.heightAnchor.constraint(equalToConstant: 24).isActive = true
    }

    /// A kept view leaves the arrangement but stays in the row, and so in the
    /// window: arranging it again costs it neither focus nor marked text.
    private func clearArrangedSubviews(of row: NSStackView,
                                       keeping kept: NSView? = nil) {
        row.arrangedSubviews.forEach {
            row.removeArrangedSubview($0)
            if $0 !== kept { $0.removeFromSuperview() }
        }
    }

    private func updatePreeditPresentation(text: String,
                                           cursorPosUTF8: Int) {
        guard !text.isEmpty else {
            preeditView.scrub()
            return
        }
        preeditView.update(text: text, cursorPosUTF8: cursorPosUTF8)
    }

    private func resetRailContents(keepingComposingField: Bool = false) {
        renderedInputPlaceholderVisible = false
        renderedIndependentOutputRows = false
        preeditView.scrub()
        translationSourceChipView?.scrub()
        translationTargetChipViews.values.forEach { $0.scrub() }
        translationMessageView?.scrub()
        translationThoughtLabel.stringValue = ""
        translationThoughtLabel.toolTip = nil
        translationThoughtLabel.setAccessibilityLabel(nil)
        translationTargetEmptyIcon.toolTip = nil
        translationTargetEmptyIcon.setAccessibilityLabel(nil)
        translationPagerView.scrub()
        clearArrangedSubviews(
            of: chipRow,
            keeping: keepingComposingField ? composingField : nil
        )
        standardBlockViews.removeAll()
        clearArrangedSubviews(of: translationSourceRow)
        syncComposingFieldRowLayout()
        for rail in translationTargetRails.values {
            rail.onCopy = nil
            clearArrangedSubviews(of: rail.row)
            rail.statusOverlay.removeFromSuperview()
            rail.scroll.removeFromSuperview()
        }
        loadingIndicator.stopAnimation(nil)
        translationLoadingActive = false
        translationSourceRoleView = nil
        translationTargetRoleView = nil
        translationSourceChipView = nil
        translationTargetRails.removeAll()
        renderedShowsSourceRail = true
        renderedAlternativeCount = 0
        renderedAlternativeIndex = 0
        let initialTargetRail = makeTranslationTargetRail(key: 0)
        translationTargetRails[0] = initialTargetRail
        renderedTranslationTargetRowKeys = [0]
        reconcileArrangedSubviews(
            [translationSourceScroll, initialTargetRail.scroll],
            in: translationContainer
        )
        translationTargetChipViews.removeAll()
        translationMessageView = nil
        renderedBlockIDs.removeAll(keepingCapacity: true)
    }

    private func updateChipDocumentSize() {
        let fit = chipRow.fittingSize
        let documentWidth = max(fit.width, chipScroll.contentSize.width)
        chipRow.setFrameSize(NSSize(width: documentWidth, height: 24))
        chipRow.needsLayout = true
        chipRow.layoutSubtreeIfNeeded()
    }

    private func updateTranslationDocumentSizes() {
        if renderedShowsSourceRail {
            updateDocumentSize(for: translationSourceRow, in: translationSourceScroll)
        }
        for key in renderedTranslationTargetRowKeys {
            guard let rail = translationTargetRails[key] else { continue }
            updateDocumentSize(for: rail.row, in: rail.scroll)
        }
    }

    private func updateDocumentSize(for row: NSStackView, in scroll: NSScrollView) {
        let fit = row.fittingSize
        let documentWidth = max(fit.width, scroll.contentSize.width)
        let documentHeight = max(fit.height, scroll.contentSize.height)
        row.setFrameSize(NSSize(width: documentWidth, height: documentHeight))
        row.needsLayout = true
        row.layoutSubtreeIfNeeded()
    }

    private func scrollTranslationRails(for phase: TranslationRailSnapshot.Phase) {
        if renderedShowsSourceRail {
            if !preeditView.renderedText.isEmpty,
               preeditView.superview === translationSourceRow,
               let caret = preeditView.caretRect(convertedTo: translationSourceRow) {
                scroll(rect: caret.insetBy(dx: -14, dy: 0),
                       row: translationSourceRow,
                       in: translationSourceScroll)
            } else {
                scrollToEnd(row: translationSourceRow, in: translationSourceScroll)
            }
        }
        for key in renderedTranslationTargetRowKeys {
            guard let rail = translationTargetRails[key] else { continue }
            if phase == .waiting || phase == .translating {
                scrollToEnd(row: rail.row, in: rail.scroll)
            } else {
                scrollToStart(in: rail.scroll)
            }
        }
    }

    private func scrollToStart(in scroll: NSScrollView) {
        scroll.contentView.scroll(to: .zero)
        scroll.reflectScrolledClipView(scroll.contentView)
    }

    private func scrollToEnd(row: NSView, in scroll: NSScrollView) {
        let maxX = max(0, row.frame.width - scroll.contentSize.width)
        scroll.contentView.scroll(to: NSPoint(x: maxX, y: 0))
        scroll.reflectScrolledClipView(scroll.contentView)
    }

    private func scroll(rect: NSRect, row: NSView, in scrollView: NSScrollView) {
        let maxX = max(0, row.frame.width - scrollView.contentSize.width)
        let visible = scrollView.contentView.bounds
        let exclusion = trailingActionExclusion(for: scrollView)
        let safeVisibleWidth = max(1, visible.width - exclusion)
        let safeVisibleMaxX = visible.minX + safeVisibleWidth
        var targetX = visible.minX
        if rect.minX < visible.minX {
            targetX = max(0, rect.minX)
        } else if rect.maxX > safeVisibleMaxX {
            targetX = max(0, min(maxX, rect.maxX - safeVisibleWidth))
        } else {
            targetX = min(max(0, visible.minX), maxX)
        }
        scrollView.contentView.scroll(to: NSPoint(x: targetX, y: 0))
        scrollView.reflectScrolledClipView(scrollView.contentView)
    }

    private func trailingActionExclusion(for scrollView: NSScrollView) -> CGFloat {
        if !translationContainer.isHidden,
           !renderedTranslationTargetRowKeys.isEmpty,
           scrollView === translationSourceScroll {
            return sourceTrailingActionExclusionWidth
        }
        guard trailingActionExclusionWidth > 0 else { return 0 }
        if translationContainer.isHidden {
            return scrollView === chipScroll ? trailingActionExclusionWidth : 0
        }
        if renderedTranslationTargetRowKeys.isEmpty {
            return scrollView === translationSourceScroll
                ? trailingActionExclusionWidth
                : 0
        }
        return renderedTranslationTargetRowKeys.contains { key in
            translationTargetRails[key]?.scroll === scrollView
        } ? trailingActionExclusionWidth : 0
    }

    private func scrollChipsToInsertionPoint() {
        // Under another input method the composing field is the insertion
        // point, and it can stand before later blocks. Whichever offset the
        // rules below pick, the field the user types into ends up in view.
        defer { revealComposingFieldInChipRow() }
        let maxX = max(0, chipRow.frame.width - chipScroll.contentSize.width)
        if BufferModel.shared.loadingMessage?.trimmingCharacters(in: .whitespacesAndNewlines)
            .isEmpty == false {
            chipScroll.contentView.scroll(to: NSPoint(x: maxX, y: 0))
            chipScroll.reflectScrolledClipView(chipScroll.contentView)
            return
        }
        guard BufferModel.shared.active else {
            chipScroll.contentView.scroll(to: NSPoint(x: maxX, y: 0))
            chipScroll.reflectScrolledClipView(chipScroll.contentView)
            return
        }

        let caretFrame: NSRect
        if !preeditView.renderedText.isEmpty,
           preeditView.superview === chipRow,
           let preeditCaret = preeditView.caretRect(convertedTo: chipRow) {
            caretFrame = preeditCaret.insetBy(dx: -14, dy: 0)
        } else {
            caretFrame = caretView.convert(caretView.bounds, to: chipRow)
                .insetBy(dx: -14, dy: 0)
        }
        scroll(rect: caretFrame, row: chipRow, in: chipScroll)
    }

    /// Leaves the offset alone when the field is already in view.
    private func revealComposingFieldInChipRow() {
        guard composingField.superview === chipRow else { return }
        scroll(
            rect: composingField.frame.insetBy(dx: -chipRow.spacing, dy: 0),
            row: chipRow,
            in: chipScroll
        )
    }

    private func applyAppearance() {
        layer?.cornerRadius = RimeUI.isLiquidGlass ? 12 : 6
        layer?.cornerCurve = .continuous
        layer?.backgroundColor = (RimeUI.usesLiquidGlassTransparency
            ? NSColor.clear : RimeUI.candidateBackgroundColor).cgColor
        layer?.borderColor = RimeUI.borderStrong.cgColor
        translationSourceScroll.layer?.backgroundColor = RimeUI.bufferSourceRail.cgColor
        chipScroll.updateActionMask()
        translationSourceScroll.updateActionMask()
        for rail in translationTargetRails.values {
            rail.scroll.updateActionMask()
            rail.scroll.layer?.backgroundColor = RimeUI.bufferTargetRail.cgColor
            rail.scroll.layer?.borderWidth = renderedIndependentOutputRows ? 1 : 0
            rail.scroll.layer?.borderColor = renderedIndependentOutputRows
                ? RimeUI.borderStrong.cgColor : nil
        }
        caretView.layer?.backgroundColor = RimeUI.accentBlue.cgColor
        preeditView.applyAppearance()
        enterHoldProgressLayer.backgroundColor = RimeUI.accentBlue.cgColor
        emptyLabel.textColor = RimeUI.isDark ? RimeUI.textSecondary : RimeUI.textMuted
        translationSourceEmptyLabel.textColor = RimeUI.textSecondary
        translationTargetEmptyIcon.contentTintColor = RimeUI.textSecondary
        translationThoughtLabel.textColor = RimeUI.textSecondary
        translationPagerView.applyAppearance()
    }

    private func startCaretBlinking() {
        if !preeditView.renderedText.isEmpty {
            caretView.layer?.removeAnimation(forKey: "bufferCaretBlink")
            caretView.layer?.opacity = 1
            preeditView.setCaretBlinking(true)
            return
        }
        preeditView.setCaretBlinking(false)
        guard caretView.layer?.animation(forKey: "bufferCaretBlink") == nil else { return }
        caretView.layer?.opacity = 1
        let animation = CABasicAnimation(keyPath: "opacity")
        animation.fromValue = 1
        animation.toValue = 0.15
        animation.duration = 0.58
        animation.autoreverses = true
        animation.repeatCount = .infinity
        animation.timingFunction = CAMediaTimingFunction(name: .easeInEaseOut)
        caretView.layer?.add(animation, forKey: "bufferCaretBlink")
    }

    private func stopCaretBlinking() {
        caretView.layer?.removeAnimation(forKey: "bufferCaretBlink")
        caretView.layer?.opacity = 1
        preeditView.setCaretBlinking(false)
    }

}

func runBufferInlineNoLeadingControlProbe() -> Bool {
    BufferInlineView.runNoLeadingControlProbe()
}

func runBufferInlineTrailingActionExclusionProbe() -> Bool {
    BufferInlineView.runTrailingActionExclusionProbe()
}

func runBufferInlineComposingFieldSourceRowProbe() -> Bool {
    BufferInlineView.runComposingFieldSourceRowProbe()
}

func runBufferInlineLongRailAndLoadingProbe() -> Bool {
    BufferInlineView.runLongRailAndLoadingProbe()
}

func runBufferInlineComposingFieldDefaultRailProbe() -> Bool {
    BufferInlineView.runComposingFieldDefaultRailProbe()
}

/// A button that works on the first click inside a never-key panel.
class FirstMouseButton: NSButton {
    // AppKit's button alignment insets can enlarge the frame beyond our 22pt
    // constraints. Custom chrome and hit areas use the same exact square.
    override var alignmentRectInsets: NSEdgeInsets { NSEdgeInsetsZero }
    var usesPrimarySurface = false
    var showsPersistentInteractionSurface = false {
        didSet { refreshInteractionAppearance() }
    }
    private var pointerTrackingArea: NSTrackingArea?
    private var pointerHovered = false
    private var pointerPressed = false
    private var previewPointerState: BufferWorkbenchPointerState?

    override var isEnabled: Bool {
        didSet {
            guard oldValue != isEnabled else { return }
            if !isEnabled { pointerPressed = false }
            if pointerHovered {
                BufferWorkbenchPointerRules.cursor(enabled: isEnabled).cursor.set()
            }
            refreshInteractionAppearance()
        }
    }

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        configurePointerFeedback()
    }

    required init?(coder: NSCoder) {
        super.init(coder: coder)
        configurePointerFeedback()
    }

    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        if let pointerTrackingArea { removeTrackingArea(pointerTrackingArea) }
        let area = NSTrackingArea(
            rect: .zero,
            options: [.mouseEnteredAndExited, .activeAlways, .inVisibleRect],
            owner: self,
            userInfo: nil
        )
        addTrackingArea(area)
        pointerTrackingArea = area
    }

    override func resetCursorRects() {
        super.resetCursorRects()
        addCursorRect(bounds, cursor: BufferWorkbenchPointerRules.cursor(
            enabled: isEnabled
        ).cursor)
    }

    override func mouseEntered(with event: NSEvent) {
        pointerHovered = true
        BufferWorkbenchPointerRules.cursor(enabled: isEnabled).cursor.set()
        refreshInteractionAppearance()
    }

    override func mouseExited(with event: NSEvent) {
        pointerHovered = false
        NSCursor.arrow.set()
        refreshInteractionAppearance()
    }

    override func mouseDown(with event: NSEvent) {
        guard isEnabled else { return }
        setPointerPressed(true)
        defer { setPointerPressed(false) }
        super.mouseDown(with: event)
    }

    func setPointerPressed(_ pressed: Bool) {
        pointerPressed = pressed
        refreshInteractionAppearance()
    }

    func refreshInteractionAppearance() {
        let state = previewPointerState ?? BufferWorkbenchPointerRules.state(
            enabled: isEnabled,
            hovered: pointerHovered,
            pressed: pointerPressed
        )
        wantsLayer = true
        layer?.cornerRadius = RimeUI.isLiquidGlass ? 12 : 6
        layer?.cornerCurve = .continuous
        if usesPrimarySurface {
            let background: NSColor
            switch state {
            case .disabled:
                background = RimeUI.surface2
            case .idle:
                background = RimeUI.accentBlue
            case .hovered:
                background = RimeUI.accentBlue.blended(
                    withFraction: 0.10,
                    of: RimeUI.accentForegroundColor
                ) ?? RimeUI.accentBlue
            case .pressed:
                background = RimeUI.accentBlue.blended(
                    withFraction: 0.16,
                    of: .black
                ) ?? RimeUI.accentBlue
            }
            layer?.backgroundColor = background.cgColor
            layer?.borderColor = (state == .disabled
                ? RimeUI.border
                : RimeUI.accentBlue).cgColor
            layer?.borderWidth = 1 / max(window?.backingScaleFactor ?? 2, 1)
        } else if showsPersistentInteractionSurface {
            let background: NSColor
            let border: NSColor
            switch state {
            case .idle:
                background = RimeUI.isLiquidGlass
                    ? NSColor.labelColor.withAlphaComponent(0.035)
                    : RimeUI.surface2.withAlphaComponent(0.78)
                border = RimeUI.border.withAlphaComponent(0.82)
            case .hovered:
                background = BufferWorkbenchPointerRules.backgroundColor(for: state)
                border = BufferWorkbenchPointerRules.borderColor(for: state)
            case .pressed:
                background = BufferWorkbenchPointerRules.backgroundColor(for: state)
                border = BufferWorkbenchPointerRules.borderColor(for: state)
            case .disabled:
                background = RimeUI.isLiquidGlass
                    ? NSColor.clear : RimeUI.surface2.withAlphaComponent(0.34)
                border = RimeUI.border.withAlphaComponent(0.40)
            }
            layer?.backgroundColor = background.cgColor
            layer?.borderColor = border.cgColor
            layer?.borderWidth = 1 / max(window?.backingScaleFactor ?? 2, 1)
        } else {
            layer?.backgroundColor = BufferWorkbenchPointerRules
                .backgroundColor(for: state).cgColor
            layer?.borderColor = BufferWorkbenchPointerRules
                .borderColor(for: state).cgColor
            layer?.borderWidth = (state == .idle || state == .disabled)
                ? 0
                : 1 / max(window?.backingScaleFactor ?? 2, 1)
        }
        window?.invalidateCursorRects(for: self)
    }

    func setPreviewPointerState(_ state: BufferWorkbenchPointerState?) {
        previewPointerState = state
        refreshInteractionAppearance()
    }

    private func configurePointerFeedback() {
        wantsLayer = true
        layer?.masksToBounds = true
        refreshInteractionAppearance()
    }
}

final class HoldProgressButton: FirstMouseButton {
    var holdDuration: TimeInterval = 0.6

    private var holdStartedAt: CFAbsoluteTime = 0
    private var completed = false
    private var externalProgressActive = false
    private var progressAmount: CGFloat = 0
    private var progressVisible = false

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        setupProgressDrawing()
    }

    required init?(coder: NSCoder) {
        super.init(coder: coder)
        setupProgressDrawing()
    }

    override func layout() {
        super.layout()
        needsDisplay = true
    }

    override func draw(_ dirtyRect: NSRect) {
        super.draw(dirtyRect)
        drawIconFillProgress()
    }

    override func mouseDown(with event: NSEvent) {
        guard isEnabled else { return }
        setPointerPressed(true)
        defer { setPointerPressed(false) }
        externalProgressActive = false
        beginHold()

        var tracking = true
        while tracking {
            if !completed {
                updateHoldProgress()
            }

            guard let window,
                  let next = window.nextEvent(
                    matching: NSEvent.EventTypeMask([.leftMouseDragged, .leftMouseUp]),
                    until: Date(timeIntervalSinceNow: 1.0 / 60.0),
                    inMode: .eventTracking,
                    dequeue: true
                  ) else {
                continue
            }

            switch next.type {
            case .leftMouseDragged:
                let point = convert(next.locationInWindow, from: nil)
                if !bounds.insetBy(dx: -8, dy: -8).contains(point), !completed {
                    cancelHold()
                    tracking = false
                }
            case .leftMouseUp:
                tracking = false
            default:
                break
            }
        }

        resetProgressAfterTracking()
    }

    func setExternalProgress(_ progress: Double?) {
        guard let progress else {
            guard externalProgressActive else { return }
            externalProgressActive = false
            setIconProgress(0, visible: false)
            return
        }

        externalProgressActive = true
        let clamped = CGFloat(min(max(progress, 0), 1))
        setIconProgress(clamped, visible: clamped > 0)
    }

    private func setupProgressDrawing() {
        wantsLayer = true
    }

    private func beginHold() {
        completed = false
        holdStartedAt = CFAbsoluteTimeGetCurrent()
        setIconProgress(0, visible: true)
    }

    private func updateHoldProgress() {
        let elapsed = CFAbsoluteTimeGetCurrent() - holdStartedAt
        let progress = min(max(elapsed / max(holdDuration, 0.1), 0), 1)
        setIconProgress(CGFloat(progress), visible: true)
        if progress >= 1 {
            completed = true
            sendAction(action, to: target)
        }
    }

    private func cancelHold() {
        completed = false
        setIconProgress(0, visible: false)
    }

    private func resetProgressAfterTracking() {
        if completed {
            setIconProgress(1, visible: true)
        }
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.12) { [weak self] in
            guard let self, !self.externalProgressActive else { return }
            self.setIconProgress(0, visible: false)
            self.completed = false
        }
    }

    private func setIconProgress(_ progress: CGFloat, visible: Bool) {
        progressAmount = min(max(progress, 0), 1)
        progressVisible = visible
        needsDisplay = true
    }

    private func drawIconFillProgress() {
        guard progressVisible,
              progressAmount > 0,
              let symbol = image,
              let tinted = tintedSymbolImage(symbol, color: RimeUI.accentBlue) else {
            return
        }

        let rect = iconRect(for: symbol)
        guard rect.width > 0, rect.height > 0 else { return }

        let fillHeight = rect.height * progressAmount
        let clipRect = isFlipped
            ? NSRect(x: rect.minX, y: rect.maxY - fillHeight, width: rect.width, height: fillHeight)
            : NSRect(x: rect.minX, y: rect.minY, width: rect.width, height: fillHeight)

        NSGraphicsContext.saveGraphicsState()
        clipRect.clip()
        tinted.draw(in: rect,
                    from: NSRect(origin: .zero, size: tinted.size),
                    operation: .sourceOver,
                    fraction: 1,
                    respectFlipped: true,
                    hints: nil)
        NSGraphicsContext.restoreGraphicsState()
    }

    private func iconRect(for symbol: NSImage) -> NSRect {
        let maxSide = max(1, min(bounds.width, bounds.height) - 8)
        let imageSize = symbol.size
        guard imageSize.width > 0, imageSize.height > 0 else { return .zero }

        let scale = min(1, maxSide / max(imageSize.width, imageSize.height))
        let drawSize = NSSize(width: imageSize.width * scale,
                              height: imageSize.height * scale)
        return NSRect(x: bounds.midX - drawSize.width / 2,
                      y: bounds.midY - drawSize.height / 2,
                      width: drawSize.width,
                      height: drawSize.height)
    }

    private func tintedSymbolImage(_ symbol: NSImage, color: NSColor) -> NSImage? {
        let image = NSImage(size: symbol.size)
        image.lockFocus()
        let rect = NSRect(origin: .zero, size: symbol.size)
        symbol.draw(in: rect,
                    from: .zero,
                    operation: .sourceOver,
                    fraction: 1,
                    respectFlipped: false,
                    hints: nil)
        color.set()
        rect.fill(using: .sourceAtop)
        image.unlockFocus()
        image.isTemplate = false
        return image
    }
}


extension BufferInlineView: NSTextFieldDelegate {
    /// Return commits the phrase; Escape abandons it. Both are handled here
    /// rather than through the field's action, which does not fire for Return
    /// inside a nonactivating panel.
    func control(_ control: NSControl,
                 textView: NSTextView,
                 doCommandBy commandSelector: Selector) -> Bool {
        guard control === composingFieldControl else { return false }
        switch commandSelector {
        case #selector(NSResponder.insertNewline(_:)):
            composingFieldCommitted()
            return true
        case #selector(NSResponder.cancelOperation(_:)):
            clearComposingField()
            return true
        default:
            return false
        }
    }
}
