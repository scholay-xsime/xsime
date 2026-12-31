import RimesCore
import UIKit
import XCTest
@testable import RIMES

/// The idle candidate row (the Buffer's switch and 键盘 · 胶囊 · 信箱), the Buffer's column of tools, the panels with a
/// ribbon, and what a tap on a kept or received text does.
@MainActor final class KeyboardEntriesTests: XCTestCase {
    private var root: URL!
    private var defaults: UserDefaults!
    private var suite = ""
    private var notes: CapsuleNoteStore { CapsuleNoteStore(root: root.appendingPathComponent("notes")) }

    override func setUp() {
        super.setUp()
        root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true)
        suite = "KeyboardEntriesTests-\(UUID().uuidString)"
        defaults = UserDefaults(suiteName: suite)
    }
    override func tearDown() {
        try? FileManager.default.removeItem(at: root)
        defaults.removePersistentDomain(forName: suite)
        super.tearDown()
    }

    func testTheIdleRowIsTheBuffersSwitchAndASelectorOfThree() throws {
        for width: CGFloat in [320, 375, 393, 852] {
            let (window, controller) = host(width: width); defer { window.isHidden = true }
            let entries = controller.developmentEntries, toggle = entries.bufferSwitch
            XCTAssertFalse(entries.isHidden, "\(width)")
            XCTAssertEqual(entries.caps.map(\.entry), [.keyboard, .capsule, .mailbox])
            XCTAssertEqual(entries.caps.map { $0.button.title(for: .normal) }, [L("键盘", "Keyboard"), L("胶囊", "Capsule"), L("信箱", "Mailbox")])
            XCTAssertEqual(entries.caps.map(\.button.accessibilityIdentifier), ["keyboard.entry.keyboard", "keyboard.entry.capsule", "keyboard.entry.mailbox"])
            XCTAssertEqual(toggle.title, L("缓冲区", "Buffer")); XCTAssertEqual(toggle.accessibilityIdentifier, "keyboard.entry.buffer")
            // The switch first, a divider, then the three: left to right, none over another, across the whole row.
            func frame(_ view: UIView) -> CGRect { view.convert(view.bounds, to: controller.view) }
            let divider = try XCTUnwrap(find("keyboard.entry.divider", in: entries))
            let frames = [frame(toggle), frame(divider)] + entries.caps.map { frame($0.button) }
            for (left, right) in zip(frames, frames.dropFirst()) { XCTAssertLessThanOrEqual(left.maxX, right.minX + 0.5, "\(width)") }
            XCTAssertEqual(frames[0].minX, 5, accuracy: 0.5); XCTAssertEqual(frames.last?.maxX ?? 0, controller.view.bounds.width - 5, accuracy: 0.5)
            // The switch does not read as a fourth key: a gap wider than the selector's own stands between them.
            XCTAssertGreaterThan(frames[2].minX - frames[0].maxX, 2 * (frames[3].minX - frames[2].maxX), "\(width)")
            XCTAssertLessThan(toggle.capsule.height, entries.button(.keyboard).bounds.height - 3, "A capsule inside the row, not a key")
            for (_, button) in entries.caps {
                let label = try XCTUnwrap(button.titleLabel)
                // A long name on a narrow phone may shrink a little; it is never cut off.
                XCTAssertGreaterThanOrEqual(label.bounds.width + 0.5, ceil(label.intrinsicContentSize.width) * 0.7, "\(width) \(label.text ?? "")")
                XCTAssertTrue(button.bounds.contains(label.frame.insetBy(dx: 0.5, dy: 0.5)), "\(width) \(label.text ?? "")")
                // Its icon stands before the name, whole, in every state.
                let icon = try XCTUnwrap(button.imageView)
                XCTAssertNotNil(button.image(for: .normal), "\(width) \(label.text ?? "")")
                XCTAssertGreaterThan(icon.frame.width, 8); XCTAssertTrue(button.bounds.contains(icon.frame.insetBy(dx: 0.5, dy: 0.5)), "\(width) \(label.text ?? "")")
                XCTAssertLessThanOrEqual(icon.frame.maxX, label.frame.minX + 0.5, "\(width) \(label.text ?? "")")
            }
            XCTAssertGreaterThanOrEqual(toggle.titleLabel.bounds.width + 0.5, ceil(toggle.titleLabel.intrinsicContentSize.width) * 0.7, "\(width)")
            XCTAssertTrue(toggle.capsule.contains(toggle.titleLabel.frame.insetBy(dx: 0.5, dy: 0.5)), "\(width)"); XCTAssertTrue(toggle.capsule.contains(toggle.imageView.frame.insetBy(dx: 0.5, dy: 0.5)), "\(width)")
            XCTAssertLessThanOrEqual(toggle.imageView.frame.maxX, toggle.titleLabel.frame.minX + 0.5)
            func selected() -> [KeyboardEntry] { entries.caps.filter { $0.button.isSelected }.map(\.entry) }
            func tap(_ entry: KeyboardEntry) { entries.control(entry).sendActions(for: .touchUpInside); window.layoutIfNeeded() }
            // Plain typing: 键盘, and the gear in its icon's place says that it opens settings. The Buffer is off.
            XCTAssertEqual(selected(), [.keyboard]); XCTAssertEqual(entries.button(.keyboard).image(for: .normal), UIImage(systemName: "gearshape.fill"))
            XCTAssertEqual(entries.button(.keyboard).accessibilityTraits.contains(.selected), true)
            for entry in [KeyboardEntry.capsule, .mailbox] { XCTAssertEqual(entries.button(entry).image(for: .normal), UIImage(systemName: entry.symbol)) }
            XCTAssertFalse(toggle.isOn); XCTAssertEqual(toggle.accessibilityValue, L("关", "Off")); XCTAssertFalse(toggle.accessibilityTraits.contains(.selected))
            XCTAssertEqual(toggle.symbol, KeyboardEntry.buffer.symbol); XCTAssertEqual(toggle.accessibilityHint?.isEmpty, false)
            // The switch turns the Buffer's lines on, and the selector stays where it was.
            tap(.buffer)
            XCTAssertTrue(toggle.isOn); XCTAssertEqual(toggle.accessibilityValue, L("开", "On")); XCTAssertTrue(toggle.accessibilityTraits.contains(.selected))
            XCTAssertEqual(selected(), [.keyboard]); XCTAssertFalse(controller.layoutViews.buffer.isHidden); XCTAssertNil(controller.developmentPanel)
            XCTAssertEqual(entries.button(.keyboard).image(for: .normal), UIImage(systemName: "gearshape.fill"))
            // The selector chooses what is below, and leaves the Buffer as it is.
            tap(.capsule)
            XCTAssertEqual(selected(), [.capsule]); XCTAssertNotNil(controller.developmentClipboardPanel); XCTAssertTrue(toggle.isOn)
            XCTAssertEqual(entries.button(.keyboard).image(for: .normal), UIImage(systemName: "keyboard"), "Only the selected 键盘 shows the gear")
            tap(.mailbox)
            XCTAssertEqual(selected(), [.mailbox]); XCTAssertNotNil(controller.developmentInboxPanel); XCTAssertNil(controller.developmentClipboardPanel); XCTAssertTrue(toggle.isOn)
            // The switch under an open panel changes the Buffer alone.
            tap(.buffer)
            XCTAssertFalse(toggle.isOn); XCTAssertTrue(controller.layoutViews.buffer.isHidden); XCTAssertEqual(selected(), [.mailbox]); XCTAssertNotNil(controller.developmentInboxPanel)
            tap(.buffer)
            XCTAssertTrue(toggle.isOn); XCTAssertFalse(controller.layoutViews.buffer.isHidden); XCTAssertEqual(selected(), [.mailbox]); XCTAssertNotNil(controller.developmentInboxPanel)
            tap(.keyboard)
            XCTAssertEqual(selected(), [.keyboard]); XCTAssertNil(controller.developmentPanel); XCTAssertTrue(toggle.isOn); XCTAssertFalse(controller.layoutViews.buffer.isHidden)
            tap(.buffer)
            XCTAssertFalse(toggle.isOn); XCTAssertTrue(controller.layoutViews.buffer.isHidden); XCTAssertEqual(selected(), [.keyboard])
        }
    }

    func testKeyboardIsPlainTypingAndItsSecondTapOpensTheSettings() throws {
        let (window, controller) = host(); defer { window.isHidden = true }
        let entries = controller.developmentEntries, keyboard = entries.button(.keyboard)
        func tap(_ button: UIControl) { button.sendActions(for: .touchUpInside); window.layoutIfNeeded() }
        // The selected 键盘, tapped, opens the keyboard settings over the keys, and plain typing stays plain.
        let height = controller.view.bounds.height
        tap(keyboard)
        let panel = try XCTUnwrap(controller.developmentPanel)
        XCTAssertEqual(controller.developmentSelectedEntry, .keyboard); XCTAssertTrue(controller.layoutViews.buffer.isHidden)
        XCTAssertEqual(controller.view.bounds.height, height)
        XCTAssertEqual(panel.frame.minY, controller.layoutViews.keys.frame.minY, accuracy: 0.5)
        XCTAssertEqual(panel.ribbon.buttons.map(\.item.id), ["scheme", "layout", "look", "keys", "typing"]); XCTAssertEqual(panel.ribbon.selected, "scheme")
        XCTAssertFalse(panel.ribbon.isHidden); XCTAssertNil(panel.ribbon.settingsButton)
        for button in panel.ribbon.buttons {
            XCTAssertEqual(button.accessibilityLabel?.isEmpty, false); XCTAssertEqual(button.accessibilityTraits.contains(.selected), button.item.id == "scheme")
            XCTAssertTrue(panel.ribbon.bounds.contains(button.convert(button.bounds, to: panel.ribbon).insetBy(dx: 0.5, dy: 0.5)), button.item.id)
        }
        // A choice made on a page is the choice the settings hold.
        controller.developmentTurnRibbon("typing"); window.layoutIfNeeded()
        let traditional = L("繁体输出", "Traditional Chinese output")
        func chip(_ title: String) -> PanelChip? { panel.chips.first { $0.item.title == title } }
        func menuState(_ title: String) -> UIMenuElement.State? { actions(controller.developmentKeyboardMenu).first { $0.title == title }?.state }
        XCTAssertEqual(chip(traditional)?.item.selected, false); XCTAssertEqual(menuState(traditional), .off)
        tap(try XCTUnwrap(chip(traditional)))
        XCTAssertEqual(chip(traditional)?.item.selected, true); XCTAssertEqual(menuState(traditional), .on)
        tap(try XCTUnwrap(chip(traditional)))
        XCTAssertEqual(chip(traditional)?.item.selected, false)
        // 键盘 once more puts the settings away.
        tap(keyboard)
        XCTAssertNil(controller.developmentPanel); XCTAssertEqual(controller.developmentSelectedEntry, .keyboard)
        // Holding it opens them from anywhere, and leaves an open Buffer as it is.
        controller.developmentBuffer("草稿"); window.layoutIfNeeded()
        entries.onHold?(.keyboard); window.layoutIfNeeded()
        XCTAssertNotNil(controller.developmentPanel); XCTAssertEqual(controller.developmentSelectedEntry, .keyboard)
        XCTAssertFalse(controller.layoutViews.buffer.isHidden)
        tap(keyboard)
        XCTAssertNil(controller.developmentPanel); XCTAssertTrue(controller.developmentBufferOn); XCTAssertEqual(controller.developmentSelectedEntry, .keyboard)
        XCTAssertEqual(controller.developmentBufferSource.text, "草稿")
        // From 胶囊 or 信箱, 键盘 is the keys again and opens nothing; the Buffer is as it was.
        tap(entries.button(.capsule)); tap(keyboard)
        XCTAssertNil(controller.developmentPanel); XCTAssertTrue(controller.developmentBufferOn); XCTAssertEqual(controller.developmentBufferSource.text, "草稿")
        // The Buffer's own settings are over the keys too, so 键盘 puts them away; holding the switch opens them.
        entries.onHold?(.buffer); window.layoutIfNeeded()
        XCTAssertEqual(controller.developmentPanel?.ribbon.buttons.map(\.item.id), ["tool", "plugins", "pets"])
        tap(keyboard)
        XCTAssertNil(controller.developmentPanel); XCTAssertTrue(controller.developmentBufferOn)
    }

    func testEverythingTheGearMenuOfferedIsOnAPageOfTheSettings() throws {
        let (window, controller) = host(); defer { window.isHidden = true }
        controller.developmentEntries.button(.keyboard).sendActions(for: .touchUpInside); window.layoutIfNeeded()
        let panel = try XCTUnwrap(controller.developmentPanel)
        var shown: [String] = []
        for page in panel.ribbon.buttons.map(\.item.id) {
            controller.developmentTurnRibbon(page); window.layoutIfNeeded()
            XCTAssertEqual(panel.ribbon.selected, page); XCTAssertFalse(panel.chips.isEmpty, page)
            XCTAssertTrue(panel.chips.allSatisfy { $0.convert($0.bounds, to: panel).minX >= panel.ribbon.frame.maxX }, "\(page): chips stay right of the ribbon")
            shown += panel.chips.map(\.item.title)
        }
        let offered = actions(controller.developmentKeyboardMenu).map(\.title)
        XCTAssertEqual(shown.sorted(), offered.sorted())
        // The clipboard and 信箱 have their own entries now.
        for moved in [L("本地剪贴板", "Local clipboard"), L("信箱", "Inbox"), L("发送到电脑", "Send to computer")] { XCTAssertFalse(offered.contains(moved), moved) }
        for kept in [L("按键音效", "Key sounds"), L("繁体输出", "Traditional Chinese output"), "26 键 · QWERTY"] { XCTAssertTrue(offered.contains(kept), kept) }
        // Emoji take the place of the keys, so choosing them puts the panel away. (Layouts with an emoji key of their own do not list it.)
        controller.developmentTurnRibbon("typing"); window.layoutIfNeeded()
        if let emoji = panel.chips.first(where: { $0.item.title == L("表情", "Emoji") }) {
            emoji.sendActions(for: .touchUpInside)
            XCTAssertNil(controller.developmentPanel); XCTAssertTrue(controller.layoutViews.keys.emojiMode)
        }
    }

    func testCapsuleOpensOverTheKeysAndLeavesTheBufferAsItWas() throws {
        let store = TextClipboardStore(root: root.appendingPathComponent("clipboard")); try store.clear()
        let entry = try XCTUnwrap(store.collect("收货地址").first)
        let (window, controller) = host(); defer { window.isHidden = true }
        let entries = controller.developmentEntries, v = controller.layoutViews
        func tap(_ entry: KeyboardEntry) { entries.control(entry).sendActions(for: .touchUpInside); window.layoutIfNeeded() }
        let height = controller.view.bounds.height, keys = v.keys.frame
        tap(.capsule)
        let panel = try XCTUnwrap(controller.developmentPanel)
        XCTAssertNotNil(controller.developmentClipboardPanel); XCTAssertEqual(controller.developmentSelectedEntry, .capsule)
        XCTAssertEqual(panel.ribbon.buttons.map(\.item.id), ["clipboard", "notes"]); XCTAssertEqual(panel.ribbon.selected, "clipboard")
        XCTAssertEqual(panel.ribbon.buttons.map(\.accessibilityLabel), [L("剪贴板", "Clipboard"), L("笔记", "Notes")])
        // The Buffer was off and stays off: the keyboard is as tall as it was, and the panel has the keys' place.
        XCTAssertFalse(controller.developmentBufferOn); XCTAssertTrue(v.buffer.isHidden)
        XCTAssertEqual(controller.view.bounds.height, height); XCTAssertEqual(panel.frame.minY, keys.minY, accuracy: 0.5)
        // The selected entry closes its panel, and it is plain typing again.
        tap(.capsule)
        XCTAssertNil(controller.developmentPanel); XCTAssertEqual(controller.developmentSelectedEntry, .keyboard); XCTAssertTrue(v.buffer.isHidden)
        // So does the panel's own close key.
        tap(.capsule)
        try XCTUnwrap(find("keyboard.panel.close", in: panel) as? UIButton).sendActions(for: .touchUpInside); window.layoutIfNeeded()
        XCTAssertNil(controller.developmentPanel); XCTAssertEqual(controller.developmentSelectedEntry, .keyboard); XCTAssertFalse(controller.developmentBufferOn)
        // With the Buffer on, a text taken from it waits in the Buffer, and never goes into the app by itself.
        tap(.buffer); tap(.capsule)
        controller.developmentSelectClipboard(entry.id); window.layoutIfNeeded()
        XCTAssertNil(controller.developmentPanel); XCTAssertTrue(controller.developmentBufferOn); XCTAssertEqual(controller.developmentSelectedEntry, .keyboard)
        XCTAssertEqual(controller.developmentBufferSource.text, "收货地址"); XCTAssertTrue(controller.layoutProxy.native.text.isEmpty)
        // Opened over the Buffer, the panel closes back to it.
        tap(.capsule); tap(.capsule)
        XCTAssertTrue(controller.developmentBufferOn); XCTAssertEqual(controller.developmentBufferSource.text, "收货地址")
        // 键盘 closes another entry's panel as well.
        tap(.mailbox); tap(.keyboard)
        XCTAssertNil(controller.developmentPanel); XCTAssertTrue(controller.developmentBufferOn)
    }

    // MARK: Taking a text: into the Buffer while it is on, straight into the app while it is off

    func testATextFromCapsuleFollowsTheBuffersSwitch() throws {
        let store = TextClipboardStore(root: root.appendingPathComponent("clipboard")); try store.clear()
        let entry = try XCTUnwrap(store.collect("收货地址").first)
        let (window, controller) = host(); defer { window.isHidden = true }
        let entries = controller.developmentEntries
        func tap(_ entry: KeyboardEntry) { entries.control(entry).sendActions(for: .touchUpInside); window.layoutIfNeeded() }
        func titles(_ menu: UIMenu?) -> [String] { actions(menu).map(\.title) }
        func choose(_ title: String, in menu: UIMenu?) throws { try XCTUnwrap(actions(menu).first { $0.title == title }).performWithSender(nil, target: nil); window.layoutIfNeeded() }
        let insert = L("直接上屏", "Insert"), add = L("加入缓冲区", "Add to Buffer"), keep = L("存进胶囊", "Keep in Capsule"), delete = L("删除", "Delete")
        // Buffer off: the tap puts it into the app, once, and adds nothing to the Buffer. The panel stays for the next.
        tap(.capsule)
        var panel = try XCTUnwrap(controller.developmentClipboardPanel)
        XCTAssertEqual(titles(panel.menu(for: entry.id)), [add, keep, delete])
        panel.onSelect?(entry.id); window.layoutIfNeeded()
        XCTAssertEqual(controller.layoutProxy.native.text, "收货地址"); XCTAssertFalse(controller.developmentBufferOn)
        XCTAssertEqual(controller.developmentBufferSource.text, ""); XCTAssertNotNil(controller.developmentClipboardPanel)
        XCTAssertEqual(store.load().map(\.text), ["收货地址"], "Taking a text does not use it up")
        // Its menu's other way turns the Buffer on and puts it there; nothing more goes into the app.
        try choose(add, in: panel.menu(for: entry.id))
        XCTAssertTrue(controller.developmentBufferOn); XCTAssertEqual(controller.developmentBufferSource.text, "收货地址")
        XCTAssertEqual(controller.layoutProxy.native.text, "收货地址"); XCTAssertNil(controller.developmentPanel)
        // Buffer on: the tap adds to the Buffer and nothing goes into the app.
        tap(.capsule)
        panel = try XCTUnwrap(controller.developmentClipboardPanel)
        XCTAssertEqual(titles(panel.menu(for: entry.id)), [insert, keep, delete])
        panel.onSelect?(entry.id); window.layoutIfNeeded()
        XCTAssertEqual(controller.developmentBufferSource.text, "收货地址收货地址"); XCTAssertEqual(controller.layoutProxy.native.text, "收货地址")
        // And its menu's other way inserts once, past the Buffer, which keeps what it has.
        tap(.capsule)
        try choose(insert, in: try XCTUnwrap(controller.developmentClipboardPanel).menu(for: entry.id))
        XCTAssertEqual(controller.layoutProxy.native.text, "收货地址收货地址"); XCTAssertEqual(controller.developmentBufferSource.text, "收货地址收货地址")
        XCTAssertTrue(controller.developmentBufferOn)
        // The switch under the open panel changes what the next tap does.
        tap(.buffer)
        XCTAssertNotNil(controller.developmentClipboardPanel); XCTAssertFalse(controller.developmentBufferOn)
        try XCTUnwrap(controller.developmentClipboardPanel).onSelect?(entry.id); window.layoutIfNeeded()
        XCTAssertEqual(controller.layoutProxy.native.text, "收货地址收货地址收货地址")
        // Delete, from the menu.
        try choose(delete, in: try XCTUnwrap(controller.developmentClipboardPanel).menu(for: entry.id))
        XCTAssertTrue(store.load().isEmpty); XCTAssertNil(controller.developmentClipboardPanel?.menu(for: entry.id))
    }

    func testAReceivedTextFollowsTheBuffersSwitchAndIsNoLongerNew() async throws {
        let inbox = DeviceInboxStore(root: root.appendingPathComponent("inbox"))
        let demo = DeviceLinkDemo(phoneInbox: inbox), devices = KeyboardDevices(inbox: inbox, defaults: defaults) { _ in demo.phone.link }
        await demo.pair()
        let phone = await demo.computer.link.currentState.phones.first?.id
        for text in ["第一条", "第二条"] { _ = try await demo.computer.link.send(text, title: "", to: try XCTUnwrap(phone)) }
        let (window, controller) = host(); defer { window.isHidden = true }
        controller.developmentDeviceAccess = true; controller.developmentDevices(devices)
        for _ in 0..<100 where devices.computers.isEmpty || devices.items.count < 2 { try await Task.sleep(nanoseconds: 50_000_000) }
        XCTAssertEqual(devices.items.count, 2)
        let entries = controller.developmentEntries
        func tap(_ entry: KeyboardEntry) { entries.control(entry).sendActions(for: .touchUpInside); window.layoutIfNeeded() }
        func item(_ text: String) throws -> DeviceInboxStore.Item { try XCTUnwrap(devices.items.first { inbox.text($0) == text }) }
        // Buffer off: straight into the app, once; nothing in the Buffer; the text stays in 信箱.
        tap(.mailbox)
        let panel = try XCTUnwrap(controller.developmentInboxPanel)
        XCTAssertEqual(controller.developmentFreshTexts.count, 2)
        XCTAssertEqual(actions(panel.menu(for: try item("第一条").id)).map(\.title), [L("加入缓冲区", "Add to Buffer"), L("存进胶囊", "Keep in Capsule"), L("删除", "Delete")])
        panel.onSelect?(try item("第一条").id); window.layoutIfNeeded()
        XCTAssertEqual(controller.layoutProxy.native.text, "第一条"); XCTAssertFalse(controller.developmentBufferOn); XCTAssertEqual(controller.developmentBufferSource.text, "")
        XCTAssertNotNil(controller.developmentInboxPanel); XCTAssertEqual(devices.items.count, 2)
        // Taken, it is no longer marked new; the other one still is.
        XCTAssertEqual(controller.developmentFreshTexts, [try item("第二条").id])
        // Buffer on: into the Buffer, and nothing more into the app.
        tap(.buffer)
        try XCTUnwrap(controller.developmentInboxPanel).onSelect?(try item("第二条").id); window.layoutIfNeeded()
        XCTAssertEqual(controller.developmentBufferSource.text, "第二条"); XCTAssertEqual(controller.layoutProxy.native.text, "第一条")
        XCTAssertNil(controller.developmentPanel); XCTAssertTrue(controller.developmentBufferOn)
        // 存进胶囊 from its menu makes a note of it.
        tap(.mailbox)
        try XCTUnwrap(actions(try XCTUnwrap(controller.developmentInboxPanel).menu(for: try item("第一条").id)).first { $0.title == L("存进胶囊", "Keep in Capsule") }).performWithSender(nil, target: nil)
        XCTAssertEqual(notes.items().map(\.excerpt), ["第一条"])
        // 电脑, with the Buffer off: there is nothing to send yet, so the Buffer opens for it to be written.
        tap(.buffer); XCTAssertFalse(controller.developmentBufferOn)
        controller.developmentTurnRibbon("computers"); window.layoutIfNeeded()
        try XCTUnwrap(controller.developmentComputersPanel?.developmentCell(devices.computers[0].id)).send.sendActions(for: .touchUpInside); window.layoutIfNeeded()
        XCTAssertTrue(controller.developmentBufferOn); XCTAssertNil(controller.developmentPanel); XCTAssertEqual(controller.developmentSelectedEntry, .keyboard)
        XCTAssertEqual(controller.layoutProxy.native.text, "第一条")
    }

    // MARK: 胶囊 › 笔记

    func testNotesAreTakenEditedKeptAndDeletedFromTheirPage() throws {
        let first = try notes.add("上海市徐汇区示例路 100 号\n3 楼", title: "地址", now: Date(timeIntervalSince1970: 1_000))
        let second = try notes.add("好的，收到，稍后回复。", now: Date(timeIntervalSince1970: 2_000))
        let (window, controller) = host(); defer { window.isHidden = true }
        let entries = controller.developmentEntries
        func tap(_ entry: KeyboardEntry) { entries.control(entry).sendActions(for: .touchUpInside); window.layoutIfNeeded() }
        func choose(_ title: String, in menu: UIMenu?) throws { try XCTUnwrap(actions(menu).first { $0.title == title }).performWithSender(nil, target: nil); window.layoutIfNeeded() }
        func cells(_ panel: CapsuleNotesPanel) -> [String] {
            let table = panel.subviews.compactMap { $0 as? UITableView }.first
            table?.layoutIfNeeded()
            return (table?.visibleCells ?? []).compactMap { $0.accessibilityLabel }
        }
        tap(.capsule); XCTAssertNil(controller.developmentNotesPanel)
        controller.developmentTurnRibbon("notes"); window.layoutIfNeeded()
        var panel = try XCTUnwrap(controller.developmentNotesPanel)
        XCTAssertEqual(controller.developmentPanel?.ribbon.selected, "notes")
        // The last changed first: the title or the first line, then one line of the rest.
        XCTAssertEqual(cells(panel), ["好的，收到，稍后回复。", "地址，上海市徐汇区示例路 100 号 3 楼"])
        // Nothing in the Buffer to keep, and notes to show: no key at the top.
        XCTAssertTrue(panel.save.isHidden)
        let insert = L("直接上屏", "Insert"), add = L("加入缓冲区", "Add to Buffer"), edit = L("编辑", "Edit"), delete = L("删除", "Delete")
        XCTAssertEqual(actions(panel.menu(for: first.id)).map(\.title), [add, edit, delete])
        // Buffer off: a tap inserts, once, the text as it is.
        panel.onSelect?(first.id); window.layoutIfNeeded()
        XCTAssertEqual(controller.layoutProxy.native.text, "上海市徐汇区示例路 100 号\n3 楼"); XCTAssertFalse(controller.developmentBufferOn)
        XCTAssertNotNil(controller.developmentNotesPanel)
        // Buffer on: a tap adds to the Buffer.
        tap(.buffer)
        panel = try XCTUnwrap(controller.developmentNotesPanel)
        XCTAssertEqual(actions(panel.menu(for: first.id)).map(\.title), [insert, edit, delete])
        panel.onSelect?(second.id); window.layoutIfNeeded()
        XCTAssertEqual(controller.developmentBufferSource.text, "好的，收到，稍后回复。"); XCTAssertEqual(controller.layoutProxy.native.text, "上海市徐汇区示例路 100 号\n3 楼")
        XCTAssertNil(controller.developmentPanel)
        // The page comes back as it was left, and offers to keep what the Buffer holds.
        tap(.capsule)
        panel = try XCTUnwrap(controller.developmentNotesPanel)
        XCTAssertFalse(panel.save.isHidden); XCTAssertTrue(panel.save.isEnabled); XCTAssertEqual(panel.save.title(for: .normal), L("存当前缓冲区文字", "Keep the Buffer's text"))
        controller.developmentClosePanel(); controller.developmentBuffer("周五下午三点，会议室 B"); tap(.capsule); window.layoutIfNeeded()
        panel = try XCTUnwrap(controller.developmentNotesPanel)
        panel.save.sendActions(for: .touchUpInside); window.layoutIfNeeded()
        XCTAssertEqual(notes.items().count, 3); XCTAssertEqual(notes.items().first?.excerpt, "周五下午三点，会议室 B")
        XCTAssertEqual(controller.developmentBufferSource.text, "周五下午三点，会议室 B", "Keeping a text leaves it in the Buffer")
        // Editing needs an empty Buffer, so that nothing in it is lost.
        try choose(edit, in: panel.menu(for: first.id))
        XCTAssertNil(controller.developmentEditingNote); XCTAssertNotNil(controller.developmentNotesPanel); XCTAssertEqual(controller.developmentBufferSource.text, "周五下午三点，会议室 B")
        controller.developmentClosePanel(); controller.developmentBuffer(""); tap(.capsule); window.layoutIfNeeded()
        panel = try XCTUnwrap(controller.developmentNotesPanel)
        try choose(edit, in: panel.menu(for: first.id))
        // The note's text is in the Buffer, the panel is away, and the Buffer's settings offer to save it back.
        XCTAssertEqual(controller.developmentEditingNote, first.id); XCTAssertNil(controller.developmentPanel)
        XCTAssertEqual(controller.developmentBufferSource.text, "上海市徐汇区示例路 100 号\n3 楼"); XCTAssertNil(controller.developmentSelectedPlugin)
        controller.developmentType("a"); controller.developmentSpace(); window.layoutIfNeeded()
        let edited = controller.developmentBufferSource.text
        XCTAssertNotEqual(edited, first.text)
        entries.onHold?(.buffer); window.layoutIfNeeded()
        let save = try XCTUnwrap(controller.developmentPanel?.chips.first { $0.item.id == "note" })
        XCTAssertEqual(save.item.title, L("存回笔记", "Save back to note"))
        save.sendActions(for: .touchUpInside); window.layoutIfNeeded()
        XCTAssertEqual(notes.note(first.id)?.text, edited); XCTAssertEqual(notes.note(first.id)?.title, "地址"); XCTAssertEqual(notes.items().count, 3)
        XCTAssertNil(controller.developmentEditingNote); XCTAssertEqual(controller.developmentBufferSource.text, "")
        XCTAssertTrue(controller.layoutProxy.native.text == "上海市徐汇区示例路 100 号\n3 楼", "Editing a note puts nothing into the app")
        // Without a note being edited, the same place keeps the Buffer's text as a new one.
        controller.developmentClosePanel(); controller.developmentBuffer("新的一条"); entries.onHold?(.buffer); window.layoutIfNeeded()
        let keep = try XCTUnwrap(controller.developmentPanel?.chips.first { $0.item.id == "note" })
        XCTAssertEqual(keep.item.title, L("存进胶囊", "Keep in Capsule"))
        keep.sendActions(for: .touchUpInside); window.layoutIfNeeded()
        XCTAssertEqual(notes.items().count, 4); XCTAssertEqual(notes.items().first?.excerpt, "新的一条")
        // Editing ends with the text: emptied, what is typed next is not that note.
        controller.developmentClosePanel(); controller.developmentBuffer(""); tap(.capsule)
        try choose(edit, in: try XCTUnwrap(controller.developmentNotesPanel).menu(for: second.id))
        XCTAssertEqual(controller.developmentEditingNote, second.id)
        controller.developmentBuffer(""); window.layoutIfNeeded()
        XCTAssertNil(controller.developmentEditingNote)
        // Delete, from the menu.
        tap(.capsule)
        try choose(delete, in: try XCTUnwrap(controller.developmentNotesPanel).menu(for: second.id))
        XCTAssertNil(notes.note(second.id)); XCTAssertEqual(notes.items().count, 3)
        // An empty page: one short line, and the key that keeps the Buffer's text, which has none now.
        for item in notes.items() { try notes.remove(item.id) }
        controller.developmentTurnRibbon("clipboard"); controller.developmentTurnRibbon("notes"); window.layoutIfNeeded()
        panel = try XCTUnwrap(controller.developmentNotesPanel)
        let empty = try XCTUnwrap(find("keyboard.notes.empty", in: panel) as? UILabel)
        XCTAssertFalse(empty.isHidden); XCTAssertEqual(empty.text, L("还没有笔记", "No notes yet"))
        XCTAssertFalse(panel.save.isHidden); XCTAssertFalse(panel.save.isEnabled)
        // A full store says so in one line, and keeps nothing more.
        for index in 0..<CapsuleNoteStore.maximumNotes { try notes.add("第 \(index) 条") }
        controller.developmentClosePanel(); controller.developmentBuffer("放不下的一条"); controller.developmentSaveBufferAsNote(); window.layoutIfNeeded()
        XCTAssertEqual(notes.items().count, CapsuleNoteStore.maximumNotes); XCTAssertFalse(notes.items().contains { $0.excerpt == "放不下的一条" })
    }

    func testTheBufferOpensWithTheToolItHadLast() throws {
        let (window, controller) = host(); defer { window.isHidden = true }
        let entries = controller.developmentEntries, ribbon = controller.developmentBufferRibbon
        func tap(_ button: UIControl) { button.sendActions(for: .touchUpInside); window.layoutIfNeeded() }
        func tool(_ plugin: KeyboardPlugin?) throws -> RibbonButton { try XCTUnwrap(ribbon.buttons.first { $0.item.id == plugin?.rawValue ?? "buffer" }) }
        XCTAssertTrue(ribbon.isHidden)
        tap(entries.bufferSwitch)
        XCTAssertNil(controller.developmentSelectedPlugin); XCTAssertEqual(entries.bufferSwitch.symbol, KeyboardEntry.buffer.symbol + ".fill")
        // The tools are put away until their key, left of the input line, opens them.
        XCTAssertTrue(ribbon.isHidden); XCTAssertFalse(controller.developmentToolKey.isHidden)
        tap(controller.developmentToolKey)
        XCTAssertFalse(ribbon.isHidden); XCTAssertEqual(ribbon.selected, "buffer"); XCTAssertTrue(controller.developmentToolKey.isHidden)
        tap(try tool(.translate))
        XCTAssertEqual(controller.developmentSelectedPlugin, .translate); XCTAssertEqual(controller.developmentLastTool, KeyboardPlugin.translate.rawValue)
        // The switch shows the tool beside its name and says it, and the column shows it filled.
        XCTAssertEqual(entries.bufferSwitch.symbol, KeyboardPlugin.translate.symbol); XCTAssertEqual(entries.bufferSwitch.accessibilityValue, L("开，\(KeyboardPlugin.translate.title)", "On, \(KeyboardPlugin.translate.title)"))
        XCTAssertEqual(ribbon.selected, KeyboardPlugin.translate.rawValue); XCTAssertTrue(try tool(.translate).isSelected); XCTAssertFalse(try tool(nil).isSelected)
        tap(entries.bufferSwitch)
        XCTAssertNil(controller.developmentSelectedPlugin); XCTAssertTrue(controller.layoutViews.buffer.isHidden); XCTAssertTrue(ribbon.isHidden)
        XCTAssertEqual(entries.bufferSwitch.symbol, KeyboardEntry.buffer.symbol)
        tap(entries.bufferSwitch)
        XCTAssertEqual(controller.developmentSelectedPlugin, .translate); XCTAssertTrue(try tool(.translate).isSelected)
        XCTAssertEqual(controller.layoutViews.source.placeholder, KeyboardPlugin.translate.placeholder)
        // The tool in use, tapped again, stays; the plain Buffer is the first item, and it is remembered as well.
        tap(try tool(.translate))
        XCTAssertEqual(controller.developmentSelectedPlugin, .translate)
        tap(try tool(nil))
        XCTAssertNil(controller.developmentSelectedPlugin); XCTAssertNil(controller.developmentLastTool); XCTAssertEqual(ribbon.selected, "buffer")
        tap(entries.bufferSwitch); tap(entries.bufferSwitch)
        XCTAssertNil(controller.developmentSelectedPlugin)
        // Holding a tool opens its settings, as holding a shortcut did.
        ribbon.onHold?(KeyboardPlugin.poem.rawValue); window.layoutIfNeeded()
        XCTAssertEqual(controller.developmentSelectedPlugin, .poem); XCTAssertEqual(controller.developmentPanel?.ribbon.selected, "tool")
        XCTAssertTrue(ribbon.isHidden, "The panel covers the keys and the column beside them")
        // A plugin that has been switched off in the app does not come back.
        controller.developmentClosePanel(); tap(entries.bufferSwitch)
        XCTAssertFalse(controller.developmentBufferOn)
        try controller.developmentDisablePlugin(.poem)
        tap(entries.bufferSwitch)
        XCTAssertNil(controller.developmentSelectedPlugin)
    }

    func testAnOpenPanelLeavesTheBufferItsInputLineAndGivesItBackAfterwards() throws {
        for expanded in [false, true] {
            let (window, controller) = host(); defer { window.isHidden = true }
            let v = controller.layoutViews, entries = controller.developmentEntries, ribbon = controller.developmentBufferRibbon, tool = controller.developmentToolKey
            func frame(_ view: UIView) -> CGRect { view.convert(view.bounds, to: controller.view) }
            func tap(_ entry: KeyboardEntry) { entries.control(entry).sendActions(for: .touchUpInside); window.layoutIfNeeded() }
            controller.developmentBuffer("草稿"); window.layoutIfNeeded()
            if expanded { tool.sendActions(for: .touchUpInside); window.layoutIfNeeded() }
            XCTAssertEqual(ribbon.isHidden, !expanded); XCTAssertEqual(tool.isHidden, expanded)
            let height = controller.view.bounds.height, whole = frame(v.buffer), keys = frame(v.keys), row = frame(entries)
            XCTAssertFalse(v.result.isHidden)
            for entry in [KeyboardEntry.capsule, .mailbox, .keyboard] {
                entry == .keyboard ? entries.onHold?(.keyboard) : tap(entry); window.layoutIfNeeded()
                let panel = try XCTUnwrap(controller.developmentPanel, "\(entry)")
                // The keyboard is as tall as it was; the panel has the line the Buffer gave up.
                XCTAssertEqual(controller.view.bounds.height, height, "\(entry)")
                XCTAssertTrue(v.result.isHidden, "\(entry)"); XCTAssertFalse(v.source.isHidden)
                XCTAssertEqual(frame(v.buffer).minY, whole.minY, accuracy: 0.5); XCTAssertLessThan(frame(v.buffer).height, whole.height)
                XCTAssertLessThan(frame(entries).minY, row.minY); XCTAssertGreaterThanOrEqual(frame(entries).minY, frame(v.buffer).maxY)
                XCTAssertLessThan(panel.frame.minY, keys.minY, "\(entry)"); XCTAssertGreaterThanOrEqual(panel.frame.minY, frame(entries).maxY)
                XCTAssertEqual(panel.frame.maxY, controller.view.bounds.height, accuracy: 6)
                // The input and Send share the one line, from the row's left end to its right. The tool key goes
                // with the keys, so it is away while they are covered.
                XCTAssertTrue(tool.isHidden, "\(entry)")
                let send = controller.developmentSendKey.isHidden ? v.insert : controller.developmentSendKey
                let line = [v.source, send].map(frame)
                for (left, right) in zip(line, line.dropFirst()) { XCTAssertLessThanOrEqual(left.maxX, right.minX + 0.5, "\(entry)") }
                XCTAssertTrue(line.allSatisfy { abs($0.minY - line[0].minY) < 0.5 }, "\(entry)")
                XCTAssertEqual(line[0].minX, frame(v.buffer).minX, accuracy: 0.5); XCTAssertEqual(line.last?.maxX ?? 0, frame(v.buffer).maxX, accuracy: 0.5)
                // The panel covers the keys, and the tools beside them, edge to edge.
                XCTAssertTrue(ribbon.isHidden, "\(entry)")
                XCTAssertEqual(panel.frame.minX, 0, accuracy: 2); XCTAssertEqual(panel.frame.maxX, controller.view.bounds.width, accuracy: 2)
                controller.developmentClosePanel(); window.layoutIfNeeded()
                XCTAssertFalse(v.result.isHidden, "\(entry)"); XCTAssertEqual(frame(v.buffer), whole, "\(entry)"); XCTAssertEqual(frame(entries), row, "\(entry)")
                XCTAssertEqual(frame(v.keys), keys, "\(entry)"); XCTAssertEqual(ribbon.isHidden, !expanded, "\(entry)"); XCTAssertEqual(tool.isHidden, expanded, "\(entry)")
                XCTAssertEqual(controller.developmentBufferSource.text, "草稿")
            }
            // Its own settings change what the second line shows, so that line stays.
            controller.developmentOpenSettings(); window.layoutIfNeeded()
            XCTAssertFalse(v.result.isHidden); XCTAssertEqual(frame(v.buffer), whole); XCTAssertEqual(controller.view.bounds.height, height)
            XCTAssertEqual(try XCTUnwrap(controller.developmentPanel).frame.minY, keys.minY, accuracy: 0.5)
            // The tool key beside those settings puts them away and shows the tools.
            if !expanded {
                XCTAssertFalse(tool.isHidden)
                tool.sendActions(for: .touchUpInside); window.layoutIfNeeded()
                XCTAssertNil(controller.developmentPanel); XCTAssertFalse(ribbon.isHidden); XCTAssertTrue(controller.developmentBufferOn)
            }
            // With the Buffer off, a panel has the keys' place and the keyboard keeps its height.
            controller.developmentClosePanel(); tap(.buffer); window.layoutIfNeeded()
            XCTAssertFalse(controller.developmentBufferOn)
            let plain = controller.view.bounds.height, plainKeys = frame(v.keys)
            for entry in [KeyboardEntry.capsule, .mailbox] {
                tap(entry)
                let panel = try XCTUnwrap(controller.developmentPanel, "\(entry)")
                XCTAssertEqual(controller.view.bounds.height, plain, "\(entry)"); XCTAssertTrue(v.buffer.isHidden, "\(entry)")
                XCTAssertEqual(panel.frame.minY, plainKeys.minY, accuracy: 0.5, "\(entry)"); XCTAssertEqual(panel.frame.maxY, controller.view.bounds.height, accuracy: 6)
                tap(entry)
                XCTAssertNil(controller.developmentPanel); XCTAssertEqual(frame(v.keys), plainKeys, "\(entry)")
            }
        }
    }

    /// On a phone the system ended the keyboard when 胶囊 opened. A pass over the keyboard gave the panel one
    /// frame and then corrected it; in a host each such change of size asks for the next pass, the passes
    /// never end, and the keyboard never answers the host again. A window in a test stops by itself, so
    /// this counts what must not happen at all: a keyboard at rest, laid out again, moves and resizes nothing.
    /// The Buffer's column of tools moves every key when it opens or closes, so both of its states are
    /// counted, and the keyboard after each switch between them.
    func testLayingOutAKeyboardAtRestChangesNoFrame() throws {
        // What fills the lower area. "notes" is 胶囊 on its second page; "tool settings" the Buffer's own.
        let lower = ["keys", "capsule", "notes", "mailbox", "keyboard settings", "tool settings"]
        for start in ["off", "buffer", "tool"] {
            for expanded in [false, true] where start != "off" || !expanded {
                for area in lower where start != "off" || area != "tool settings" {
                    let name = "Buffer \(start), tools \(expanded ? "open" : "away"), \(area)"
                    let (window, controller) = host(); defer { window.isHidden = true }
                    let v = controller.layoutViews, entries = controller.developmentEntries, ribbon = controller.developmentBufferRibbon, tool = controller.developmentToolKey
                    func settle() { window.layoutIfNeeded(); controller.view.layoutIfNeeded() }
                    if start != "off" { controller.developmentBuffer(start == "tool" ? "草稿" : "", plugin: start == "tool"); settle() }
                    if expanded { tool.sendActions(for: .touchUpInside); settle() }
                    switch area {
                    case "capsule", "notes": entries.button(.capsule).sendActions(for: .touchUpInside); if area == "notes" { settle(); controller.developmentTurnRibbon("notes") }
                    case "mailbox": entries.button(.mailbox).sendActions(for: .touchUpInside)
                    case "keyboard settings": entries.onHold?(.keyboard)
                    case "tool settings": controller.developmentOpenSettings()
                    default: break
                    }
                    settle()
                    XCTAssertEqual(controller.developmentPanel == nil, area == "keys", name)
                    XCTAssertEqual(controller.developmentNotesPanel != nil, area == "notes", name)
                    XCTAssertEqual(ribbon.isHidden, !(expanded && area == "keys"), name)
                    func assertAtRest(_ name: String) throws {
                        var watched: [(String, UIView)] = [("buffer", v.buffer), ("input", v.source), ("output", v.result), ("keys", v.keys), ("bottom", v.bottom),
                            ("row", try XCTUnwrap(entries.superview)), ("entries", entries), ("switch", entries.bufferSwitch), ("run", controller.developmentRunKey), ("tool key", tool), ("column", ribbon)]
                        watched += entries.caps.map { ("entry \($0.entry)", $0.button as UIView) }
                        watched += ribbon.buttons.enumerated().map { ("tool \($0.offset)", $0.element as UIView) }
                        if let panel = controller.developmentPanel { watched.append(("panel", panel)); watched.append(("panel column", panel.ribbon)) }
                        if let notes = controller.developmentNotesPanel { watched.append(("notes", notes)) }
                        if let gear = ribbon.settingsButton { watched.append(("gear", gear)) }
                        var changes: [String] = []
                        let observers = watched.flatMap { name, view in
                            [view.layer.observe(\.bounds, options: [.old, .new]) { _, change in if change.oldValue != change.newValue { changes.append("\(name) size") } },
                             view.layer.observe(\.position, options: [.old, .new]) { _, change in if change.oldValue != change.newValue { changes.append("\(name) place") } }]
                        }
                        for _ in 0..<2 {
                            let before = controller.developmentLayoutPasses
                            controller.view.setNeedsLayout(); controller.view.layoutIfNeeded()
                            XCTAssertGreaterThan(controller.developmentLayoutPasses, before)
                        }
                        observers.forEach { $0.invalidate() }
                        XCTAssertEqual(changes, [], name)
                    }
                    try assertAtRest(name)
                    // The Buffer's switch, there and back: whatever is below stays, and everything rests after each.
                    if area != "tool settings" {
                        let height = controller.view.bounds.height, on = controller.developmentBufferOn
                        for step in 1...2 {
                            entries.bufferSwitch.sendActions(for: .touchUpInside); settle()
                            XCTAssertEqual(controller.developmentBufferOn, on == (step == 2), name)
                            XCTAssertEqual(controller.developmentPanel == nil, area == "keys", "\(name), switch \(step)")
                            XCTAssertEqual(controller.developmentNotesPanel != nil, area == "notes", "\(name), switch \(step)")
                            try assertAtRest("\(name), Buffer switch \(step)")
                        }
                        XCTAssertEqual(controller.view.bounds.height, height, name)
                    }
                    // The column of tools, there and back: the keys take their new width in the pass that follows, and then rest.
                    guard area == "keys", controller.developmentBufferOn else { continue }
                    let keys = v.keys.frame, open = controller.developmentToolsExpanded
                    for step in 1...2 {
                        let opens = open == (step == 2)
                        try XCTUnwrap(opens ? tool : ribbon.buttons.first { $0.item.id == "collapse" }).sendActions(for: .touchUpInside); settle()
                        XCTAssertEqual(controller.developmentToolsExpanded, opens, name); XCTAssertEqual(ribbon.isHidden, !opens, name); XCTAssertEqual(tool.isHidden, opens, name)
                        step == 1 ? XCTAssertNotEqual(v.keys.frame.width, keys.width, name) : XCTAssertEqual(v.keys.frame, keys, name)
                        try assertAtRest("\(name), tools switch \(step)")
                    }
                }
            }
        }
    }

    func testWhatIsSelectedLooksTheSameOnEntriesRibbonAndChips() throws {
        let (window, controller) = host(); defer { window.isHidden = true }
        let entry = controller.developmentEntries.button(.keyboard)
        entry.sendActions(for: .touchUpInside); window.layoutIfNeeded()
        let panel = try XCTUnwrap(controller.developmentPanel)
        let chip = try XCTUnwrap(panel.chips.first { $0.item.selected }), icon = try XCTUnwrap(panel.ribbon.buttons.first { $0.isSelected })
        func same(_ a: UIColor?, _ b: UIColor?) -> Bool {
            guard let a = a?.resolvedColor(with: window.traitCollection), let b = b?.resolvedColor(with: window.traitCollection) else { return false }
            return a == b
        }
        XCTAssertTrue(same(chip.label.textColor, entry.titleColor(for: .selected)))
        XCTAssertTrue(same(icon.selectedInk, entry.titleColor(for: .selected)))
        XCTAssertTrue(same(chip.backgroundColor, icon.backgroundColor))
    }

    func testARibbonKeepsAHostsOwnSettingsAtItsFoot() {
        let ribbon = PanelRibbon(frame: CGRect(x: 0, y: 0, width: PanelRibbon.width, height: 216))
        var chosen: [String] = [], opened = 0
        ribbon.onSelect = { chosen.append($0) }; ribbon.onSettings = { opened += 1 }
        let items = [RibbonItem(id: "a", title: "甲", symbol: "tray"), RibbonItem(id: "b", title: "乙", symbol: "doc")]
        ribbon.show(items, selected: "b", settings: RibbonItem(id: "settings", title: "设置", symbol: "gearshape"))
        ribbon.layoutIfNeeded()
        XCTAssertEqual(ribbon.buttons.map(\.isSelected), [false, true]); XCTAssertEqual(ribbon.buttons.map(\.accessibilityLabel), ["甲", "乙"])
        let gear = ribbon.settingsButton
        XCTAssertEqual(gear?.accessibilityLabel, "设置"); XCTAssertEqual(gear?.accessibilityIdentifier, "keyboard.panel.ribbon.settings")
        // The gear is pinned at the bottom, below every item, however many there are.
        XCTAssertEqual(gear?.frame.maxY ?? 0, ribbon.bounds.height - 4, accuracy: 0.5)
        XCTAssertLessThanOrEqual(ribbon.buttons.map { $0.convert($0.bounds, to: ribbon).maxY }.max() ?? 0, gear?.frame.minY ?? 0)
        ribbon.buttons[0].sendActions(for: .touchUpInside); gear?.sendActions(for: .touchUpInside)
        XCTAssertEqual(chosen, ["a"]); XCTAssertEqual(opened, 1)
        // More items than fit (a landscape panel) stay above the gear and scroll.
        let many = (0..<9).map { RibbonItem(id: "\($0)", title: "\($0)", symbol: "circle") }
        ribbon.frame.size.height = 150; ribbon.show(many, selected: "0", settings: RibbonItem(id: "settings", title: "设置", symbol: "gearshape")); ribbon.layoutIfNeeded()
        let scroll = ribbon.subviews.compactMap { $0 as? UIScrollView }.first
        XCTAssertLessThanOrEqual(scroll?.frame.maxY ?? .infinity, ribbon.settingsButton?.frame.minY ?? 0)
        XCTAssertGreaterThan(scroll?.contentSize.height ?? 0, scroll?.bounds.height ?? 0)
        XCTAssertTrue(ribbon.buttons.allSatisfy { $0.bounds.height >= 24 })
        // Without one the items take the whole column.
        ribbon.show(items, selected: "a"); ribbon.layoutIfNeeded()
        XCTAssertNil(ribbon.settingsButton); XCTAssertEqual(scroll?.frame.height, ribbon.bounds.height)
    }

    func testPanelsKeepTheirRibbonInsideTheKeyAreaInLandscapeAndCustomLayouts() throws {
        for (width, chord) in [(CGFloat(852), false), (393, true), (852, true)] {
            let (window, controller) = host(width: width); defer { window.isHidden = true }
            if chord { controller.developmentChoose(.chord); window.layoutIfNeeded() }
            for entry in [KeyboardEntry.keyboard, .capsule, .mailbox] {
                controller.developmentEntries.control(entry).sendActions(for: .touchUpInside); window.layoutIfNeeded()
                let panel = try XCTUnwrap(controller.developmentPanel, "\(width) \(chord) \(entry)")
                // 胶囊 and 信箱 bring the Buffer's input line with them, so the keys are measured now. The panel covers them all.
                let keys = controller.layoutViews.keys.convert(controller.layoutViews.keys.bounds, to: controller.view)
                XCTAssertLessThanOrEqual(panel.frame.minY, keys.minY + 0.5, "\(width) \(chord) \(entry)")
                XCTAssertGreaterThanOrEqual(panel.frame.maxY, keys.maxY - 0.5, "\(width) \(chord) \(entry)")
                XCTAssertFalse(panel.ribbon.isHidden); XCTAssertEqual(panel.ribbon.frame.height, panel.bounds.height)
                // The page that is showing has its icon in view, even where a short panel scrolls the rest.
                let chosen = try XCTUnwrap(panel.ribbon.buttons.first { $0.isSelected }, "\(width) \(chord) \(entry)")
                XCTAssertTrue(panel.bounds.contains(chosen.convert(chosen.bounds, to: panel).insetBy(dx: 0.5, dy: 0.5)), "\(width) \(chord) \(entry)")
                XCTAssertGreaterThanOrEqual(chosen.bounds.height, 24)
                // The entries stay above the panel, so the way back is always in reach.
                let row = controller.developmentEntries.convert(controller.developmentEntries.bounds, to: controller.view)
                XCTAssertFalse(controller.developmentEntries.isHidden); XCTAssertLessThanOrEqual(row.maxY, panel.frame.minY + 0.5)
                controller.developmentEntries.control(entry).sendActions(for: .touchUpInside); window.layoutIfNeeded()
                XCTAssertNil(controller.developmentPanel, "\(width) \(chord) \(entry)")
            }
        }
    }

    /// Screens of the entries and panels, for a person to look at. Run with TEST_RUNNER_RIMES_ENTRY_SHOTS=1.
    func testCaptureEntryScreens() async throws {
        try XCTSkipUnless(ProcessInfo.processInfo.environment["RIMES_ENTRY_SHOTS"] != nil, "screens only on request")
        let languages = UserDefaults.standard.object(forKey: "AppleLanguages")
        UserDefaults.standard.set(["zh-Hans"], forKey: "AppleLanguages")
        defer { UserDefaults.standard.set(languages, forKey: "AppleLanguages") }
        let folder = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0].appendingPathComponent("entry-shots")
        try? FileManager.default.removeItem(at: folder)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let clipboard = TextClipboardStore(root: root.appendingPathComponent("clipboard")); try clipboard.clear()
        for text in ["上海市徐汇区示例路 100 号 3 楼", "周五下午三点，会议室 B", "https://example.com/docs/keyboard"] { _ = try clipboard.collect(text) }
        try notes.add("上海市徐汇区示例路 100 号 3 楼\n邮编 200000", title: "地址", now: Date(timeIntervalSince1970: 1_000))
        try notes.add("name@example.com", title: "邮箱", now: Date(timeIntervalSince1970: 2_000))
        try notes.add("好的，收到。\n我看一下，稍后回复你。", now: Date(timeIntervalSince1970: 3_000))
        for (name, width, style) in [("light", CGFloat(393), UIUserInterfaceStyle.light), ("dark", 393, .dark), ("landscape", 852, .light), ("narrow", 375, .light)] {
            // Each set starts with its own two unread texts: opening 信箱 in one set marks them read, and must not for the next.
            let inbox = DeviceInboxStore(root: root.appendingPathComponent("inbox-\(name)"))
            let demo = DeviceLinkDemo(phoneInbox: inbox), devices = KeyboardDevices(inbox: inbox, defaults: defaults) { _ in demo.phone.link }
            await demo.pair()
            let phone = await demo.computer.link.currentState.phones.first?.id
            for text in ["会议纪要第一段：下周一前把初稿发给大家。", "明天见。\n记得带伞"] { _ = try await demo.computer.link.send(text, title: "", to: try XCTUnwrap(phone)) }
            let (window, controller) = host(width: width, height: width > 600 ? 393 : 874); defer { window.isHidden = true }
            window.overrideUserInterfaceStyle = style
            window.rootViewController?.view.backgroundColor = style == .dark ? UIColor(white: 0.17, alpha: 1) : UIColor(red: 0.82, green: 0.83, blue: 0.85, alpha: 1)
            controller.developmentDeviceAccess = true; controller.developmentDevices(devices)
            for _ in 0..<100 where devices.computers.isEmpty || devices.items.count < 2 { try await Task.sleep(nanoseconds: 50_000_000) }
            let entries = controller.developmentEntries
            func tap(_ entry: KeyboardEntry) { entries.control(entry).sendActions(for: .touchUpInside) }
            func grab(_ shot: String) {
                window.layoutIfNeeded(); controller.view.layoutIfNeeded()
                RunLoop.main.run(until: Date().addingTimeInterval(0.05))
                let area = controller.view.frame.insetBy(dx: 0, dy: -10).intersection(window.bounds)
                let format = UIGraphicsImageRendererFormat(); format.scale = 3
                let image = UIGraphicsImageRenderer(bounds: area, format: format).image { window.layer.render(in: $0.cgContext) }
                try? image.pngData()?.write(to: folder.appendingPathComponent("\(name)-\(shot).png"))
            }
            var pitches: [String] = []
            func pitch(_ state: String) {
                window.layoutIfNeeded(); controller.view.layoutIfNeeded()
                let keys = controller.layoutViews.keys.developmentKeyFrames
                guard let q = keys["q"], let w = keys["w"] else { return }
                pitches.append(String(format: "%@ %.0f pt wide, %@: key pitch %.2f pt, cap %.2f x %.2f pt, keys from x=%.2f to %.2f", name, Double(width), state,
                                      Double(w.minX - q.minX), Double(q.width), Double(q.height), Double(controller.layoutViews.keys.frame.minX), Double(controller.layoutViews.keys.frame.maxX)))
            }
            grab("01-keyboard"); pitch("Buffer off")
            tap(.keyboard); grab("02-keyboard-settings-scheme")
            controller.developmentTurnRibbon("layout"); grab("03-keyboard-settings-layout")
            controller.developmentTurnRibbon("keys"); grab("04-keyboard-settings-keys")
            tap(.keyboard)
            tap(.buffer); grab("05-buffer-on-plain-tools-away"); pitch("Buffer on, tools away")
            controller.developmentPlugin(.translate, source: "今天天气很好，我们去公园吧。", output: "The weather is nice today, let's go to the park.")
            grab("06-buffer-on-tool-chosen-tools-away")
            controller.developmentToolKey.sendActions(for: .touchUpInside); grab("07-buffer-on-tool-chosen-tools-open"); pitch("Buffer on, tools open")
            controller.developmentContent(preedit: "ni hao", candidates: ["你好", "你", "尼", "泥", "拟", "逆", "妮"]); grab("07b-buffer-on-candidates-tools-open")
            controller.developmentContent()
            controller.developmentPlugin(nil, source: "这是一段草稿。"); grab("07c-buffer-on-plain-tools-open")
            controller.developmentPlugin(.translate, source: "今天天气很好，我们去公园吧。", output: "The weather is nice today, let's go to the park.")
            controller.developmentOpenSettings(); grab("08-buffer-settings-tool")
            controller.developmentTurnRibbon("plugins"); grab("09-buffer-settings-plugins")
            controller.developmentClosePanel()
            tap(.capsule); grab("10-capsule-clipboard-buffer-on")
            controller.developmentTurnRibbon("notes"); grab("10b-capsule-notes-buffer-on")
            controller.developmentTurnRibbon("clipboard")
            tap(.mailbox); grab("11-mailbox-received-buffer-on")
            controller.developmentTurnRibbon("computers"); grab("12-mailbox-computers-buffer-on")
            // The switch under the open panel: the same lists with the Buffer off.
            tap(.buffer); grab("12b-mailbox-computers-buffer-off")
            controller.developmentTurnRibbon("inbox"); grab("12c-mailbox-received-buffer-off")
            tap(.capsule); grab("12d-capsule-clipboard-buffer-off")
            controller.developmentTurnRibbon("notes"); grab("12e-capsule-notes-buffer-off")
            controller.developmentTurnRibbon("clipboard")
            tap(.keyboard)
            controller.developmentType("nihao"); grab("13-candidates-take-the-row")
            controller.developmentSpace(); grab("14-associations-with-back-key")
            controller.developmentClearAssociations()
            let file = folder.appendingPathComponent("key-pitch.txt")
            let earlier = (try? String(contentsOf: file, encoding: .utf8)) ?? ""
            try (earlier + pitches.joined(separator: "\n") + "\n").write(to: file, atomically: true, encoding: .utf8)
        }
        // An empty notes page.
        do {
            for item in notes.items() { try notes.remove(item.id) }
            let (window, controller) = host(); defer { window.isHidden = true }
            window.rootViewController?.view.backgroundColor = UIColor(red: 0.82, green: 0.83, blue: 0.85, alpha: 1)
            controller.developmentEntries.button(.capsule).sendActions(for: .touchUpInside); controller.developmentTurnRibbon("notes")
            window.layoutIfNeeded(); controller.view.layoutIfNeeded()
            let area = controller.view.frame.insetBy(dx: 0, dy: -10).intersection(window.bounds)
            let format = UIGraphicsImageRendererFormat(); format.scale = 3
            let image = UIGraphicsImageRenderer(bounds: area, format: format).image { window.layer.render(in: $0.cgContext) }
            try? image.pngData()?.write(to: folder.appendingPathComponent("light-16-capsule-notes-empty.png"))
        }
        // Nobody signed in: what 信箱 says then.
        let (window, controller) = host(); defer { window.isHidden = true }
        window.rootViewController?.view.backgroundColor = UIColor(red: 0.82, green: 0.83, blue: 0.85, alpha: 1)
        controller.developmentDeviceAccess = true
        controller.developmentDevices(KeyboardDevices(inbox: DeviceInboxStore(root: root.appendingPathComponent("empty")), defaults: defaults) { .inMemory(MemoryDeviceCloud(), platform: .ios, name: "iPhone", inbox: $0) }, signedIn: false)
        controller.developmentEntries.button(.mailbox).sendActions(for: .touchUpInside); controller.developmentTurnRibbon("computers")
        window.layoutIfNeeded(); controller.view.layoutIfNeeded()
        let area = controller.view.frame.insetBy(dx: 0, dy: -10).intersection(window.bounds)
        let format = UIGraphicsImageRendererFormat(); format.scale = 3
        let image = UIGraphicsImageRenderer(bounds: area, format: format).image { window.layer.render(in: $0.cgContext) }
        try? image.pngData()?.write(to: folder.appendingPathComponent("light-15-mailbox-computers-signed-out.png"))
    }

    // MARK: Helpers

    private func actions(_ menu: UIMenu?) -> [UIAction] {
        menu?.children.flatMap { element -> [UIAction] in
            if let action = element as? UIAction { return [action] }
            return actions(element as? UIMenu)
        } ?? []
    }
    private func find(_ id: String, in view: UIView) -> UIView? {
        view.accessibilityIdentifier == id ? view : view.subviews.lazy.compactMap { self.find(id, in: $0) }.first
    }
    private func host(width: CGFloat = 393, height: CGFloat = 874) -> (UIWindow, KeyboardViewController) {
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: width, height: height))
        let parent = UIViewController(); window.rootViewController = parent; window.makeKeyAndVisible()
        let controller = KeyboardViewController(); controller.layoutNeedsInputModeSwitchKey = false
        controller.loadViewIfNeeded(); controller.developmentResetPreferences(); controller.developmentClipboardHistory(root: root.appendingPathComponent("clipboard")); controller.developmentNotes(notes)
        parent.addChild(controller); parent.view.addSubview(controller.view); controller.didMove(toParent: parent)
        NSLayoutConstraint.activate([controller.view.leadingAnchor.constraint(equalTo: parent.view.leadingAnchor), controller.view.trailingAnchor.constraint(equalTo: parent.view.trailingAnchor), controller.view.bottomAnchor.constraint(equalTo: parent.view.bottomAnchor)])
        controller.viewWillAppear(false); controller.developmentChoose(.pinyin); controller.developmentBuffer(nil)
        controller.layoutProxy.onProxyWrite = { [weak controller] in controller?.textDidChange(nil); controller?.selectionDidChange(nil) }
        // No account and no network: 信箱 shows what the files hold and asks nobody.
        controller.developmentDeviceAccess = false
        controller.developmentDevices(KeyboardDevices(inbox: DeviceInboxStore(root: root.appendingPathComponent("inbox-\(UUID().uuidString)")), defaults: defaults) { .inMemory(MemoryDeviceCloud(), platform: .ios, name: "iPhone", inbox: $0) }, signedIn: false)
        window.layoutIfNeeded(); return (window, controller)
    }
}
