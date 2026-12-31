import RimesCore
import UIKit
import XCTest
@testable import RIMES

/// 信箱 › 电脑 › 取剪贴板 in the keyboard: docs/architecture/clipboard-fetch.md. A phone and a computer
/// of one account; only the service between them is made up.
@MainActor final class KeyboardClipboardFetchTests: XCTestCase {
    private var root: URL!
    private var defaults: UserDefaults!
    private var suite = ""
    private var store: DeviceInboxStore { DeviceInboxStore(root: root.appendingPathComponent("inbox")) }
    private var notes: CapsuleNoteStore { CapsuleNoteStore(root: root.appendingPathComponent("notes")) }

    override func setUp() {
        super.setUp()
        root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true)
        suite = "KeyboardClipboardFetchTests-\(UUID().uuidString)"
        defaults = UserDefaults(suiteName: suite)
    }
    override func tearDown() {
        try? FileManager.default.removeItem(at: root)
        defaults.removePersistentDomain(forName: suite)
        super.tearDown()
    }

    // MARK: Only the tap asks

    func testOnlyTheTapAsksAndTheTextsAreListedUnderThatComputer() async throws {
        let copied = Date(timeIntervalSince1970: (Date().timeIntervalSince1970 - 600).rounded(.down))
        let clipboard = Clipboard([.init(text: "现在的剪贴板\n第二行"), .init(text: "十分钟前复制的", copiedAt: copied)])
        let (window, controller, devices, _) = try await paired(clipboard); defer { window.isHidden = true }
        let computer = devices.computers[0]
        // The keyboard came up, 信箱 opened, 电脑 was turned to, the page was laid out and drawn again: nothing was asked.
        controller.developmentEntries.button(.mailbox).sendActions(for: .touchUpInside); window.layoutIfNeeded()
        controller.developmentTurnRibbon("computers"); window.layoutIfNeeded()
        let panel = try XCTUnwrap(controller.developmentComputersPanel)
        devices.refresh(); controller.view.setNeedsLayout(); window.layoutIfNeeded()
        try await Task.sleep(nanoseconds: 600_000_000)
        XCTAssertEqual(clipboard.asked, 0); XCTAssertEqual(controller.developmentFetched, [:]); XCTAssertEqual(panel.developmentLines, [])
        // The row: the name, then 发送 and 取剪贴板, each whole, none over another, and each with a label that names the computer.
        var cell = try XCTUnwrap(panel.developmentCell(computer.id))
        XCTAssertEqual(cell.name.text, "书房的 Mac")
        XCTAssertEqual(cell.fetch.title(for: .normal), L("取剪贴板", "Fetch clipboard")); XCTAssertTrue(cell.fetch.isEnabled); XCTAssertFalse(cell.spinner.isAnimating)
        XCTAssertLessThanOrEqual(cell.name.frame.maxX, cell.send.frame.minX); XCTAssertLessThanOrEqual(cell.send.frame.maxX, cell.fetch.frame.minX)
        XCTAssertLessThanOrEqual(cell.fetch.frame.maxX, cell.contentView.bounds.maxX); XCTAssertGreaterThan(cell.name.frame.width, 60)
        for button in [cell.send, cell.fetch] {
            let label = try XCTUnwrap(button.titleLabel)
            XCTAssertGreaterThanOrEqual(button.bounds.width, ceil(label.intrinsicContentSize.width) * 0.75)
            XCTAssertEqual(button.accessibilityLabel?.contains("书房的 Mac"), true)
        }
        // The tap asks once. While the answer is on its way the button cannot be tapped, and shows that it waits.
        cell.fetch.sendActions(for: .touchUpInside); window.layoutIfNeeded()
        XCTAssertEqual(controller.developmentFetched[computer.id], .waiting)
        cell = try XCTUnwrap(panel.developmentCell(computer.id))
        XCTAssertFalse(cell.fetch.isEnabled); XCTAssertTrue(cell.spinner.isAnimating); XCTAssertEqual(cell.fetch.accessibilityValue, L("正在取…", "Fetching…"))
        cell.fetch.sendActions(for: .touchUpInside)
        try await waitUntil { controller.developmentFetched[computer.id] != .waiting }
        window.layoutIfNeeded()
        XCTAssertEqual(clipboard.asked, 1)
        XCTAssertEqual(controller.developmentFetched[computer.id], .texts([.init(text: "现在的剪贴板\n第二行"), .init(text: "十分钟前复制的", copiedAt: copied)]))
        // Under the computer: one line a text, and when it was copied where the computer knows.
        let lines = panel.developmentLines
        XCTAssertEqual(lines.count, 2); XCTAssertEqual(lines.first, "现在的剪贴板 第二行")
        XCTAssertTrue(lines[1].hasPrefix("十分钟前复制的，"), "\(lines)"); XCTAssertGreaterThan(lines[1].count, "十分钟前复制的，".count)
        cell = try XCTUnwrap(panel.developmentCell(computer.id))
        XCTAssertTrue(cell.fetch.isEnabled); XCTAssertFalse(cell.spinner.isAnimating)
        // Nothing went anywhere by itself: not the app, not the Buffer, not 胶囊, not the disk.
        XCTAssertEqual(controller.layoutProxy.native.text, ""); XCTAssertEqual(controller.developmentBufferSource.text, ""); XCTAssertFalse(controller.developmentBufferOn)
        XCTAssertEqual(notes.items().count, 0); XCTAssertEqual(devices.items.count, 0)
        XCTAssertFalse(try everythingWritten().contains("十分钟前复制的"))
        // Drawing the page again asks nothing, and neither does anything else until the next tap.
        devices.refresh(); controller.view.setNeedsLayout(); window.layoutIfNeeded()
        try await Task.sleep(nanoseconds: 500_000_000)
        XCTAssertEqual(clipboard.asked, 1)
    }

    // MARK: Taking a text

    func testAFetchedTextFollowsTheBuffersSwitchAndCanBeKept() async throws {
        let clipboard = Clipboard([.init(text: "第一条"), .init(text: "第二条")])
        let (window, controller, devices, _) = try await paired(clipboard); defer { window.isHidden = true }
        let computer = devices.computers[0], entries = controller.developmentEntries
        func tap(_ entry: KeyboardEntry) { entries.control(entry).sendActions(for: .touchUpInside); window.layoutIfNeeded() }
        func fetch() async throws -> DeviceComputersPanel {
            if controller.developmentPanel == nil { tap(.mailbox) }
            controller.developmentTurnRibbon("computers"); window.layoutIfNeeded()
            let panel = try XCTUnwrap(controller.developmentComputersPanel)
            // The computer takes a moment between two requests of one phone.
            for _ in 0..<40 {
                try XCTUnwrap(panel.developmentCell(computer.id)).fetch.sendActions(for: .touchUpInside)
                try await waitUntil { controller.developmentFetched[computer.id] != .waiting }
                if case .texts = controller.developmentFetched[computer.id] { break }
                try await Task.sleep(nanoseconds: 100_000_000)
            }
            window.layoutIfNeeded()
            XCTAssertEqual(panel.developmentLines, ["第一条", "第二条"])
            return panel
        }
        func titles(_ menu: UIMenu?) -> [String] { (menu?.children ?? []).compactMap { ($0 as? UIAction)?.title } }
        func choose(_ title: String, in menu: UIMenu?) throws {
            try XCTUnwrap((menu?.children ?? []).compactMap { $0 as? UIAction }.first { $0.title == title }).performWithSender(nil, target: nil); window.layoutIfNeeded()
        }
        let insert = L("直接上屏", "Insert"), add = L("加入缓冲区", "Add to Buffer"), keep = L("存进胶囊", "Keep in Capsule")
        let first = DeviceComputersPanel.TextID(computer: computer.id, index: 0), second = DeviceComputersPanel.TextID(computer: computer.id, index: 1)
        // Buffer off: a tap inserts it into the app, once, and adds nothing to the Buffer. The list stays for the next.
        var panel = try await fetch()
        XCTAssertEqual(titles(panel.menu(for: first)), [add, keep], "Nothing to delete: the list goes with the page")
        panel.onSelect?(first); window.layoutIfNeeded()
        XCTAssertEqual(controller.layoutProxy.native.text, "第一条"); XCTAssertFalse(controller.developmentBufferOn); XCTAssertEqual(controller.developmentBufferSource.text, "")
        XCTAssertNotNil(controller.developmentComputersPanel); XCTAssertEqual(panel.developmentLines, ["第一条", "第二条"])
        // 存进胶囊 makes a note of it, and that is the only way it reaches the disk.
        XCTAssertFalse(try everythingWritten().contains("第二条"))
        try choose(keep, in: panel.menu(for: second))
        XCTAssertEqual(notes.items().map(\.excerpt), ["第二条"]); XCTAssertEqual(controller.layoutProxy.native.text, "第一条")
        XCTAssertNotNil(controller.developmentComputersPanel)
        // The switch under the open page: the list is still there, and now a tap adds to the Buffer and nothing goes into the app.
        tap(.buffer)
        XCTAssertTrue(controller.developmentBufferOn); panel = try XCTUnwrap(controller.developmentComputersPanel)
        XCTAssertEqual(panel.developmentLines, ["第一条", "第二条"]); XCTAssertEqual(titles(panel.menu(for: first)), [insert, keep])
        panel.onSelect?(second); window.layoutIfNeeded()
        XCTAssertEqual(controller.developmentBufferSource.text, "第二条"); XCTAssertEqual(controller.layoutProxy.native.text, "第一条")
        // Taken into the Buffer, the panel is put away, and the list is gone with it.
        XCTAssertNil(controller.developmentPanel); XCTAssertEqual(controller.developmentFetched, [:])
        // Buffer on, the other way: straight into the app once, and the Buffer keeps what it has.
        panel = try await fetch()
        try choose(insert, in: panel.menu(for: first))
        XCTAssertEqual(controller.layoutProxy.native.text, "第一条第一条"); XCTAssertEqual(controller.developmentBufferSource.text, "第二条")
        // Buffer off, the other way: the Buffer turns on and takes it.
        tap(.buffer); XCTAssertFalse(controller.developmentBufferOn)
        panel = try XCTUnwrap(controller.developmentComputersPanel)
        try choose(add, in: panel.menu(for: first))
        XCTAssertTrue(controller.developmentBufferOn); XCTAssertEqual(controller.developmentBufferSource.text, "第二条第一条"); XCTAssertEqual(controller.layoutProxy.native.text, "第一条第一条")
    }

    // MARK: The list is in memory only

    func testTheListIsDroppedWithThePage() async throws {
        let clipboard = Clipboard([.init(text: "只在内存里")])
        let (window, controller, devices, _) = try await paired(clipboard); defer { window.isHidden = true }
        let computer = devices.computers[0], entries = controller.developmentEntries
        func tap(_ entry: KeyboardEntry) { entries.control(entry).sendActions(for: .touchUpInside); window.layoutIfNeeded() }
        func fetched() async throws {
            if controller.developmentPanel == nil { tap(.mailbox) }
            controller.developmentTurnRibbon("computers"); window.layoutIfNeeded()
            for _ in 0..<40 {
                try XCTUnwrap(controller.developmentComputersPanel?.developmentCell(computer.id)).fetch.sendActions(for: .touchUpInside)
                try await waitUntil { controller.developmentFetched[computer.id] != .waiting }
                if case .texts = controller.developmentFetched[computer.id] { break }
                try await Task.sleep(nanoseconds: 100_000_000)
            }
            window.layoutIfNeeded()
            XCTAssertEqual(controller.developmentComputersPanel?.developmentLines, ["只在内存里"])
        }
        func assertGone(_ how: String) throws {
            XCTAssertEqual(controller.developmentFetched, [:], how)
            if let panel = controller.developmentComputersPanel { window.layoutIfNeeded(); XCTAssertEqual(panel.developmentLines, [], how) }
            XCTAssertFalse(try everythingWritten().contains("只在内存里"), how)
        }
        // The panel's close key.
        try await fetched()
        controller.developmentClosePanel(); window.layoutIfNeeded()
        try assertGone("closed"); tap(.mailbox); controller.developmentTurnRibbon("computers"); window.layoutIfNeeded(); try assertGone("opened again")
        // 键盘, and another entry.
        try await fetched(); tap(.keyboard); try assertGone("键盘")
        try await fetched(); tap(.capsule); try assertGone("胶囊"); tap(.keyboard)
        // The other page of 信箱.
        try await fetched(); controller.developmentTurnRibbon("inbox"); window.layoutIfNeeded(); try assertGone("收件")
        controller.developmentTurnRibbon("computers"); window.layoutIfNeeded(); try assertGone("back on 电脑")
        // The keyboard going away.
        try await fetched(); controller.viewWillDisappear(false); try assertGone("keyboard away")
        controller.viewWillAppear(false); window.layoutIfNeeded()
        // An answer that comes after the page is gone is dropped as well.
        tap(.mailbox); controller.developmentTurnRibbon("computers"); window.layoutIfNeeded()
        try await Task.sleep(nanoseconds: 500_000_000)
        let asked = clipboard.asked
        try XCTUnwrap(controller.developmentComputersPanel?.developmentCell(computer.id)).fetch.sendActions(for: .touchUpInside)
        XCTAssertEqual(controller.developmentFetched[computer.id], .waiting)
        controller.developmentClosePanel(); window.layoutIfNeeded()
        try await waitUntil { clipboard.asked > asked }
        try await Task.sleep(nanoseconds: 500_000_000)
        try assertGone("answered late")
        XCTAssertEqual(controller.layoutProxy.native.text, ""); XCTAssertEqual(controller.developmentBufferSource.text, "")
    }

    // MARK: States

    func testEachAnswerWithoutTextsIsOneLineUnderTheComputer() async throws {
        let clipboard = Clipboard(allowed: false, [.init(text: "不该给出去")])
        let (window, controller, devices, demo) = try await paired(clipboard); defer { window.isHidden = true }
        let computer = devices.computers[0]
        controller.developmentEntries.button(.mailbox).sendActions(for: .touchUpInside); controller.developmentTurnRibbon("computers"); window.layoutIfNeeded()
        let panel = try XCTUnwrap(controller.developmentComputersPanel)
        func ask() async throws -> DeviceComputersPanel.Fetch {
            try XCTUnwrap(panel.developmentCell(computer.id)).fetch.sendActions(for: .touchUpInside)
            XCTAssertEqual(controller.developmentFetched[computer.id], .waiting)
            try await waitUntil { controller.developmentFetched[computer.id] != .waiting }
            window.layoutIfNeeded()
            return try XCTUnwrap(controller.developmentFetched[computer.id])
        }
        /// Asks until the computer no longer says that it is asked too often.
        func answer() async throws -> String {
            let busy = DeviceLinkText.clipboard(.busy, chinese: chinese)
            for _ in 0..<40 {
                guard case .note(let line) = try await ask() else { XCTFail("texts"); return "" }
                if line != busy { XCTAssertEqual(panel.developmentLines, [line]); return line }
                try await Task.sleep(nanoseconds: 100_000_000)
            }
            return busy
        }
        // The switch on the computer is off.
        let off = try await answer()
        XCTAssertEqual(off, DeviceLinkText.clipboard(.off, chinese: chinese)); XCTAssertEqual(off, L("这台电脑没有打开“允许手机取剪贴板”", "This computer does not let phones fetch its clipboard"))
        var cell = try XCTUnwrap(panel.developmentCell(computer.id))
        XCTAssertTrue(cell.fetch.isEnabled, "It can be tapped again"); XCTAssertFalse(cell.spinner.isAnimating)
        clipboard.set(allowed: true)
        // Locked, or a password is being typed.
        clipboard.set(nil)
        let unavailable = try await answer()
        XCTAssertEqual(unavailable, DeviceLinkText.clipboard(.unavailable, chinese: chinese))
        // Nothing on it that is text.
        clipboard.set([])
        let empty = try await answer()
        XCTAssertEqual(empty, DeviceLinkText.clipboardEmpty(chinese: chinese)); XCTAssertEqual(empty, L("电脑的剪贴板里没有文字", "There is no text on the computer's clipboard"))
        // The service cannot be reached.
        await demo.cloud.setOffline(true)
        let offline = try await answer()
        XCTAssertEqual(offline, DeviceLinkText.clipboard(.service(.offline), chinese: chinese))
        await demo.cloud.setOffline(false)
        // A line is replaced by the texts once there are some, and never the other way without a tap.
        clipboard.set([.init(text: "有了")])
        for _ in 0..<40 { if case .texts = try await ask() { break }; try await Task.sleep(nanoseconds: 100_000_000) }
        XCTAssertEqual(panel.developmentLines, ["有了"])
        cell = try XCTUnwrap(panel.developmentCell(computer.id)); XCTAssertTrue(cell.fetch.isEnabled)
        XCTAssertEqual(controller.layoutProxy.native.text, ""); XCTAssertEqual(controller.developmentBufferSource.text, "")
    }

    func testEveryFailureHasItsLineInTheWordsOfTheContract() {
        let failures: [DeviceClipboardFailure] = [.off, .notPaired, .busy, .stale, .unavailable, .refused, .needsUpdate, .noAnswer, .signedOut, .membership,
                                                  .unknownComputer, .pending, .storage, .service(.offline)]
        for chinese in [true, false] {
            var lines: Set<String> = []
            for failure in failures {
                guard case .note(let line) = DeviceComputersPanel.Fetch(.failure(failure), chinese: chinese) else { XCTFail("\(failure)"); continue }
                XCTAssertEqual(line, DeviceLinkText.clipboard(failure, chinese: chinese)); XCTAssertFalse(line.isEmpty); XCTAssertFalse(line.contains("\n"))
                lines.insert(line)
            }
            XCTAssertEqual(lines.count, failures.count, "Each says something of its own")
            XCTAssertEqual(DeviceComputersPanel.Fetch(.success([]), chinese: chinese), .note(DeviceLinkText.clipboardEmpty(chinese: chinese)))
        }
        XCTAssertEqual(DeviceLinkText.clipboard(.noAnswer, chinese: true), "电脑没有回应")
        XCTAssertEqual(DeviceLinkText.clipboard(.off, chinese: true), "这台电脑没有打开“允许手机取剪贴板”")
        // Never more than ten, whatever came.
        let many = (0..<14).map { DeviceClipboardItem(text: "第 \($0) 条") }
        XCTAssertEqual(DeviceComputersPanel.Fetch(.success(many), chinese: true), .texts(Array(many.prefix(10))))
        // One line a text, however it was written.
        XCTAssertEqual(DeviceComputersPanel.preview(" 第一行\n\n第二行\t尾 "), "第一行 第二行 尾")
        XCTAssertNil(DeviceComputersPanel.when(nil)); XCTAssertNotNil(DeviceComputersPanel.when(Date().addingTimeInterval(-90)))
    }

    func testWithoutFullAccessSignInOrMembershipThePageSaysSoAndOffersNothingToTap() async throws {
        // No Full Access: the line the page has for sending, and no row to tap.
        do {
            let clipboard = Clipboard([.init(text: "x")])
            let (window, controller, _, _) = try await paired(clipboard, access: false); defer { window.isHidden = true }
            controller.developmentEntries.button(.mailbox).sendActions(for: .touchUpInside); controller.developmentTurnRibbon("computers"); window.layoutIfNeeded()
            XCTAssertNil(controller.developmentComputersPanel)
            XCTAssertTrue(labels(in: try XCTUnwrap(controller.developmentPanel)).contains { $0.contains(L("完全访问", "Full Access")) })
            XCTAssertEqual(clipboard.asked, 0)
        }
        // Not a member.
        do {
            let clipboard = Clipboard([.init(text: "x")])
            let (window, controller, _, _) = try await paired(clipboard, isMember: false); defer { window.isHidden = true }
            controller.developmentEntries.button(.mailbox).sendActions(for: .touchUpInside); controller.developmentTurnRibbon("computers"); window.layoutIfNeeded()
            XCTAssertNil(controller.developmentComputersPanel)
            XCTAssertTrue(labels(in: try XCTUnwrap(controller.developmentPanel)).contains(DeviceLinkText.membersOnly(chinese: chinese)))
            XCTAssertEqual(clipboard.asked, 0)
        }
        // Nobody signed in.
        do {
            let devices = KeyboardDevices(inbox: store, defaults: defaults) { .inMemory(MemoryDeviceCloud(), platform: .ios, name: "iPhone", inbox: $0) }
            let (window, controller) = host(devices, signedIn: false); defer { window.isHidden = true }
            controller.developmentEntries.button(.mailbox).sendActions(for: .touchUpInside); controller.developmentTurnRibbon("computers"); window.layoutIfNeeded()
            XCTAssertNil(controller.developmentComputersPanel)
            XCTAssertTrue(labels(in: try XCTUnwrap(controller.developmentPanel)).contains(DeviceLinkText.signInFirst(chinese: chinese)))
        }
    }

    // MARK: Layout

    /// With the list open, in both states of the Buffer and through its switch: a layout pass at rest
    /// moves nothing (see `KeyboardEntriesTests.testLayingOutAKeyboardAtRestChangesNoFrame`).
    func testLayingOutThePageWithItsListOpenChangesNoFrame() async throws {
        for width: CGFloat in [393, 375] {
            for bufferOn in [false, true] {
                let clipboard = Clipboard((0..<10).map { .init(text: "第 \($0) 条，一行放得下", copiedAt: $0 == 0 ? nil : Date().addingTimeInterval(Double(-60 * $0))) })
                let (window, controller, devices, _) = try await paired(clipboard, width: width); defer { window.isHidden = true }
                let computer = devices.computers[0], entries = controller.developmentEntries, v = controller.layoutViews, name = "\(width), Buffer \(bufferOn ? "on" : "off")"
                func settle() { window.layoutIfNeeded(); controller.view.layoutIfNeeded() }
                if bufferOn { controller.developmentBuffer("草稿"); settle() }
                entries.button(.mailbox).sendActions(for: .touchUpInside); settle(); controller.developmentTurnRibbon("computers"); settle()
                let panel = try XCTUnwrap(controller.developmentComputersPanel)
                func assertAtRest(_ name: String) throws {
                    var watched: [(String, UIView)] = [("buffer", v.buffer), ("input", v.source), ("keys", v.keys), ("bottom", v.bottom), ("entries", entries), ("switch", entries.bufferSwitch),
                                                       ("panel", try XCTUnwrap(controller.developmentPanel)), ("column", try XCTUnwrap(controller.developmentPanel).ribbon), ("computers", panel)]
                    watched += panel.subviews.enumerated().map { ("part \($0.offset)", $0.element) }
                    if let cell = panel.developmentCell(computer.id) { watched += [("row", cell), ("name", cell.name), ("send", cell.send), ("fetch", cell.fetch)] }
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
                try assertAtRest("\(name), before asking")
                let height = controller.view.bounds.height
                try XCTUnwrap(panel.developmentCell(computer.id)).fetch.sendActions(for: .touchUpInside); settle()
                try assertAtRest("\(name), waiting")
                try await waitUntil { controller.developmentFetched[computer.id] != .waiting }
                settle()
                guard case .texts(let texts) = controller.developmentFetched[computer.id] else { XCTFail(name); continue }
                XCTAssertEqual(texts.count, 10, name); XCTAssertFalse(panel.developmentLines.isEmpty, name)
                XCTAssertEqual(controller.view.bounds.height, height, "\(name): the list scrolls inside the page, and the keyboard keeps its height")
                try assertAtRest("\(name), list open")
                // The row keeps its two actions whole at this width.
                let cell = try XCTUnwrap(panel.developmentCell(computer.id))
                XCTAssertLessThanOrEqual(cell.name.frame.maxX, cell.send.frame.minX, name); XCTAssertLessThanOrEqual(cell.fetch.frame.maxX, cell.contentView.bounds.maxX, name)
                XCTAssertGreaterThan(cell.name.frame.width, 50, name)
                // The Buffer's switch under the list, there and back.
                for step in 1...2 {
                    entries.bufferSwitch.sendActions(for: .touchUpInside); settle()
                    XCTAssertEqual(controller.developmentBufferOn, bufferOn == (step == 2), name)
                    XCTAssertNotNil(controller.developmentComputersPanel, name); XCTAssertEqual(controller.developmentFetched[computer.id], .texts(texts), name)
                    try assertAtRest("\(name), Buffer switch \(step)")
                }
            }
        }
    }

    // MARK: Screens

    /// Draws the page's states into the test's own folder. It runs only when asked to.
    func testCaptureClipboardFetchScreens() async throws {
        guard ProcessInfo.processInfo.environment["RIMES_ENTRY_SHOTS"] == "1" else { throw XCTSkip("Only for screen captures") }
        let folder = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0].appendingPathComponent("fetch-shots", isDirectory: true)
        try? FileManager.default.removeItem(at: folder); try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        for (name, style, width) in [("light", UIUserInterfaceStyle.light, CGFloat(393)), ("dark", .dark, 393), ("narrow", .light, 375)] {
            let now = Date()
            let clipboard = Clipboard([.init(text: "周五下午三点，会议室 B"), .init(text: "https://example.com/docs/keyboard", copiedAt: now.addingTimeInterval(-120)),
                                       .init(text: "上海市徐汇区示例路 100 号 3 楼\n邮编 200000", copiedAt: now.addingTimeInterval(-3_600)), .init(text: "name@example.com", copiedAt: now.addingTimeInterval(-7_200))])
            let (window, controller, devices, _) = try await paired(clipboard, width: width); defer { window.isHidden = true }
            window.overrideUserInterfaceStyle = style
            window.rootViewController?.view.backgroundColor = style == .dark ? UIColor(white: 0.12, alpha: 1) : UIColor(red: 0.82, green: 0.83, blue: 0.85, alpha: 1)
            let computer = devices.computers[0]
            func grab(_ shot: String) {
                window.layoutIfNeeded(); controller.view.layoutIfNeeded()
                let area = controller.view.frame.insetBy(dx: 0, dy: -10).intersection(window.bounds)
                let format = UIGraphicsImageRendererFormat(); format.scale = 3
                let image = UIGraphicsImageRenderer(bounds: area, format: format).image { window.layer.render(in: $0.cgContext) }
                try? image.pngData()?.write(to: folder.appendingPathComponent("\(name)-\(shot).png"))
            }
            func ask() async throws {
                for _ in 0..<40 {
                    try XCTUnwrap(controller.developmentComputersPanel?.developmentCell(computer.id)).fetch.sendActions(for: .touchUpInside)
                    try await waitUntil { controller.developmentFetched[computer.id] != .waiting }
                    if controller.developmentFetched[computer.id] != .note(DeviceLinkText.clipboard(.busy, chinese: chinese)) { break }
                    try await Task.sleep(nanoseconds: 100_000_000)
                }
            }
            controller.developmentEntries.button(.mailbox).sendActions(for: .touchUpInside); controller.developmentTurnRibbon("computers")
            grab("01-computers-buffer-off")
            try XCTUnwrap(controller.developmentComputersPanel?.developmentCell(computer.id)).fetch.sendActions(for: .touchUpInside)
            grab("02-waiting")
            try await waitUntil { controller.developmentFetched[computer.id] != .waiting }
            grab("03-texts-buffer-off")
            controller.developmentEntries.bufferSwitch.sendActions(for: .touchUpInside); grab("04-texts-buffer-on")
            controller.developmentEntries.bufferSwitch.sendActions(for: .touchUpInside)
            clipboard.set(allowed: false); try await ask(); grab("05-switch-off-on-the-computer")
            clipboard.set(allowed: true); clipboard.set([]); try await ask(); grab("06-no-text")
            clipboard.set(nil); try await ask(); grab("07-locked")
        }
    }

    // MARK: Helpers

    private var chinese: Bool { L("zh", "en") == "zh" }

    /// A computer's clipboard, and how often it was asked for.
    private final class Clipboard: DeviceClipboardSource, @unchecked Sendable {
        private let lock = NSLock()
        private var allowed: Bool, texts: [DeviceClipboardItem]?, count = 0
        init(allowed: Bool = true, _ texts: [DeviceClipboardItem]?) { self.allowed = allowed; self.texts = texts }
        private func with<T>(_ body: () -> T) -> T { lock.lock(); defer { lock.unlock() }; return body() }
        func set(allowed: Bool) { with { self.allowed = allowed } }
        func set(_ items: [DeviceClipboardItem]?) { with { texts = items } }
        /// Requests that reached the computer.
        var asked: Int { with { count } }
        func allowsClipboardFetch() async -> Bool { with { allowed } }
        func clipboardTexts(for request: DeviceClipboardRequest) async -> [DeviceClipboardItem]? { with { texts } }
        func answered(_ report: DeviceClipboardReport) async { with { count += 1 } }
    }

    /// All that is in the test's folder (the inbox, 胶囊's notes, the clipboard history) and in its defaults.
    private func everythingWritten() throws -> String {
        var all = ""
        if let files = FileManager.default.enumerator(at: root, includingPropertiesForKeys: nil) {
            for case let file as URL in files { if let data = try? Data(contentsOf: file) { all += String(decoding: data, as: UTF8.self) } }
        }
        all += "\(defaults.dictionaryRepresentation().filter { $0.key.hasPrefix("devices.") || $0.key.hasPrefix("buffer.") })"
        return all
    }
    private func labels(in view: UIView) -> [String] {
        var found: [String] = []
        func collect(_ view: UIView) { if let label = view as? UILabel, let text = label.text { found.append(text) }; view.subviews.forEach(collect) }
        collect(view); return found
    }
    private func waitUntil(_ condition: () -> Bool, file: StaticString = #filePath, line: UInt = #line) async throws {
        for _ in 0..<200 where !condition() { try await Task.sleep(nanoseconds: 50_000_000) }
        XCTAssertTrue(condition(), file: file, line: line)
    }
    /// A keyboard whose phone is paired with one computer, which has that clipboard.
    private func paired(_ clipboard: Clipboard, isMember: Bool = true, access: Bool = true, width: CGFloat = 393) async throws
        -> (UIWindow, KeyboardViewController, KeyboardDevices, DeviceLinkDemo) {
        let demo = DeviceLinkDemo(isMember: isMember, phoneInbox: store, computerClipboard: clipboard)
        let devices = KeyboardDevices(inbox: store, defaults: defaults) { _ in demo.phone.link }
        await demo.pair()
        let (window, controller) = host(devices, access: access, width: width)
        if access { try await waitUntil { devices.state.isLoaded && (devices.computers.count == 1 || !isMember) } }
        window.layoutIfNeeded()
        return (window, controller, devices, demo)
    }
    private func host(_ devices: KeyboardDevices, signedIn: Bool = true, access: Bool = true, width: CGFloat = 393) -> (UIWindow, KeyboardViewController) {
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: width, height: 900))
        let parent = UIViewController(); window.rootViewController = parent; window.makeKeyAndVisible()
        let controller = KeyboardViewController(); controller.layoutNeedsInputModeSwitchKey = false
        controller.loadViewIfNeeded(); controller.developmentResetPreferences(); controller.developmentClipboardHistory(root: root.appendingPathComponent("clipboard"))
        controller.developmentNotes(notes)
        parent.addChild(controller); parent.view.addSubview(controller.view); controller.didMove(toParent: parent)
        NSLayoutConstraint.activate([controller.view.leadingAnchor.constraint(equalTo: parent.view.leadingAnchor), controller.view.trailingAnchor.constraint(equalTo: parent.view.trailingAnchor), controller.view.bottomAnchor.constraint(equalTo: parent.view.bottomAnchor)])
        controller.viewWillAppear(false); controller.developmentChoose(.english); controller.developmentBuffer(nil)
        controller.layoutProxy.onProxyWrite = { [weak controller] in controller?.textDidChange(nil); controller?.selectionDidChange(nil) }
        controller.developmentDeviceAccess = access; controller.developmentDevices(devices, signedIn: signedIn)
        window.layoutIfNeeded(); return (window, controller)
    }
}
