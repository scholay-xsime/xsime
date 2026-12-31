import RimesCore
import UIKit
#if KEYBOARD_LAYOUT_TESTS
@testable import RIMES
#endif

/// 信箱 › 电脑 in the keyboard: a row for each paired computer with its two actions, 发送 (what is in
/// the Buffer goes to it) and 取剪贴板 (it is asked, on that tap only, for the text on its clipboard).
/// What a computer gave is listed under it, and is taken like any other text of 胶囊 or 信箱. The list
/// is only what this view was handed: nothing of it is kept anywhere.
final class DeviceComputersPanel: UIView, UITableViewDataSource, UITableViewDelegate {
    /// What is known of a computer's clipboard.
    enum Fetch: Equatable {
        /// Not asked.
        case idle
        /// Asked, and no answer yet.
        case waiting
        case texts([DeviceClipboardItem])
        /// It gave nothing, and this line says why.
        case note(String)

        /// What an answer shows: at most ten texts, or one line in the words of the contract.
        init(_ answer: Result<[DeviceClipboardItem], DeviceClipboardFailure>, chinese: Bool) {
            switch answer {
            case .success(let texts): self = texts.isEmpty ? .note(DeviceLinkText.clipboardEmpty(chinese: chinese)) : .texts(Array(texts.prefix(10)))
            case .failure(let failure): self = .note(DeviceLinkText.clipboard(failure, chinese: chinese))
            }
        }
    }
    struct Row: Equatable {
        var computer: KeyboardDevices.Computer
        var fetch: Fetch = .idle
        /// The one the plane key sends to.
        var isDirect = false
    }
    /// A text of a computer's list.
    struct TextID: Equatable { var computer: DeviceID, index: Int }

    var onSend: ((KeyboardDevices.Computer) -> Void)?, onFetch: ((KeyboardDevices.Computer) -> Void)?
    var onSelect: ((TextID) -> Void)?, onOther: ((TextID) -> Void)?, onKeep: ((TextID) -> Void)?
    /// Whether the Buffer is on, asked when the list is shown and when a row's menu opens.
    var bufferOn: () -> Bool = { true }
    private let note = UILabel(), table = UITableView(frame: .zero, style: .plain)
    private(set) var rows: [Row] = []
    private var canSend = true, canFetch = true, shownBufferOn = true

    static var sendTitle: String { L("发送", "Send") }
    static var fetchTitle: String { L("取剪贴板", "Fetch clipboard") }
    static var waitingTitle: String { L("正在取…", "Fetching…") }

    override init(frame: CGRect) {
        super.init(frame: frame)
        note.font = .systemFont(ofSize: 12); note.textColor = .secondaryLabel; note.numberOfLines = 2
        note.adjustsFontSizeToFitWidth = true; note.minimumScaleFactor = 0.8
        note.accessibilityIdentifier = "keyboard.computers.note"
        table.dataSource = self; table.delegate = self
        table.backgroundColor = .clear; table.layer.cornerRadius = 9; table.layer.cornerCurve = .continuous
        table.sectionHeaderTopPadding = 0
        table.register(ComputerCell.self, forCellReuseIdentifier: "computer")
        table.register(UITableViewCell.self, forCellReuseIdentifier: "text")
        table.register(UITableViewCell.self, forCellReuseIdentifier: "note")
        table.accessibilityIdentifier = "keyboard.computers.list"
        addSubview(note); addSubview(table)
    }
    required init?(coder: NSCoder) { fatalError() }

    /// `note` is one line above the list, shown only when it says something.
    func update(_ rows: [Row], canSend: Bool, canFetch: Bool, note: String) {
        let on = bufferOn()
        let isSame = rows == self.rows && canSend == self.canSend && canFetch == self.canFetch && on == shownBufferOn
        self.rows = rows; self.canSend = canSend; self.canFetch = canFetch; shownBufferOn = on
        self.note.text = note; self.note.isHidden = note.isEmpty
        if !isSame { table.reloadData() }
        setNeedsLayout()
    }

    /// Forgets what the computers gave.
    func redact() { rows = []; table.reloadData() }

