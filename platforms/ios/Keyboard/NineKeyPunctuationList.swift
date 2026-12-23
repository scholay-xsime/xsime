import UIKit
#if KEYBOARD_LAYOUT_TESTS
@testable import RIMES
#endif
import RimesCore

/// The nine-key layout's left column: one cap spanning the top three rows that
/// scrolls through the marks, one tap per mark. Rows are separated by hairlines,
/// as in the reference.
final class NineKeyPunctuationList: UIView {
    static let chineseMarks = ["，", "。", "？", "！", "…", "、", "：", "；", "“", "”", "（", "）", "《", "》", "～", "·"]
    var onSelect: ((String) -> Void)?
    var theme: StatusSkin = .rhino { didSet { if oldValue != theme { setNeedsDisplay(); restyle() } } }
    var legacyKey = false { didSet { if oldValue != legacyKey { setNeedsDisplay() } } }
    var marks: [String] = NineKeyPunctuationList.chineseMarks { didSet { if oldValue != marks { rebuild() } } }
    private let scroll = UIScrollView()
    private(set) var buttons: [UIButton] = []
    private var separators: [UIView] = []
    override init(frame: CGRect) {
        super.init(frame: frame)
        backgroundColor = .clear; isOpaque = false; contentMode = .redraw
        scroll.showsVerticalScrollIndicator = false; scroll.alwaysBounceVertical = true
        scroll.delaysContentTouches = false
        if #available(iOS 26, *) {
            scroll.topEdgeEffect.isHidden = true; scroll.bottomEdgeEffect.isHidden = true
            scroll.leftEdgeEffect.isHidden = true; scroll.rightEdgeEffect.isHidden = true
        }
        addSubview(scroll)
        accessibilityIdentifier = "keyboard.nineKey.punctuation"
        rebuild()
        registerForTraitChanges([UITraitUserInterfaceStyle.self]) { (list: NineKeyPunctuationList, _: UITraitCollection) in list.setNeedsDisplay(); list.restyle() }
    }
    required init?(coder: NSCoder) { fatalError() }
    private func rebuild() {
        buttons.forEach { $0.removeFromSuperview() }; separators.forEach { $0.removeFromSuperview() }
        buttons = marks.map { mark in
            let button = UIButton(type: .custom)
            button.setTitle(mark, for: .normal)
            button.titleLabel?.font = .chineseMarks(ofSize: 20, weight: .regular)
            button.accessibilityIdentifier = "keyboard.nineKey.punctuation.\(mark)"
            button.accessibilityLabel = mark
            button.accessibilityTraits = .keyboardKey
            button.addAction(UIAction { [weak self] _ in self?.onSelect?(mark) }, for: .touchUpInside)
            scroll.addSubview(button)
            return button
        }
        separators = marks.dropLast().map { _ in let line = UIView(); scroll.addSubview(line); return line }
        restyle(); scroll.contentOffset = .zero; setNeedsLayout()
    }
    private func restyle() {
        let palette = theme.palette
        for button in buttons {
            button.setTitleColor(palette.ink, for: .normal)
            button.setTitleColor(palette.accentInk, for: .highlighted)
            button.setBackgroundImage(Self.fill(palette.accent), for: .highlighted)
        }
        separators.forEach { $0.backgroundColor = palette.ink.withAlphaComponent(0.12) }
    }
    private static func fill(_ color: UIColor) -> UIImage {
        UIGraphicsImageRenderer(size: CGSize(width: 1, height: 1)).image { _ in color.setFill(); UIRectFill(CGRect(x: 0, y: 0, width: 1, height: 1)) }
    }
    /// Height of one mark's row: the column shows `NineKeyProportions.visiblePunctuation` marks at once.
    var rowHeight: CGFloat { max(1, cap.height / NineKeyProportions.visiblePunctuation) }
    private var cap: CGRect { KeycapStyle.pixelSnapped(bounds).insetBy(dx: 0, dy: 0.5) }
    override func layoutSubviews() {
        super.layoutSubviews()
        scroll.frame = cap
        let path = UIBezierPath(roundedRect: scroll.bounds, cornerRadius: KeycapStyle.cornerRadius)
        let mask = (scroll.layer.mask as? CAShapeLayer) ?? CAShapeLayer()
        mask.path = path.cgPath; scroll.layer.mask = mask
        let row = rowHeight, inset: CGFloat = 8, scale = max(1, traitCollection.displayScale)
        for (index, button) in buttons.enumerated() {
            button.frame = CGRect(x: 0, y: CGFloat(index) * row, width: cap.width, height: row)
        }
        for (index, line) in separators.enumerated() {
            line.frame = CGRect(x: inset, y: CGFloat(index + 1) * row - 0.5 / scale, width: max(0, cap.width - 2 * inset), height: 1 / scale)
        }
        scroll.contentSize = CGSize(width: cap.width, height: row * CGFloat(buttons.count))
    }
    override func draw(_ rect: CGRect) {
        KeycapStyle.draw(in: bounds, pressed: false, theme: theme, functional: true, legacy: legacyKey)
    }
}
