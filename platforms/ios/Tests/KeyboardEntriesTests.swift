import RimesCore
import UIKit
import XCTest
@testable import RIMES

/// The idle candidate row (键盘 · 缓冲区 · 胶囊 · 信箱), the Buffer's tool list, and the panels with a ribbon.
@MainActor final class KeyboardEntriesTests: XCTestCase {
    private var root: URL!
    private var defaults: UserDefaults!
    private var suite = ""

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

    func testTheIdleRowIsFourEntriesAndExactlyOneIsSelected() throws {
        for width: CGFloat in [320, 393, 852] {
            let (window, controller) = host(width: width); defer { window.isHidden = true }
            let entries = controller.developmentEntries
            XCTAssertFalse(entries.isHidden, "\(width)")
            XCTAssertEqual(entries.caps.map(\.entry), [.keyboard, .buffer, .capsule, .mailbox])
            XCTAssertEqual(entries.caps.map { $0.button.title(for: .normal) }, [L("键盘", "Keyboard"), L("缓冲区", "Buffer"), L("胶囊", "Capsule"), L("信箱", "Mailbox")])
            XCTAssertEqual(entries.caps.map(\.button.accessibilityIdentifier), ["keyboard.entry.keyboard", "keyboard.entry.buffer", "keyboard.entry.capsule", "keyboard.entry.mailbox"])
            // Left to right, none over another, each wide enough for its name, across the whole row.
            let frames = entries.caps.map { $0.button.convert($0.button.bounds, to: controller.view) }
            for (left, right) in zip(frames, frames.dropFirst()) { XCTAssertLessThanOrEqual(left.maxX, right.minX + 0.5, "\(width)") }
            XCTAssertEqual(frames[0].minX, 5, accuracy: 0.5); XCTAssertEqual(frames[3].maxX, controller.view.bounds.width - 5, accuracy: 0.5)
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
            func selected() -> [KeyboardEntry] { entries.caps.filter { $0.button.isSelected }.map(\.entry) }
            func tap(_ entry: KeyboardEntry) { entries.button(entry).sendActions(for: .touchUpInside); window.layoutIfNeeded() }
            // Plain typing: 键盘, and the gear in its icon's place says that it opens settings.
            XCTAssertEqual(selected(), [.keyboard]); XCTAssertEqual(entries.button(.keyboard).image(for: .normal), UIImage(systemName: "gearshape.fill"))
            XCTAssertEqual(entries.button(.keyboard).accessibilityTraits.contains(.selected), true)
            for entry in [KeyboardEntry.buffer, .capsule, .mailbox] { XCTAssertEqual(entries.button(entry).image(for: .normal), UIImage(systemName: entry.symbol)) }
            tap(.buffer)
            XCTAssertEqual(selected(), [.buffer]); XCTAssertFalse(controller.layoutViews.buffer.isHidden)
            XCTAssertEqual(entries.button(.keyboard).image(for: .normal), UIImage(systemName: "keyboard"), "Only the selected 键盘 shows the gear")
            tap(.capsule)
            XCTAssertEqual(selected(), [.capsule]); XCTAssertNotNil(controller.developmentClipboardPanel)
            tap(.mailbox)
            XCTAssertEqual(selected(), [.mailbox]); XCTAssertNotNil(controller.developmentInboxPanel); XCTAssertNil(controller.developmentClipboardPanel)
            tap(.keyboard)
            XCTAssertEqual(selected(), [.keyboard]); XCTAssertNil(controller.developmentPanel); XCTAssertTrue(controller.layoutViews.buffer.isHidden)
        }
    }