    override func layoutSubviews() {
        super.layoutSubviews()
        let top: CGFloat = note.isHidden ? 0 : 32
        note.frame = CGRect(x: 6, y: 0, width: max(0, bounds.width - 12), height: 30)
        table.frame = CGRect(x: 0, y: top, width: bounds.width, height: max(0, bounds.height - top))
    }

    // MARK: Rows: the computer, then its state line or its texts

    func numberOfSections(in tableView: UITableView) -> Int { rows.count }
    func tableView(_ tableView: UITableView, numberOfRowsInSection section: Int) -> Int {
        switch rows[section].fetch {
        case .idle, .waiting: return 1
        case .note: return 2
        case .texts(let texts): return 1 + texts.count
        }
    }
    func tableView(_ tableView: UITableView, heightForRowAt indexPath: IndexPath) -> CGFloat {
        if indexPath.row == 0 { return 46 }
        if case .note(let line) = rows[indexPath.section].fetch {
            // One line where it fits, and two for a longer sentence: it is never cut short.
            let fits = (line as NSString).size(withAttributes: [.font: UIFont.systemFont(ofSize: 12)]).width <= tableView.bounds.width - 24
            return fits ? 30 : 44
        }
        return 44
    }
    func tableView(_ tableView: UITableView, heightForHeaderInSection section: Int) -> CGFloat { section == 0 ? 0 : 6 }
    func tableView(_ tableView: UITableView, viewForHeaderInSection section: Int) -> UIView? { section == 0 ? nil : UIView() }

    func tableView(_ tableView: UITableView, cellForRowAt indexPath: IndexPath) -> UITableViewCell {
        let row = rows[indexPath.section]
        if indexPath.row == 0 {
            let cell = tableView.dequeueReusableCell(withIdentifier: "computer", for: indexPath) as! ComputerCell
            cell.show(row, canSend: canSend, canFetch: canFetch)
            cell.onSend = { [weak self] in self?.onSend?(row.computer) }
            cell.onFetch = { [weak self] in self?.onFetch?(row.computer) }
            return cell
        }
        if case .note(let line) = row.fetch {
            let cell = tableView.dequeueReusableCell(withIdentifier: "note", for: indexPath)
            cell.backgroundColor = .secondarySystemGroupedBackground; cell.selectionStyle = .none
            var content = UIListContentConfiguration.cell()
            content.directionalLayoutMargins = .init(top: 4, leading: 12, bottom: 6, trailing: 8)
            content.text = line; content.textProperties.font = .systemFont(ofSize: 12); content.textProperties.color = .secondaryLabel
            content.textProperties.numberOfLines = 2; content.textProperties.adjustsFontSizeToFitWidth = true; content.textProperties.minimumScaleFactor = 0.75
            cell.contentConfiguration = content
            cell.accessibilityIdentifier = "keyboard.computers.state"; cell.accessibilityLabel = line
            cell.accessibilityHint = nil; cell.accessibilityCustomActions = nil
            return cell
        }
        guard case .texts(let texts) = row.fetch, texts.indices.contains(indexPath.row - 1) else { return UITableViewCell() }
        let item = texts[indexPath.row - 1], id = TextID(computer: row.computer.id, index: indexPath.row - 1)
        let cell = tableView.dequeueReusableCell(withIdentifier: "text", for: indexPath)
        cell.backgroundColor = .secondarySystemGroupedBackground; cell.selectionStyle = .default
        var content = UIListContentConfiguration.subtitleCell()
        content.directionalLayoutMargins = .init(top: 4, leading: 12, bottom: 4, trailing: 8)
        content.text = Self.preview(item.text); content.textProperties.font = .systemFont(ofSize: 13); content.textProperties.numberOfLines = 1
        content.secondaryText = Self.when(item.copiedAt)
        content.secondaryTextProperties.font = .systemFont(ofSize: 11); content.secondaryTextProperties.color = .secondaryLabel
        content.secondaryTextProperties.numberOfLines = 1; content.textToSecondaryTextVerticalPadding = 1
        cell.contentConfiguration = content
        cell.accessibilityIdentifier = "keyboard.computers.text"
        cell.accessibilityLabel = [Self.preview(item.text), Self.when(item.copiedAt)].compactMap { $0 }.joined(separator: "，")
        cell.accessibilityHint = TakenTextMenu.tapHint(bufferOn: shownBufferOn)
        cell.accessibilityCustomActions = TakenTextMenu.accessibilityActions(bufferOn: shownBufferOn, canDelete: false,
            extra: [(TakenTextMenu.keepTitle, "capsule", { [weak self] in self?.onKeep?(id) })], other: { [weak self] in self?.onOther?(id) }, delete: {})
        return cell
    }

