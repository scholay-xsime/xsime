import RimesCore
import UIKit
#if KEYBOARD_LAYOUT_TESTS
@testable import RIMES
#endif

/// 信箱 in the keyboard: what the user's computers sent, the latest first. A tap puts a text into
/// the Buffer, or straight into the app while the Buffer is off. Only the rows on the screen are read,
/// and only the beginning of each.
final class DeviceInboxPanel: UIView, UITableViewDataSource, UITableViewDelegate {
    var onSelect: ((String) -> Void)?, onDelete: ((String) -> Void)?
    /// The action a tap would not do now: straight into the app with the Buffer on, into the Buffer with it off.
    var onOther: ((String) -> Void)?
    /// Whether the Buffer is on, asked when the list is shown and when a row's menu opens.
    /// 存进胶囊: the text becomes a note.
    var onKeep: ((String) -> Void)?
    var bufferOn: () -> Bool = { true }
    private var shownBufferOn = true
    private let note = UILabel(), empty = UILabel(), table = UITableView(frame: .zero, style: .plain)
    private var store: DeviceInboxStore?
    private var items: [DeviceInboxStore.Item] = []
    private var fresh: Set<String> = []
    private var canDelete = false

    override init(frame: CGRect) {
        super.init(frame: frame)
        note.font = .systemFont(ofSize: 13); note.textColor = .secondaryLabel; note.numberOfLines = 2
        note.accessibilityIdentifier = "keyboard.inbox.note"
        empty.font = .systemFont(ofSize: 14); empty.textColor = .secondaryLabel; empty.numberOfLines = 0; empty.textAlignment = .center
        empty.accessibilityIdentifier = "keyboard.inbox.empty"
        table.dataSource = self; table.delegate = self; table.rowHeight = 62
        table.backgroundColor = .clear; table.layer.cornerRadius = 9; table.layer.cornerCurve = .continuous
        table.register(UITableViewCell.self, forCellReuseIdentifier: "text")
        table.accessibilityIdentifier = "keyboard.inbox.texts"
        for item in [note, empty, table] { addSubview(item) }
    }
    required init?(coder: NSCoder) { fatalError() }

    /// `empty` stands in place of the list while there is none.
    func update(_ items: [DeviceInboxStore.Item], in store: DeviceInboxStore, fresh: Set<String>, canDelete: Bool, note: String, empty: String) {
        self.note.text = items.isEmpty ? nil : note
        self.empty.text = empty; self.empty.isHidden = !items.isEmpty; table.isHidden = items.isEmpty
        let on = bufferOn()
        let isSame = items.map(\.id) == self.items.map(\.id) && fresh == self.fresh && canDelete == self.canDelete && on == shownBufferOn
        shownBufferOn = on
        self.store = store; self.items = items; self.fresh = fresh; self.canDelete = canDelete
        if !isSame { table.reloadData() }
        setNeedsLayout()
    }

    func redact() { store = nil; items = []; fresh = []; note.text = nil; empty.text = nil; table.reloadData() }

    override func layoutSubviews() {
        super.layoutSubviews()
        let height = note.text?.isEmpty == false ? ceil(note.sizeThatFits(CGSize(width: bounds.width, height: .greatestFiniteMagnitude)).height) : 0
        note.frame = CGRect(x: 0, y: 0, width: bounds.width, height: height)
        let top = height == 0 ? 0 : height + 6
        table.frame = CGRect(x: 0, y: top, width: bounds.width, height: max(0, bounds.height - top))
        empty.frame = bounds.insetBy(dx: 8, dy: 0)
    }

    func tableView(_ tableView: UITableView, numberOfRowsInSection section: Int) -> Int { items.count }