    func testKeyboardIsPlainTypingAndItsSecondTapOpensTheSettings() throws {
        let (window, controller) = host(); defer { window.isHidden = true }
        let entries = controller.developmentEntries, keyboard = entries.button(.keyboard)
        func tap(_ button: UIControl) { button.sendActions(for: .touchUpInside); window.layoutIfNeeded() }
        // From the Buffer, 键盘 closes it and opens nothing.
        controller.developmentBuffer("草稿"); window.layoutIfNeeded()
        XCTAssertEqual(controller.developmentSelectedEntry, .buffer)
        tap(keyboard)
        XCTAssertTrue(controller.layoutViews.buffer.isHidden); XCTAssertNil(controller.developmentPanel)
        // Tapped again, it opens the keyboard settings over the keys, and plain typing stays plain.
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
        XCTAssertNil(controller.developmentPanel); XCTAssertEqual(controller.developmentSelectedEntry, .buffer)
        XCTAssertEqual(controller.developmentBufferSource.text, "草稿")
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

    func testCapsuleFromPlainTypingGoesBackToItUnlessSomethingWasTaken() throws {
        let store = TextClipboardStore(root: root.appendingPathComponent("clipboard")); try store.clear()
        let entry = try XCTUnwrap(store.collect("收货地址").first)
        let (window, controller) = host(); defer { window.isHidden = true }
        let entries = controller.developmentEntries
        func tap(_ entry: KeyboardEntry) { entries.button(entry).sendActions(for: .touchUpInside); window.layoutIfNeeded() }
        tap(.capsule)
        let panel = try XCTUnwrap(controller.developmentPanel)
        XCTAssertNotNil(controller.developmentClipboardPanel); XCTAssertEqual(controller.developmentSelectedEntry, .capsule)
        XCTAssertEqual(panel.ribbon.buttons.map(\.item.id), ["clipboard"]); XCTAssertEqual(panel.ribbon.selected, "clipboard")
        XCTAssertEqual(panel.ribbon.buttons.first?.accessibilityLabel, L("剪贴板", "Clipboard"))
        // The selected entry closes its panel. Nothing was taken, so it is plain typing again.
        tap(.capsule)
        XCTAssertNil(controller.developmentPanel); XCTAssertEqual(controller.developmentSelectedEntry, .keyboard); XCTAssertTrue(controller.layoutViews.buffer.isHidden)
        // So does the panel's own close key.
        tap(.capsule)
        try XCTUnwrap(find("keyboard.panel.close", in: panel) as? UIButton).sendActions(for: .touchUpInside); window.layoutIfNeeded()
        XCTAssertNil(controller.developmentPanel); XCTAssertEqual(controller.developmentSelectedEntry, .keyboard)
        // Through 信箱 and back it is still plain typing underneath.
        tap(.capsule); tap(.mailbox); tap(.mailbox)
        XCTAssertNil(controller.developmentPanel); XCTAssertEqual(controller.developmentSelectedEntry, .keyboard)
        // A text taken from it waits in the Buffer, and never goes into the app by itself.
        tap(.capsule)
        controller.developmentSelectClipboard(entry.id); window.layoutIfNeeded()
        XCTAssertNil(controller.developmentPanel); XCTAssertEqual(controller.developmentSelectedEntry, .buffer)
        XCTAssertEqual(controller.developmentBufferSource.text, "收货地址"); XCTAssertTrue(controller.layoutProxy.native.text.isEmpty)
        // Opened from the Buffer, the panel closes back to the Buffer.
        tap(.capsule); tap(.capsule)
        XCTAssertEqual(controller.developmentSelectedEntry, .buffer); XCTAssertEqual(controller.developmentBufferSource.text, "收货地址")
        // 缓冲区 closes another entry's panel as well.
        tap(.mailbox); tap(.buffer)
        XCTAssertNil(controller.developmentPanel); XCTAssertEqual(controller.developmentSelectedEntry, .buffer)
    }

    func testTheBufferOpensWithTheToolItHadLast() throws {
        let (window, controller) = host(); defer { window.isHidden = true }
        let entries = controller.developmentEntries, ribbon = controller.developmentBufferRibbon
        func tap(_ button: UIControl) { button.sendActions(for: .touchUpInside); window.layoutIfNeeded() }
        func tool(_ plugin: KeyboardPlugin?) throws -> RibbonButton { try XCTUnwrap(ribbon.buttons.first { $0.item.id == plugin?.rawValue ?? "buffer" }) }
        XCTAssertTrue(ribbon.isHidden)
        tap(entries.button(.buffer))
        XCTAssertNil(controller.developmentSelectedPlugin); XCTAssertEqual(entries.button(.buffer).image(for: .normal), UIImage(systemName: KeyboardEntry.buffer.symbol))
        // The tools are put away until their key, left of the input line, opens them.
        XCTAssertTrue(ribbon.isHidden); XCTAssertFalse(controller.developmentToolKey.isHidden)
        tap(controller.developmentToolKey)
        XCTAssertFalse(ribbon.isHidden); XCTAssertEqual(ribbon.selected, "buffer"); XCTAssertTrue(controller.developmentToolKey.isHidden)
        // The selected 缓冲区 has nothing more to open: its tools stand beside the keys.
        tap(entries.button(.buffer))
        XCTAssertEqual(controller.developmentSelectedEntry, .buffer); XCTAssertNil(controller.developmentPanel); XCTAssertFalse(entries.isHidden)
        tap(try tool(.translate))
        XCTAssertEqual(controller.developmentSelectedPlugin, .translate); XCTAssertEqual(controller.developmentLastTool, KeyboardPlugin.translate.rawValue)
        // 缓冲区 shows the tool beside its name, and the column shows it filled.
        XCTAssertEqual(entries.button(.buffer).image(for: .normal), UIImage(systemName: KeyboardPlugin.translate.symbol))
        XCTAssertEqual(ribbon.selected, KeyboardPlugin.translate.rawValue); XCTAssertTrue(try tool(.translate).isSelected); XCTAssertFalse(try tool(nil).isSelected)
        tap(entries.button(.keyboard))
        XCTAssertNil(controller.developmentSelectedPlugin); XCTAssertTrue(controller.layoutViews.buffer.isHidden); XCTAssertTrue(ribbon.isHidden)
        tap(entries.button(.buffer))
        XCTAssertEqual(controller.developmentSelectedPlugin, .translate); XCTAssertTrue(try tool(.translate).isSelected)
        XCTAssertEqual(controller.layoutViews.source.placeholder, KeyboardPlugin.translate.placeholder)
        // The tool in use, tapped again, stays; the plain Buffer is the first item, and it is remembered as well.
        tap(try tool(.translate))
        XCTAssertEqual(controller.developmentSelectedPlugin, .translate)
        tap(try tool(nil))
        XCTAssertNil(controller.developmentSelectedPlugin); XCTAssertNil(controller.developmentLastTool); XCTAssertEqual(ribbon.selected, "buffer")
        tap(entries.button(.keyboard)); tap(entries.button(.buffer))
        XCTAssertNil(controller.developmentSelectedPlugin)
        // Holding a tool opens its settings, as holding a shortcut did.
        ribbon.onHold?(KeyboardPlugin.poem.rawValue); window.layoutIfNeeded()
        XCTAssertEqual(controller.developmentSelectedPlugin, .poem); XCTAssertEqual(controller.developmentPanel?.ribbon.selected, "tool")
        XCTAssertTrue(ribbon.isHidden, "The panel covers the keys and the column beside them")
        // A plugin that has been switched off in the app does not come back.
        controller.developmentClosePanel(); tap(entries.button(.keyboard))
        try controller.developmentDisablePlugin(.poem)
        tap(entries.button(.buffer))
        XCTAssertNil(controller.developmentSelectedPlugin)
    }

    func testAnOpenPanelLeavesTheBufferItsInputLineAndGivesItBackAfterwards() throws {
        for expanded in [false, true] {
            let (window, controller) = host(); defer { window.isHidden = true }
            let v = controller.layoutViews, entries = controller.developmentEntries, ribbon = controller.developmentBufferRibbon, tool = controller.developmentToolKey
            func frame(_ view: UIView) -> CGRect { view.convert(view.bounds, to: controller.view) }
            func tap(_ entry: KeyboardEntry) { entries.button(entry).sendActions(for: .touchUpInside); window.layoutIfNeeded() }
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
                // The tool key (while the tools are put away), the input and Send share the one line, in that
                // order, none over another, from the row's left end to its right.
                let send = controller.developmentSendKey.isHidden ? v.insert : controller.developmentSendKey
                let line = ((expanded ? [] : [tool]) + [v.source, send]).map(frame)
                for (left, right) in zip(line, line.dropFirst()) { XCTAssertLessThanOrEqual(left.maxX, right.minX + 0.5, "\(entry)") }
                XCTAssertTrue(line.allSatisfy { abs($0.minY - line[0].minY) < 0.5 }, "\(entry)")
                XCTAssertEqual(line[0].minX, frame(v.buffer).minX, accuracy: 0.5); XCTAssertEqual(line.last?.maxX ?? 0, frame(v.buffer).maxX, accuracy: 0.5)
                // The panel covers the keys, and the tools beside them, edge to edge.
                XCTAssertTrue(ribbon.isHidden, "\(entry)")
                XCTAssertEqual(panel.frame.minX, 0, accuracy: 2); XCTAssertEqual(panel.frame.maxX, controller.view.bounds.width, accuracy: 2)
                controller.developmentClosePanel(); window.layoutIfNeeded()
                XCTAssertFalse(v.result.isHidden, "\(entry)"); XCTAssertEqual(frame(v.buffer), whole, "\(entry)"); XCTAssertEqual(frame(entries), row, "\(entry)")
                XCTAssertEqual(frame(v.keys), keys, "\(entry)"); XCTAssertEqual(ribbon.isHidden, !expanded, "\(entry)")
                XCTAssertEqual(controller.developmentBufferSource.text, "草稿")
            }
            // Its own settings change what the second line shows, so that line stays.
            controller.developmentOpenSettings(); window.layoutIfNeeded()
            XCTAssertFalse(v.result.isHidden); XCTAssertEqual(frame(v.buffer), whole); XCTAssertEqual(controller.view.bounds.height, height)
            XCTAssertEqual(try XCTUnwrap(controller.developmentPanel).frame.minY, keys.minY, accuracy: 0.5)
            // The tool key under a panel puts the panel away and shows the tools.
            if !expanded {
                tap(.capsule); tool.sendActions(for: .touchUpInside); window.layoutIfNeeded()
                XCTAssertNil(controller.developmentPanel); XCTAssertFalse(ribbon.isHidden); XCTAssertEqual(controller.developmentSelectedEntry, .buffer)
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
        for start in ["typing", "buffer", "tool"] {
            for expanded in [false, true] {
                // Nil is no panel.
                for entry in [nil, KeyboardEntry.capsule, .mailbox, .keyboard, .buffer] {
                    if start == "typing" && (entry == nil || entry == .buffer || expanded) { continue }
                    let name = "\(start) \(expanded ? "tools open" : "tools away") \(entry.map { "\($0)" } ?? "no panel")"
                    let (window, controller) = host(); defer { window.isHidden = true }
                    let v = controller.layoutViews, ribbon = controller.developmentBufferRibbon, tool = controller.developmentToolKey
                    if start != "typing" { controller.developmentBuffer(start == "tool" ? "草稿" : "", plugin: start == "tool"); window.layoutIfNeeded() }
                    if expanded { tool.sendActions(for: .touchUpInside); window.layoutIfNeeded() }
                    switch entry {
                    case nil: break
                    case .keyboard: controller.developmentEntries.onHold?(.keyboard)
                    case .buffer: controller.developmentOpenSettings()
                    case let entry?: controller.developmentEntries.button(entry).sendActions(for: .touchUpInside)
                    }
                    window.layoutIfNeeded(); controller.view.layoutIfNeeded()
                    XCTAssertEqual(controller.developmentPanel == nil, entry == nil, name)
                    XCTAssertEqual(ribbon.isHidden, !(expanded && entry == nil), name)
                    func assertAtRest(_ name: String) throws {
                        var watched: [(String, UIView)] = [("buffer", v.buffer), ("input", v.source), ("output", v.result), ("keys", v.keys), ("bottom", v.bottom),
                            ("row", try XCTUnwrap(controller.developmentEntries.superview)), ("run", controller.developmentRunKey), ("tool key", tool), ("column", ribbon)]
                        watched += ribbon.buttons.enumerated().map { ("tool \($0.offset)", $0.element as UIView) }
                        if let panel = controller.developmentPanel { watched.append(("panel", panel)) }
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
                    // The switch: the keys take their new width in the pass that follows it, and then rest.
                    guard entry == nil else { continue }
                    let keys = v.keys.frame
                    for step in 1...2 {
                        let open = expanded == (step == 2)
                        try XCTUnwrap(open ? tool : ribbon.buttons.first { $0.item.id == "collapse" }).sendActions(for: .touchUpInside)
                        window.layoutIfNeeded(); controller.view.layoutIfNeeded()
                        XCTAssertEqual(controller.developmentToolsExpanded, open, name); XCTAssertEqual(ribbon.isHidden, !open, name); XCTAssertEqual(tool.isHidden, open, name)
                        step == 1 ? XCTAssertNotEqual(v.keys.frame.width, keys.width, name) : XCTAssertEqual(v.keys.frame, keys, name)
                        try assertAtRest("\(name), switch \(step)")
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
                controller.developmentEntries.button(entry).sendActions(for: .touchUpInside); window.layoutIfNeeded()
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
                controller.developmentEntries.button(entry).sendActions(for: .touchUpInside); window.layoutIfNeeded()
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
            func tap(_ entry: KeyboardEntry) { entries.button(entry).sendActions(for: .touchUpInside) }
            func grab(_ shot: String) {
                window.layoutIfNeeded(); controller.view.layoutIfNeeded()
                RunLoop.main.run(until: Date().addingTimeInterval(0.05))
                let area = controller.view.frame.insetBy(dx: 0, dy: -10).intersection(window.bounds)
                let format = UIGraphicsImageRendererFormat(); format.scale = 3
                let image = UIGraphicsImageRenderer(bounds: area, format: format).image { window.layer.render(in: $0.cgContext) }
                try? image.pngData()?.write(to: folder.appendingPathComponent("\(name)-\(shot).png"))
            }
            grab("01-keyboard")
            tap(.keyboard); grab("02-keyboard-settings-scheme")
            controller.developmentTurnRibbon("layout"); grab("03-keyboard-settings-layout")
            controller.developmentTurnRibbon("keys"); grab("04-keyboard-settings-keys")
            tap(.keyboard)
            tap(.buffer); grab("05-buffer-plain-tools-away")
            controller.developmentPlugin(.translate, source: "今天天气很好，我们去公园吧。", output: "The weather is nice today, let's go to the park.")
            grab("06-buffer-tool-chosen-tools-away")
            controller.developmentToolKey.sendActions(for: .touchUpInside); grab("07-buffer-tool-chosen-tools-open")
            controller.developmentContent(preedit: "ni hao", candidates: ["你好", "你", "尼", "泥", "拟", "逆", "妮"]); grab("07b-buffer-candidates-tools-open")
            controller.developmentContent()
            controller.developmentPlugin(nil, source: "这是一段草稿。"); grab("07c-buffer-plain-tools-open")
            controller.developmentPlugin(.translate, source: "今天天气很好，我们去公园吧。", output: "The weather is nice today, let's go to the park.")
            controller.developmentOpenSettings(); grab("08-buffer-settings-tool")
            controller.developmentTurnRibbon("plugins"); grab("09-buffer-settings-plugins")
            controller.developmentClosePanel()
            tap(.capsule); grab("10-capsule-clipboard")
            tap(.mailbox); grab("11-mailbox-received")
            controller.developmentTurnRibbon("computers"); grab("12-mailbox-computers")
            tap(.keyboard)
            controller.developmentType("nihao"); grab("13-candidates-take-the-row")
            controller.developmentSpace(); grab("14-associations-with-back-key")
            controller.developmentClearAssociations()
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
        controller.loadViewIfNeeded(); controller.developmentResetPreferences(); controller.developmentClipboardHistory(root: root.appendingPathComponent("clipboard"))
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