    /// One line of a text: its line breaks and runs of spaces are single spaces here.
    static func preview(_ text: String) -> String {
        String(text.split(whereSeparator: \.isWhitespace).joined(separator: " ").prefix(120))
    }
    /// When it was copied, where the computer knows: nil for what is on its clipboard now.
    static func when(_ date: Date?, now: Date = Date()) -> String? {
        guard let date else { return nil }
        let formatter = RelativeDateTimeFormatter(); formatter.unitsStyle = .short
        return formatter.localizedString(for: min(date, now), relativeTo: now)
    }

    /// What holding that text offers: the way a tap would not take it, and keeping it. There is nothing
    /// to delete: the list is gone when the page is.
    func menu(for id: TextID) -> UIMenu? {
        guard let row = rows.first(where: { $0.computer.id == id.computer }), case .texts(let texts) = row.fetch, texts.indices.contains(id.index) else { return nil }
        return TakenTextMenu.menu(bufferOn: bufferOn(), canDelete: false, extra: [(TakenTextMenu.keepTitle, "capsule", { [weak self] in self?.onKeep?(id) })],
                                  other: { [weak self] in self?.onOther?(id) }, delete: {})
    }
    private func textID(at indexPath: IndexPath) -> TextID? {
        guard rows.indices.contains(indexPath.section), indexPath.row > 0, case .texts(let texts) = rows[indexPath.section].fetch,
              texts.indices.contains(indexPath.row - 1) else { return nil }
        return TextID(computer: rows[indexPath.section].computer.id, index: indexPath.row - 1)
    }
    func tableView(_ tableView: UITableView, contextMenuConfigurationForRowAt indexPath: IndexPath, point: CGPoint) -> UIContextMenuConfiguration? {
        guard let id = textID(at: indexPath), let menu = menu(for: id) else { return nil }
        return UIContextMenuConfiguration(identifier: nil, previewProvider: nil) { _ in menu }
    }
    func tableView(_ tableView: UITableView, shouldHighlightRowAt indexPath: IndexPath) -> Bool { textID(at: indexPath) != nil }
    func tableView(_ tableView: UITableView, didSelectRowAt indexPath: IndexPath) {
        tableView.deselectRow(at: indexPath, animated: true)
        guard let id = textID(at: indexPath) else { return }
        onSelect?(id)
    }

    #if KEYBOARD_LAYOUT_TESTS
    /// The row of a computer as it is drawn, laid out first.
    func developmentCell(_ computer: DeviceID) -> ComputerCell? {
        guard let section = rows.firstIndex(where: { $0.computer.id == computer }) else { return nil }
        layoutIfNeeded(); table.layoutIfNeeded()
        return table.cellForRow(at: IndexPath(row: 0, section: section)) as? ComputerCell
    }
    /// What is drawn under the computers' own rows, top to bottom.
    var developmentLines: [String] {
        layoutIfNeeded(); table.layoutIfNeeded()
        return (table.indexPathsForVisibleRows ?? []).filter { $0.row > 0 }.compactMap { table.cellForRow(at: $0)?.accessibilityLabel }
    }
    var developmentNote: String { note.isHidden ? "" : note.text ?? "" }
    #endif
}

/// A computer: its name, then 发送 and 取剪贴板. While it is being asked, the second shows a spinner
/// and cannot be tapped; there is nothing to cancel, since the wait ends by itself.
final class ComputerCell: UITableViewCell {
    let name = UILabel(), send = UIButton(type: .system), fetch = UIButton(type: .system), spinner = UIActivityIndicatorView(style: .medium)
    private let icon = UIImageView()
    var onSend: (() -> Void)?, onFetch: (() -> Void)?