    func tableView(_ tableView: UITableView, cellForRowAt indexPath: IndexPath) -> UITableViewCell {
        let item = items[indexPath.row], cell = tableView.dequeueReusableCell(withIdentifier: "text", for: indexPath)
        let isFresh = fresh.contains(item.id), preview = store?.preview(item)
        cell.backgroundColor = .secondarySystemGroupedBackground
        var content = UIListContentConfiguration.subtitleCell()
        content.directionalLayoutMargins = .init(top: 5, leading: 10, bottom: 5, trailing: 4)
        content.image = UIImage(systemName: "circle.fill", withConfiguration: UIImage.SymbolConfiguration(pointSize: 7))
        content.imageProperties.tintColor = isFresh ? .systemTeal : .clear
        content.imageToTextPadding = 7
        let words = NSMutableAttributedString()
        if let title = preview?.title, !title.isEmpty {
            words.append(NSAttributedString(string: title + "  ", attributes: [.font: UIFont.systemFont(ofSize: 13, weight: .semibold), .foregroundColor: UIColor.label]))
        }
        let excerpt = preview.map { $0.excerpt.isEmpty ? L("（空白文字）", "(blank text)") : $0.excerpt } ?? L("这条读不出来。", "This one cannot be read.")
        words.append(NSAttributedString(string: excerpt, attributes: [.font: UIFont.systemFont(ofSize: 13), .foregroundColor: preview == nil ? UIColor.secondaryLabel : .label]))
        content.attributedText = words
        content.textProperties.numberOfLines = 2
        content.secondaryText = preview.map { "\($0.deviceName) · \(item.receivedAt.formatted(.relative(presentation: .named).locale(Locale(identifier: L("zh-Hans", "en"))))) · " + L("\($0.characters) 字", "\($0.characters) characters") }
        content.secondaryTextProperties.font = .systemFont(ofSize: 11); content.secondaryTextProperties.color = .secondaryLabel
        content.secondaryTextProperties.numberOfLines = 1
        content.textToSecondaryTextVerticalPadding = 2
        cell.contentConfiguration = content
        cell.accessibilityIdentifier = "keyboard.inbox.text"
        cell.accessibilityLabel = [isFresh ? L("新", "New") : nil, words.string, content.secondaryText].compactMap { $0 }.joined(separator: "，")
        let id = item.id
        cell.accessibilityHint = TakenTextMenu.tapHint(bufferOn: shownBufferOn)
        cell.accessibilityCustomActions = TakenTextMenu.accessibilityActions(bufferOn: shownBufferOn, canDelete: canDelete, extra: [(TakenTextMenu.keepTitle, "square.and.arrow.down", { [weak self] in self?.onKeep?(id) })],
            other: { [weak self] in self?.onOther?(id) }, delete: { [weak self] in self?.onDelete?(id) })
        let remove = UIButton(type: .system); remove.frame.size = CGSize(width: 36, height: 40)
        remove.setImage(UIImage(systemName: "trash"), for: .normal)
        remove.accessibilityLabel = L("删除这条文字", "Delete this text")
        remove.accessibilityIdentifier = "keyboard.inbox.delete"
        remove.addAction(UIAction { [weak self] _ in self?.onDelete?(item.id) }, for: .touchUpInside)
        cell.accessoryView = canDelete ? remove : nil
        return cell
    }

    /// What holding the text with this id offers.
    func menu(for id: String) -> UIMenu? {
        guard items.contains(where: { $0.id == id }) else { return nil }
        return TakenTextMenu.menu(bufferOn: bufferOn(), canDelete: canDelete, extra: [(TakenTextMenu.keepTitle, "square.and.arrow.down", { [weak self] in self?.onKeep?(id) })],
            other: { [weak self] in self?.onOther?(id) }, delete: { [weak self] in self?.onDelete?(id) })
    }
    func tableView(_ tableView: UITableView, contextMenuConfigurationForRowAt indexPath: IndexPath, point: CGPoint) -> UIContextMenuConfiguration? {
        guard items.indices.contains(indexPath.row), let menu = menu(for: items[indexPath.row].id) else { return nil }
        return UIContextMenuConfiguration(identifier: nil, previewProvider: nil) { _ in menu }
    }
    func tableView(_ tableView: UITableView, didSelectRowAt indexPath: IndexPath) {
        tableView.deselectRow(at: indexPath, animated: true)
        guard items.indices.contains(indexPath.row) else { return }
        onSelect?(items[indexPath.row].id)
    }
}
