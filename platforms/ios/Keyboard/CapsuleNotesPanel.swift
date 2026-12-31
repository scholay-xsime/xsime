import UIKit
#if KEYBOARD_LAYOUT_TESTS
@testable import RIMES
#endif

/// 胶囊 › 笔记 in the keyboard: the texts the user keeps, the last changed first. A tap follows the
/// Buffer's switch, as in the other lists; holding a note offers the other way, editing and deleting.
/// The key at the top keeps what is in the Buffer now.
final class CapsuleNotesPanel: UIView, UITableViewDataSource, UITableViewDelegate {
    var onSelect: ((UUID) -> Void)?, onOther: ((UUID) -> Void)?, onEdit: ((UUID) -> Void)?, onDelete: ((UUID) -> Void)?
    var onSave: (() -> Void)?
    /// Whether the Buffer is on, asked when the list is shown and when a row's menu opens.
    var bufferOn: () -> Bool = { true }
    let save = UIButton(type: .system)
    private let empty = UILabel(), table = UITableView(frame: .zero, style: .plain)
    private var items: [CapsuleNoteStore.Item] = []
    private var shownBufferOn = true

    override init(frame: CGRect) {
        super.init(frame: frame)
        save.titleLabel?.font = .systemFont(ofSize: 13); save.contentHorizontalAlignment = .leading
        save.setImage(UIImage(systemName: "square.and.arrow.down", withConfiguration: UIImage.SymbolConfiguration(pointSize: 13)), for: .normal)
        save.configuration = nil; save.titleEdgeInsets = .init(top: 0, left: 6, bottom: 0, right: 0)
        save.accessibilityIdentifier = "keyboard.notes.save"
        save.addAction(UIAction { [weak self] _ in self?.onSave?() }, for: .touchUpInside)
        empty.font = .systemFont(ofSize: 14); empty.textColor = .secondaryLabel; empty.textAlignment = .center
        empty.accessibilityIdentifier = "keyboard.notes.empty"
        table.dataSource = self; table.delegate = self; table.rowHeight = 50
        table.backgroundColor = .clear; table.layer.cornerRadius = 9; table.layer.cornerCurve = .continuous
        table.register(UITableViewCell.self, forCellReuseIdentifier: "note")
        table.accessibilityIdentifier = "keyboard.notes.list"
        for item in [save, empty, table] { addSubview(item) }
    }
    required init?(coder: NSCoder) { fatalError() }

    /// `saveTitle` names what the key at the top does now; nil takes the key away.
    func update(_ items: [CapsuleNoteStore.Item], saveTitle: String?, saveEnabled: Bool, empty: String) {
        let on = bufferOn()
        let isSame = items == self.items && on == shownBufferOn
        self.items = items; shownBufferOn = on
        save.isHidden = saveTitle == nil; save.setTitle(saveTitle, for: .normal); save.isEnabled = saveEnabled
        self.empty.text = empty; self.empty.isHidden = !items.isEmpty; table.isHidden = items.isEmpty
        if !isSame { table.reloadData() }
        setNeedsLayout()
    }

    func redact() { items = []; table.reloadData() }

    override func layoutSubviews() {
        super.layoutSubviews()
        let top: CGFloat = save.isHidden ? 0 : 36
        save.frame = CGRect(x: 4, y: 0, width: max(0, bounds.width - 8), height: 32)
        table.frame = CGRect(x: 0, y: top, width: bounds.width, height: max(0, bounds.height - top))
        empty.frame = CGRect(x: 8, y: top, width: max(0, bounds.width - 16), height: max(0, bounds.height - top))
    }

    func tableView(_ tableView: UITableView, numberOfRowsInSection section: Int) -> Int { items.count }

    func tableView(_ tableView: UITableView, cellForRowAt indexPath: IndexPath) -> UITableViewCell {
        let item = items[indexPath.row], cell = tableView.dequeueReusableCell(withIdentifier: "note", for: indexPath)
        cell.backgroundColor = .secondarySystemGroupedBackground
        var content = UIListContentConfiguration.subtitleCell()
        content.directionalLayoutMargins = .init(top: 5, leading: 12, bottom: 5, trailing: 8)
        content.text = item.heading; content.textProperties.font = .systemFont(ofSize: 13, weight: .semibold); content.textProperties.numberOfLines = 1
        content.secondaryText = item.preview.isEmpty ? nil : item.preview
        content.secondaryTextProperties.font = .systemFont(ofSize: 12); content.secondaryTextProperties.color = .secondaryLabel
        content.secondaryTextProperties.numberOfLines = 1; content.textToSecondaryTextVerticalPadding = 2
        cell.contentConfiguration = content
        cell.accessibilityIdentifier = "keyboard.notes.note"
        cell.accessibilityLabel = [item.heading, item.preview].filter { !$0.isEmpty }.joined(separator: "，")
        cell.accessibilityHint = TakenTextMenu.tapHint(bufferOn: shownBufferOn)
        let id = item.id
        cell.accessibilityCustomActions = TakenTextMenu.accessibilityActions(bufferOn: shownBufferOn, canDelete: true,
            extra: [(TakenTextMenu.editTitle, "pencil", { [weak self] in self?.onEdit?(id) })],
            other: { [weak self] in self?.onOther?(id) }, delete: { [weak self] in self?.onDelete?(id) })
        return cell
    }

    /// What holding the note with this id offers.
    func menu(for id: UUID) -> UIMenu? {
        guard items.contains(where: { $0.id == id }) else { return nil }
        return TakenTextMenu.menu(bufferOn: bufferOn(), canDelete: true, extra: [(TakenTextMenu.editTitle, "pencil", { [weak self] in self?.onEdit?(id) })],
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