    override init(style: UITableViewCell.CellStyle, reuseIdentifier: String?) {
        super.init(style: style, reuseIdentifier: reuseIdentifier)
        selectionStyle = .none; backgroundColor = .secondarySystemGroupedBackground
        icon.image = UIImage(systemName: DevicePlatform.macos.symbol, withConfiguration: UIImage.SymbolConfiguration(pointSize: 13, weight: .medium))
        icon.contentMode = .center; icon.tintColor = .label
        name.font = .systemFont(ofSize: 14, weight: .semibold); name.lineBreakMode = .byTruncatingTail
        name.adjustsFontSizeToFitWidth = true; name.minimumScaleFactor = 0.8
        for (button, id) in [(send, "keyboard.computers.send"), (fetch, "keyboard.computers.fetch")] {
            button.configuration = nil
            button.titleLabel?.font = .systemFont(ofSize: 13, weight: .medium)
            button.titleLabel?.adjustsFontSizeToFitWidth = true; button.titleLabel?.minimumScaleFactor = 0.75
            button.backgroundColor = .tertiarySystemFill; button.layer.cornerRadius = 8; button.layer.cornerCurve = .continuous
            button.accessibilityIdentifier = id
        }
        send.setTitle(DeviceComputersPanel.sendTitle, for: .normal); fetch.setTitle(DeviceComputersPanel.fetchTitle, for: .normal)
        send.addAction(UIAction { [weak self] _ in self?.onSend?() }, for: .touchUpInside)
        fetch.addAction(UIAction { [weak self] _ in self?.onFetch?() }, for: .touchUpInside)
        spinner.hidesWhenStopped = true; spinner.isUserInteractionEnabled = false
        for view in [icon, name, send, fetch, spinner] { contentView.addSubview(view) }
        // The name, then the two actions, each its own element.
        isAccessibilityElement = false; accessibilityElements = [name, send, fetch]
        accessibilityIdentifier = "keyboard.computers.computer"
    }
    required init?(coder: NSCoder) { fatalError() }

    func show(_ row: DeviceComputersPanel.Row, canSend: Bool, canFetch: Bool) {
        name.text = row.computer.name
        send.isEnabled = canSend
        send.accessibilityLabel = L("发送到“\(row.computer.name)”", "Send to “\(row.computer.name)”")
        let waiting = row.fetch == .waiting
        fetch.isEnabled = canFetch && !waiting
        // The title gives its place to the spinner and keeps the button's width.
        fetch.setTitleColor(waiting ? .clear : nil, for: .disabled)
        fetch.accessibilityLabel = L("取“\(row.computer.name)”的剪贴板", "Fetch the clipboard of “\(row.computer.name)”")
        fetch.accessibilityValue = waiting ? DeviceComputersPanel.waitingTitle : nil
        if waiting { spinner.startAnimating() } else { spinner.stopAnimating() }
        // The one the plane key sends to.
        send.setTitleColor(row.isDirect ? tintColor : .label, for: .normal)
        send.accessibilityTraits = row.isDirect ? [.button, .selected] : .button
        setNeedsLayout()
    }

    override func layoutSubviews() {
        super.layoutSubviews()
        let bounds = contentView.bounds, height: CGFloat = 32, y = (bounds.height - height) / 2
        func width(_ button: UIButton) -> CGFloat { ceil(button.titleLabel?.intrinsicContentSize.width ?? 0) + 18 }
        // On a narrow panel the actions keep what they need and the name gives way, down to a third of the row.
        let wanted = width(send) + width(fetch) + 6, most = max(0, bounds.width * 2 / 3 - 8)
        let scale = wanted > most && wanted > 0 ? most / wanted : 1
        let fetchWidth = floor(width(fetch) * scale), sendWidth = floor(width(send) * scale)
        fetch.frame = CGRect(x: bounds.width - 8 - fetchWidth, y: y, width: fetchWidth, height: height)
        send.frame = CGRect(x: fetch.frame.minX - 6 - sendWidth, y: y, width: sendWidth, height: height)
        spinner.center = fetch.center
        icon.frame = CGRect(x: 10, y: 0, width: 22, height: bounds.height)
        name.frame = CGRect(x: icon.frame.maxX + 6, y: 0, width: max(0, send.frame.minX - 8 - icon.frame.maxX - 6), height: bounds.height)
    }
}
