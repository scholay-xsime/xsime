import RimesCore
import UIKit
import XCTest
@testable import RIMES

/// Text from and to the user's other devices, in the keyboard. Only the service between them is made up.
@MainActor final class KeyboardDevicesTests: XCTestCase {
    private var root: URL!
    private var defaults: UserDefaults!
    private var suite = ""
    private var store: DeviceInboxStore { DeviceInboxStore(root: root) }

    override func setUp() {
        super.setUp()
        root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true)
        suite = "KeyboardDevicesTests-\(UUID().uuidString)"
        defaults = UserDefaults(suiteName: suite)
    }
    override func tearDown() {
        try? FileManager.default.removeItem(at: root)
        defaults.removePersistentDomain(forName: suite)
        super.tearDown()
    }

    // MARK: Receiving

    func testAReceivedTextGoesIntoTheBufferAndNoFurther() async throws {
        let demo = DeviceLinkDemo(phoneInbox: store), devices = KeyboardDevices(inbox: store, defaults: defaults) { _ in demo.phone.link }
        await demo.pair()
        let (window, controller) = host(devices); defer { window.isHidden = true }
        let key = try XCTUnwrap(controller.developmentShortcuts.subviews.first { $0.accessibilityIdentifier == "keyboard.shortcut.inbox" } as? UIButton)
        XCTAssertTrue(key.isHidden)
        let plugins = controller.developmentShortcuts.buttons.map { $0.button.convert($0.button.bounds, to: controller.view) }

        let phone = await demo.computer.link.currentState.phones.first?.id
        _ = try await demo.computer.link.send("明天见。\n带伞", title: "", to: try XCTUnwrap(phone))
        try await waitUntil { devices.unread == 1 }
        window.layoutIfNeeded()
        XCTAssertFalse(key.isHidden); XCTAssertEqual(key.title(for: .normal), "1")
        XCTAssertEqual(controller.developmentShortcuts.buttons.map { $0.button.convert($0.button.bounds, to: controller.view) }, plugins, "A text coming in must not move the plugins under a finger")

        controller.developmentBuffer("前后"); controller.developmentBufferCursor(1)
        controller.developmentOpenInbox(); window.layoutIfNeeded()
        let panel = try XCTUnwrap(controller.developmentInboxPanel)
        XCTAssertEqual(store.items().map(\.isNew), [false])
        XCTAssertEqual(controller.developmentBufferSource.text, "前后")
        panel.onSelect?(devices.items[0].id)
        XCTAssertEqual(controller.developmentBufferSource.text, "前明天见。\n带伞后")
        XCTAssertNil(controller.developmentInboxPanel); XCTAssertNil(controller.developmentPanel)
        XCTAssertTrue(controller.layoutProxy.native.text.isEmpty)
        // It stays in the inbox until the user deletes it.
        XCTAssertEqual(store.items().count, 1)
        XCTAssertTrue(key.isHidden)
    }

    func testATextTooLongForTheBufferIsLeftOutAndSaysSo() throws {
        try receive("a", String(repeating: "字", count: 6_000)); try receive("b", String(repeating: "满", count: 3_000))
        let devices = local(), (window, controller) = host(devices); defer { window.isHidden = true }
        controller.developmentBuffer(String(repeating: "有", count: 4_000)); controller.developmentOpenInbox()
        let panel = try XCTUnwrap(controller.developmentInboxPanel), before = controller.developmentBufferSource
        let note = try XCTUnwrap(panel.subviews.first { $0.accessibilityIdentifier == "keyboard.inbox.note" } as? UILabel)
        // More than the Buffer ever holds, and more than it has room for now.
        for (id, expected) in [(try id(of: 6_000, in: devices), "6000"), (try id(of: 3_000, in: devices), "Buffer")] {
            panel.onSelect?(id)
            XCTAssertNotNil(controller.developmentInboxPanel)
            XCTAssertEqual(note.text?.contains(expected), true, note.text ?? "")
            XCTAssertEqual(controller.developmentBufferSource.revision, before.revision)
        }
    }

    func testTheListClosesWithItsFieldAndForgetsWhatItShowed() throws {
        try receive("a", "收货地址")
        for change in 0..<3 {
            let (window, controller) = host(local()); defer { window.isHidden = true }
            controller.developmentOpenInbox(); window.layoutIfNeeded()
            let panel = try XCTUnwrap(controller.developmentInboxPanel)
            let table = try XCTUnwrap(panel.subviews.first { $0 is UITableView } as? UITableView)
            XCTAssertEqual(table.numberOfRows(inSection: 0), 1)
            switch change {
            case 0: controller.layoutProxy.documentIdentifier = UUID(); controller.textDidChange(nil)
            case 1: controller.developmentHostResigned()
            default: controller.viewWillDisappear(false)
            }
            XCTAssertNil(controller.developmentInboxPanel, "\(change)"); XCTAssertNil(controller.developmentPanel, "\(change)")
            XCTAssertEqual(table.numberOfRows(inSection: 0), 0)
            // A touch that was on its way does nothing any more.
            panel.onSelect?(store.items()[0].id); panel.onDelete?(store.items()[0].id)
            XCTAssertEqual(controller.developmentBufferSource.text, ""); XCTAssertEqual(store.items().count, 1)
        }
    }

    func testTheClipboardAndTheInboxTakeTurns() throws {
        try receive("a", "收货地址")
        let (window, controller) = host(local()); defer { window.isHidden = true }
        controller.developmentOpenInbox(); XCTAssertNotNil(controller.developmentInboxPanel)
        controller.developmentOpenClipboard()
        XCTAssertNil(controller.developmentInboxPanel); XCTAssertNotNil(controller.developmentClipboardPanel)
        controller.developmentOpenInbox()
        XCTAssertNotNil(controller.developmentInboxPanel); XCTAssertNil(controller.developmentClipboardPanel)
    }

    func testDeletingFromTheKeyboard() throws {
        try receive("a", "一"); try receive("b", "二")
        let devices = local(), (window, controller) = host(devices); defer { window.isHidden = true }
        controller.developmentOpenInbox()
        let last = devices.items[0].id
        controller.developmentInboxPanel?.onDelete?(last)
        XCTAssertEqual(store.items().count, 1); XCTAssertFalse(store.items().contains { $0.id == last })
        XCTAssertNotNil(controller.developmentInboxPanel)
    }

    func testATextTheAppDeletedIsGoneHereToo() throws {
        try receive("a", "一"); try receive("b", "二")
        let devices = local(), (window, controller) = host(devices); defer { window.isHidden = true }
        // The app is another process, and its word of it may come late or never.
        func deleteElsewhere(_ id: String) throws {
            let files = try FileManager.default.contentsOfDirectory(at: root, includingPropertiesForKeys: nil).filter { $0.lastPathComponent.contains(id) }
            XCTAssertEqual(files.count, 1)
            for file in files { try FileManager.default.removeItem(at: file) }
        }
        XCTAssertEqual(devices.items.count, 2)
        try deleteElsewhere(devices.items[0].id)
        controller.developmentOpenInbox()
        XCTAssertEqual(devices.items.count, 1)
        // And while the list is open.
        let left = devices.items[0].id
        try deleteElsewhere(left)
        controller.developmentInboxPanel?.onSelect?(left)
        XCTAssertTrue(devices.items.isEmpty); XCTAssertNotNil(controller.developmentInboxPanel)
        XCTAssertEqual(controller.developmentBufferSource.text, "")
    }

    func testWithoutFullAccessTheKeyboardOnlyShowsWhatTheAppTookIn() throws {
        try receive("a", "App 收下的")
        let devices = KeyboardDevices(inbox: store, defaults: defaults) { _ in
            XCTFail("The keyboard must not act as a device")
            return .inMemory(MemoryDeviceCloud(), platform: .ios, name: "iPhone")
        }
        let (window, controller) = host(devices, access: false); defer { window.isHidden = true }
        XCTAssertEqual(devices.unread, 1)
        controller.developmentOpenInbox()
        XCTAssertNotNil(controller.developmentInboxPanel)
        XCTAssertEqual(store.items().map(\.isNew), [true], "It must not write there")
        // It has been shown all the same, and the next keyboard knows.
        XCTAssertEqual(devices.unread, 0)
        let later = local(); later.reload()
        XCTAssertEqual(later.unread, 0)
        try receive("b", "看过之后才来的"); later.reload()
        XCTAssertEqual(later.unread, 1)
        let first = try XCTUnwrap(devices.items.first { store.text($0) == "App 收下的" })
        controller.developmentInboxPanel?.onSelect?(first.id)
        XCTAssertEqual(controller.developmentBufferSource.text, "App 收下的")
        controller.developmentOpenSettings(); window.layoutIfNeeded()
        XCTAssertTrue(controller.developmentSendKey.isHidden, "Without Full Access nothing can be sent, so the key inserts")
        // Once there is Full Access, what was shown without it no longer counts as new in the app.
        later.reload()
        XCTAssertEqual(later.markSeen(isAllowed: true).count, 1)
        XCTAssertEqual(store.items().map(\.isNew), [false, false])
    }

    func testNothingIsOfferedToSomebodyWhoIsNotSignedIn() throws {
        let (window, controller) = host(local(), signedIn: false); defer { window.isHidden = true }
        controller.developmentBuffer("草稿"); controller.developmentOpenSettings(); window.layoutIfNeeded()
        XCTAssertFalse(chips(controller).contains("inbox"))
        XCTAssertTrue(controller.developmentSendKey.isHidden)
        controller.developmentClosePanel()
        // What came in before the user signed out can still be read.
        try receive("a", "旧的"); controller.developmentDevices(local(), signedIn: false)
        controller.developmentOpenSettings(); window.layoutIfNeeded()
        XCTAssertTrue(chips(controller).contains("inbox"))
    }

    // MARK: Sending

    func testTheBufferLetsGoOnceTheTextIsHandedOver() async throws {
        let theirs = Received(), demo = DeviceLinkDemo(computerInbox: theirs)
        let devices = KeyboardDevices(inbox: store, defaults: defaults) { _ in demo.phone.link }
        await demo.pair()
        let (window, controller) = host(devices); defer { window.isHidden = true }
        let plane = controller.developmentSendKey, insert = controller.layoutViews.insert
        try await waitUntil { devices.computers.count == 1 }
        controller.developmentBuffer(""); window.layoutIfNeeded()
        XCTAssertFalse(plane.isHidden); XCTAssertFalse(plane.isSelected, "There is nothing to send yet")
        controller.developmentBuffer("第一句。第二句。"); window.layoutIfNeeded()
        XCTAssertTrue(plane.isEnabled); XCTAssertTrue(plane.isSelected); XCTAssertTrue(insert.isHidden)
        XCTAssertEqual(plane.convert(plane.bounds, to: controller.view), insert.convert(insert.bounds, to: controller.view))
        XCTAssertEqual(plane.accessibilityLabel?.contains("书房的 Mac"), true)
        // Twice in a row is once.
        plane.sendActions(for: .touchUpInside); plane.sendActions(for: .touchUpInside)
        try await waitUntil { controller.developmentBufferSource.text.isEmpty }
        for _ in 0..<100 where await theirs.texts.isEmpty { try await Task.sleep(nanoseconds: 50_000_000) }
        try await Task.sleep(nanoseconds: 200_000_000)
        let texts = await theirs.texts
        XCTAssertEqual(texts.map(\.text), ["第一句。第二句。"]); XCTAssertEqual(texts.map(\.title), [""])
        XCTAssertTrue(controller.layoutProxy.native.text.isEmpty, "It goes to the computer, not into the app")
        XCTAssertEqual(devices.lastComputer, devices.computers[0].id)
        // The key says so itself. No words lie over the keys, and the Buffer is there for the next sentence.
        XCTAssertEqual(plane.image(for: .normal), UIImage(systemName: "checkmark")); XCTAssertTrue(controller.developmentStatus.isEmpty)
        controller.developmentType("第三句。")
        XCTAssertEqual(controller.developmentBufferSource.text, "第三句。")
        try await waitUntil { plane.image(for: .normal) == UIImage(systemName: "paperplane") }
        plane.sendActions(for: .touchUpInside)
        try await waitUntil { controller.developmentBufferSource.text.isEmpty }
        for _ in 0..<100 where await theirs.texts.count < 2 { try await Task.sleep(nanoseconds: 50_000_000) }
        let all = await theirs.texts
        XCTAssertEqual(all.map(\.text), ["第一句。第二句。", "第三句。"])
    }

    func testThePlaneKeyInsertsUntilAComputerIsPairedAndReturnAlwaysDoes() async throws {
        let theirs = Received(), demo = DeviceLinkDemo(computerInbox: theirs)
        let devices = KeyboardDevices(inbox: store, defaults: defaults) { _ in demo.phone.link }
        let (window, controller) = host(devices); defer { window.isHidden = true }
        let plane = controller.developmentSendKey, insert = controller.layoutViews.insert
        try await waitUntil { devices.state.isLoaded }
        controller.developmentBuffer("给这里。"); window.layoutIfNeeded()
        XCTAssertTrue(plane.isHidden); XCTAssertFalse(insert.isHidden); XCTAssertTrue(insert.isEnabled)
        controller.developmentHoldInsertButton(); await controller.developmentWaitForDelivery()
        XCTAssertEqual(controller.layoutProxy.native.text, "给这里。")

        await demo.pair(); devices.open(isAllowed: true)
        try await waitUntil { !devices.computers.isEmpty }
        controller.developmentBuffer("也给这里。"); window.layoutIfNeeded()
        XCTAssertFalse(plane.isHidden); XCTAssertTrue(insert.isHidden)
        controller.developmentReturnHeld(); await controller.developmentWaitForDelivery()
        XCTAssertEqual(controller.layoutProxy.native.text, "给这里。也给这里。")
        let texts = await theirs.texts
        XCTAssertTrue(texts.isEmpty)
    }

    /// What is stored is read a moment after the keyboard comes up. A tap in that moment must not put
    /// into the app what was meant for the computer.
    func testThePlaneKeyIsNotTheOtherOneWhileTheDevicesAreRead() async throws {
        let demo = DeviceLinkDemo(); await demo.pair()
        let before = KeyboardDevices(inbox: store, defaults: defaults) { _ in demo.phone.link }
        XCTAssertFalse(before.couldSend)
        before.open(isAllowed: true)
        try await waitUntil { before.couldSend }

        let devices = KeyboardDevices(inbox: store, defaults: defaults) { .inMemory(MemoryDeviceCloud(), platform: .ios, name: "iPhone", inbox: $0) }
        XCTAssertTrue(devices.couldSend); XCTAssertFalse(devices.state.isLoaded)
        let (window, controller) = host(devices, opened: false); defer { window.isHidden = true }
        controller.developmentBuffer("给电脑的。"); window.layoutIfNeeded()
        let plane = controller.developmentSendKey, insert = controller.layoutViews.insert
        XCTAssertFalse(plane.isHidden); XCTAssertFalse(plane.isEnabled); XCTAssertTrue(insert.isHidden)
        // This one has none, as it turns out: from then on the key inserts.
        devices.open(isAllowed: true)
        try await waitUntil { devices.state.isLoaded }
        XCTAssertFalse(devices.couldSend); XCTAssertTrue(plane.isHidden); XCTAssertFalse(insert.isHidden)
    }

    func testATextThatCannotLeaveYetSaysSoInWords() async throws {
        let demo = DeviceLinkDemo(), devices = KeyboardDevices(inbox: store, defaults: defaults) { _ in demo.phone.link }
        await demo.pair()
        let (window, controller) = host(devices); defer { window.isHidden = true }
        try await waitUntil { devices.computers.count == 1 }
        await demo.cloud.setOffline(true)
        controller.developmentBuffer("没有网络。")
        controller.developmentSendKey.sendActions(for: .touchUpInside)
        try await waitUntil { !controller.developmentStatus.isEmpty && !devices.isSending }
        // It is kept and goes out by itself, so the Buffer lets go of it.
        XCTAssertTrue(controller.developmentBufferSource.text.isEmpty)
        XCTAssertEqual(controller.developmentSendKey.image(for: .normal), UIImage(systemName: "paperplane"))
    }

    func testAnAnswerIsSentWithItsLabelAndWhatWasAskedIsNot() async throws {
        let theirs = Received(), demo = DeviceLinkDemo(computerInbox: theirs)
        let devices = KeyboardDevices(inbox: store, defaults: defaults) { _ in demo.phone.link }
        await demo.pair()
        let (window, controller) = host(devices); defer { window.isHidden = true }
        try await waitUntil { devices.computers.count == 1 }
        controller.developmentPlugin(.ask, source: "雨是怎么来的"); window.layoutIfNeeded()
        XCTAssertFalse(controller.developmentSendKey.isHidden); XCTAssertFalse(controller.developmentSendKey.isEnabled, "What is asked goes to the AI, with its own key")
        controller.developmentPlugin(.ask, source: "雨是怎么来的", output: "云里的水滴变重后落下来。")
        controller.developmentSendKey.sendActions(for: .touchUpInside)
        try await waitUntil { controller.developmentBufferSource.text.isEmpty }
        for _ in 0..<100 where await theirs.texts.isEmpty { try await Task.sleep(nanoseconds: 50_000_000) }
        let texts = await theirs.texts
        XCTAssertEqual(texts.map(\.text), ["云里的水滴变重后落下来。"]); XCTAssertEqual(texts.map(\.title), [L("AI 生成", "AI-generated")])
    }

    func testWhatIsNotHandedOverStays() async throws {
        let demo = DeviceLinkDemo(), devices = KeyboardDevices(inbox: store, defaults: defaults) { _ in demo.phone.link }
        await demo.pair()
        let (window, controller) = host(devices); defer { window.isHidden = true }
        try await waitUntil { devices.computers.count == 1 }
        await demo.cloud.setMember(false)
        controller.developmentBuffer("留着")
        controller.developmentSendToComputer(devices.computers[0])
        try await waitUntil { !devices.isSending && !controller.developmentStatus.isEmpty }
        XCTAssertEqual(controller.developmentBufferSource.text, "留着")
        XCTAssertNil(devices.lastComputer)
        // The next look finds out. Then the key is there for the app again.
        devices.refresh()
        try await waitUntil { !devices.state.canSend }
        XCTAssertTrue(controller.developmentSendKey.isHidden); XCTAssertFalse(controller.layoutViews.insert.isHidden)
        XCTAssertFalse(devices.couldSend)
    }

    /// The service takes nothing from a clock that is a week behind, and trying again would not help.
    func testFromAClockThatIsDaysBehindTheTextStaysAndTheReasonIsTold() async throws {
        let theirs = Received(), demo = DeviceLinkDemo(computerInbox: theirs)
        let devices = KeyboardDevices(inbox: store, defaults: defaults) { _ in demo.phone.link }
        await demo.pair()
        let (window, controller) = host(devices); defer { window.isHidden = true }
        try await waitUntil { devices.computers.count == 1 }
        await demo.cloud.setClock(ahead: 8 * 86_400)
        controller.developmentBuffer("留着")
        controller.developmentSendToComputer(devices.computers[0])
        try await waitUntil { !devices.isSending && controller.developmentStatus.contains(L("时间", "time")) }
        XCTAssertEqual(controller.developmentBufferSource.text, "留着")
        // Once it is right again the same text can be sent, and it arrives once.
        await demo.cloud.setClock(ahead: 0)
        controller.developmentSendToComputer(devices.computers[0])
        try await waitUntil { controller.developmentBufferSource.text.isEmpty }
        for _ in 0..<100 where await theirs.texts.isEmpty { try await Task.sleep(nanoseconds: 50_000_000) }
        let texts = await theirs.texts
        XCTAssertEqual(texts.map(\.text), ["留着"])
    }

    func testWritingOnWhileItIsSentKeepsTheBuffer() async throws {
        let theirs = Received(), demo = DeviceLinkDemo(computerInbox: theirs)
        let devices = KeyboardDevices(inbox: store, defaults: defaults) { _ in demo.phone.link }
        await demo.pair()
        let (window, controller) = host(devices); defer { window.isHidden = true }
        try await waitUntil { devices.computers.count == 1 }
        controller.developmentBuffer("已经发出的。")
        controller.developmentSendToComputer(devices.computers[0])
        controller.developmentType("还在写")
        for _ in 0..<100 where await theirs.texts.isEmpty { try await Task.sleep(nanoseconds: 50_000_000) }
        try await waitUntil { !devices.isSending }
        let texts = await theirs.texts
        XCTAssertEqual(texts.map(\.text), ["已经发出的。"])
        XCTAssertEqual(controller.developmentBufferSource.text, "已经发出的。还在写")
    }

    /// Two can be under way at once when 连续打 ends. Which of them the service answers first is not up to them.
    func testTextsHandedOverAtOnceArriveInOrder() async throws {
        let theirs = Received(), demo = DeviceLinkDemo(computerInbox: theirs), (window, _, devices) = try await paired(demo)
        defer { window.isHidden = true }
        for number in 1...8 { devices.send("第 \(number) 句。", title: "", to: devices.computers[0]) { _, _ in } }
        let there = try await arrived(theirs, 8)
        XCTAssertEqual(there, (1...8).map { "第 \($0) 句。" }); XCTAssertFalse(devices.isSending)
    }

    func testTheComputerUsedLastComesFirst() async throws {
        let demo = DeviceLinkDemo(), devices = KeyboardDevices(inbox: store, defaults: defaults) { _ in demo.phone.link }
        await demo.pair()
        let office = DeviceLink.inMemory(demo.cloud, platform: .windows, name: "办公室的电脑")
        await office.start(); await office.showCode()
        guard case .showing(let code, _) = await office.currentState.pairing else { return XCTFail("There is no code") }
        await demo.phone.link.scan(code)
        for _ in 0..<100 {
            if case .asking = await office.currentState.pairing { await office.allowPairing() }
            if case .paired = await office.currentState.pairing { break }
            try await Task.sleep(nanoseconds: 50_000_000)
        }
        await office.closePairing(); await demo.phone.link.closePairing()
        let (window, controller) = host(devices); defer { window.isHidden = true }
        try await waitUntil { devices.computers.count == 2 }
        XCTAssertNil(devices.lastComputer)
        let second = devices.computers[1], plane = controller.developmentSendKey
        controller.developmentBuffer("一段文字"); window.layoutIfNeeded()
        XCTAssertTrue(plane.showsMenuAsPrimaryAction, "The first tap asks which computer")
        XCTAssertEqual(plane.menu?.children.prefix(2).map(\.title), devices.computers.map(\.name))
        plane.sendActions(for: .touchUpInside)
        XCTAssertFalse(devices.isSending)
        let sent = await withCheckedContinuation { done in
            devices.send("一段文字", title: "", to: second) { done.resume(returning: ($0, $1)) }
            XCTAssertTrue(devices.isSending, "From the call on, not only once its task runs")
        }
        XCTAssertEqual(sent.0, .sent, sent.1); XCTAssertFalse(devices.isSending)
        // One of the two is a Mac, the only kind that can be allowed to type what comes in.
        XCTAssertEqual(continuousItem(plane)?.title, L("连续打", "Continuous typing"))
        XCTAssertEqual((continuousItem(plane) as? UIAction)?.subtitle?.contains("书房的 Mac"), true)
        XCTAssertEqual(devices.computers.first, second)
        XCTAssertFalse(plane.showsMenuAsPrimaryAction, "From then on a tap goes to the one used last")
        XCTAssertEqual(plane.menu?.children.compactMap { ($0 as? UIAction)?.state }, [.on, .off])
        XCTAssertEqual(plane.accessibilityLabel?.contains(second.name), true)
        // It is remembered beyond this process.
        let later = KeyboardDevices(inbox: store, defaults: defaults) { _ in demo.phone.link }
        later.open(isAllowed: true)
        try await waitUntil { later.computers.count == 2 }
        XCTAssertEqual(later.computers.first, second); XCTAssertEqual(later.lastComputer, second.id)
    }

    // MARK: 连续打

    func testInContinuousTypingEachFinishedSentenceGoesByItself() async throws {
        let theirs = Received(), demo = DeviceLinkDemo(computerInbox: theirs), (window, controller, devices) = try await paired(demo)
        defer { window.isHidden = true }
        let plane = controller.developmentSendKey
        // It starts with an empty Buffer: a tap opens the menu, where only this can be chosen.
        XCTAssertTrue(plane.isEnabled); XCTAssertFalse(plane.isSelected); XCTAssertTrue(plane.showsMenuAsPrimaryAction)
        XCTAssertEqual((plane.menu?.children.first as? UIAction)?.attributes, .disabled)
        try await start(controller)
        XCTAssertTrue(plane.isSelected); XCTAssertNil(plane.menu); XCTAssertFalse(plane.showsMenuAsPrimaryAction)
        XCTAssertEqual(plane.image(for: .normal), UIImage(systemName: "paperplane.fill")); XCTAssertFalse(controller.developmentStatus.isEmpty)

        write("今天下午开会", controller)
        XCTAssertTrue(controller.developmentStatus.isEmpty, "The words go with the first key")
        XCTAssertEqual(controller.developmentBufferSource.text, "今天下午开会"); XCTAssertFalse(devices.isSending)
        write("。", controller)
        XCTAssertEqual(controller.developmentBufferSource.text, "", "It leaves at once, so that the next one can be written")
        write("他说：“好", controller)
        var there = try await arrived(theirs, 1)
        XCTAssertEqual(there, ["今天下午开会。"]); XCTAssertEqual(controller.developmentBufferSource.text, "他说：“好")
        try await waitUntil { plane.image(for: .normal) == UIImage(systemName: "checkmark") }
        write("！", controller); there = try await arrived(theirs, 2)
        // The mark that still belongs to it follows, and so does a sentence in another language.
        write("”", controller); there = try await arrived(theirs, 3)
        write("See rimes.app. ", controller); there = try await arrived(theirs, 4)
        XCTAssertEqual(there, ["今天下午开会。", "他说：“好！", "”", "See rimes.app. "])
        try await waitUntil { plane.image(for: .normal) == UIImage(systemName: "paperplane.fill") }
        XCTAssertTrue(plane.isSelected, "Lit for as long as it is on"); XCTAssertTrue(controller.layoutProxy.native.text.isEmpty)
        XCTAssertEqual(devices.lastComputer, devices.computers[0].id)
    }

    func testATapEndsContinuousTypingAndKeepsWhatIsNotFinished() async throws {
        let theirs = Received(), demo = DeviceLinkDemo(computerInbox: theirs), (window, controller, _) = try await paired(demo)
        defer { window.isHidden = true }
        let plane = controller.developmentSendKey
        // What is finished when it starts goes along.
        controller.developmentBuffer("第一句。第二"); try await start(controller)
        XCTAssertEqual(controller.developmentBufferSource.text, "第二")
        plane.sendActions(for: .touchUpInside)
        var there = try await arrived(theirs, 1)
        try await waitUntil { plane.image(for: .normal) == UIImage(systemName: "paperplane") }
        write("句。", controller)
        XCTAssertEqual(controller.developmentBufferSource.text, "第二句。", "From now on it waits for a tap again")
        XCTAssertNotNil(plane.menu); XCTAssertTrue(plane.isSelected)
        plane.sendActions(for: .touchUpInside); there = try await arrived(theirs, 2)
        XCTAssertEqual(there, ["第一句。", "第二句。"]); XCTAssertTrue(controller.layoutProxy.native.text.isEmpty)
    }

    /// The Mac gets every text once and in order, also after a while without a connection.
    func testWhatIsFinishedWhileATextIsUnderWayFollowsAsOne() async throws {
        let theirs = Received(), demo = DeviceLinkDemo(computerInbox: theirs), (window, controller, devices) = try await paired(demo)
        defer { window.isHidden = true }
        try await start(controller)
        await demo.cloud.setOffline(true)
        write("一。", controller); XCTAssertTrue(devices.isSending)
        write("二。", controller); write("三？", controller); write("四", controller)
        XCTAssertEqual(controller.developmentBufferSource.text, "四")
        await demo.cloud.setOffline(false)
        let there = try await arrived(theirs, 2)
        XCTAssertEqual(there, ["一。", "二。三？"]); XCTAssertTrue(controller.developmentSendKey.isSelected)
        XCTAssertTrue(controller.developmentStatus.isEmpty, "Nothing to say: it is still on")
    }

    func testContinuousTypingKeepsToWhatTheServiceTakes() async throws {
        var pace = SendingPace(), texts = 0
        for tick in 0..<600 where pace.next(at: 100 + Double(tick) / 10) == 0 { texts += 1 }
        XCTAssertLessThan(texts * 2, 60, "Each text brings a receipt, and both count")
        XCTAssertGreaterThan(texts, 25)
        var long = SendingPace()
        for _ in 0..<4 { XCTAssertEqual(long.next(at: 7), 0) }
        XCTAssertEqual(long.next(at: 8), 1.5, accuracy: 0.001); XCTAssertEqual(long.next(at: 9.5), 0)
        for _ in 0..<4 { XCTAssertEqual(long.next(at: 500), 0) }
        XCTAssertEqual(long.next(at: 500), 2.5, accuracy: 0.001)

        let theirs = Received(), demo = DeviceLinkDemo(computerInbox: theirs), (window, controller, devices) = try await paired(demo)
        defer { window.isHidden = true }
        try await start(controller)
        for count in 1...4 { write("快。", controller); _ = try await arrived(theirs, count); try await waitUntil { !devices.isSending } }
        write("五。", controller); write("六。", controller)
        XCTAssertFalse(devices.isSending); XCTAssertEqual(controller.developmentBufferSource.text, "")
        let there = try await arrived(theirs, 5)
        XCTAssertEqual(there.last, "五。六。")
    }

    func testClosingTheKeyboardEndsContinuousTypingAndLosesNothingThatIsFinished() async throws {
        let theirs = Received(), demo = DeviceLinkDemo(computerInbox: theirs), (window, controller, devices) = try await paired(demo)
        defer { window.isHidden = true }
        try await start(controller)
        write("第一句。没写完", controller)
        controller.viewWillDisappear(false)
        var there = try await arrived(theirs, 1)
        XCTAssertEqual(there, ["第一句。"])
        controller.viewWillAppear(false); controller.developmentBuffer("")
        XCTAssertFalse(controller.developmentSendKey.isSelected); XCTAssertEqual(controller.developmentBufferSource.text, "")
        write("第二句。", controller)
        XCTAssertEqual(controller.developmentBufferSource.text, "第二句。", "Off until the user starts it again")

        // Closed while one waits for the network and more is finished: all of it is kept, in order.
        controller.developmentBuffer(""); try await start(controller)
        await demo.cloud.setOffline(true)
        write("三。", controller); write("四。", controller); controller.viewWillDisappear(false)
        try await waitUntil { !devices.isSending }
        await demo.cloud.setOffline(false); devices.refresh()
        there = try await arrived(theirs, 3)
        XCTAssertEqual(there, ["第一句。", "三。", "四。"])
    }

    func testAShortInterruptionOrAnotherFieldEndsContinuousTypingInWords() async throws {
        let theirs = Received(), demo = DeviceLinkDemo(computerInbox: theirs), (window, controller, _) = try await paired(demo)
        defer { window.isHidden = true }
        let plane = controller.developmentSendKey
        try await start(controller); write("第一句。", controller)
        controller.developmentHostResigned(); controller.developmentResume()
        XCTAssertFalse(controller.layoutViews.buffer.isHidden); XCTAssertFalse(plane.isSelected)
        XCTAssertEqual(controller.developmentStatus, ContinuousTyping.ended())

        try await start(controller); write("第二句。留着", controller)
        controller.layoutProxy.documentIdentifier = UUID(); controller.textDidChange(nil)
        XCTAssertEqual(controller.developmentStatus, ContinuousTyping.ended()); XCTAssertEqual(controller.developmentBufferSource.text, "留着")
        write("。", controller)
        let there = try await arrived(theirs, 2)
        XCTAssertEqual(there, ["第一句。", "第二句。"]); XCTAssertEqual(controller.developmentBufferSource.text, "留着。")
    }

    func testWhatTheServiceDoesNotTakeComesBackInFrontAndEndsContinuousTyping() async throws {
        let demo = DeviceLinkDemo(), (window, controller, devices) = try await paired(demo)
        defer { window.isHidden = true }
        try await start(controller)
        await demo.cloud.setMember(false)
        write("第一句。", controller); write("第二句。", controller); write("第三", controller)
        try await waitUntil { !devices.isSending && !controller.developmentStatus.isEmpty }
        XCTAssertEqual(controller.developmentBufferSource.text, "第一句。第二句。第三"); XCTAssertEqual(controller.developmentBufferCursor, 10)
        XCTAssertTrue(controller.developmentStatus.hasPrefix(ContinuousTyping.ended())); XCTAssertGreaterThan(controller.developmentStatus.count, ContinuousTyping.ended().count)
        XCTAssertNotEqual(controller.developmentSendKey.image(for: .normal), UIImage(systemName: "paperplane.fill"))
    }

    /// Tried for a while, then it ends: the Mac would no longer type what is that old.
    func testWithoutAConnectionContinuousTypingEndsAndSendsNothingAhead() async throws {
        let theirs = Received(), demo = DeviceLinkDemo(computerInbox: theirs), (window, _, devices) = try await paired(demo)
        defer { window.isHidden = true }
        var time: TimeInterval = 0, back: (unsent: String, words: String)?
        let typing = ContinuousTyping(to: devices.computers[0], through: devices) { time }
        typing.onProblem = { back = ($0, $1) }
        await demo.cloud.setOffline(true)
        typing.add("一。"); typing.add("二。")
        time = 19; try await Task.sleep(nanoseconds: 2_500_000_000)
        XCTAssertTrue(typing.isOn); XCTAssertNil(back)
        time = 21
        try await waitUntil { back != nil }
        XCTAssertFalse(typing.isOn); XCTAssertEqual(back?.unsent, "二。"); XCTAssertEqual(back?.words.hasPrefix(ContinuousTyping.ended()), true)
        typing.add("三。")
        // The one that was tried is kept, and goes out with the next look.
        await demo.cloud.setOffline(false); devices.refresh()
        let there = try await arrived(theirs, 1)
        XCTAssertEqual(there, ["一。"])
    }

    func testReturnSendsTheRestAndNothingTouchesTheAppDuringContinuousTyping() async throws {
        let theirs = Received(), demo = DeviceLinkDemo(computerInbox: theirs), (window, controller, _) = try await paired(demo)
        defer { window.isHidden = true; controller.developmentAutoDelay(0) }
        var time: TimeInterval = 0; controller.defaultClockNow = { time }
        controller.developmentAutoDelay(1, manualTicks: true)
        controller.layoutProxy.native.text = "手机上的字"
        try await start(controller)
        // With an empty Buffer both keys belonged to the app until now.
        controller.developmentEnter(); controller.developmentBackspace(); await controller.developmentWaitForDelivery()
        XCTAssertEqual(controller.layoutProxy.native.text, "手机上的字")
        write("还没写完", controller)
        for _ in 0..<5 { time += 1; controller.developmentAutoTick() }
        controller.developmentEnter()
        var there = try await arrived(theirs, 1)
        XCTAssertEqual(there, ["还没写完"]); XCTAssertEqual(controller.developmentBufferSource.text, "")
        // Delete takes back what is still here, and sends nothing.
        controller.developmentBuffer("放进来的。多的"); controller.developmentBackspace()
        XCTAssertEqual(controller.developmentBufferSource.text, "放进来的。")
        controller.developmentBackspace(); controller.developmentBackspace(); XCTAssertEqual(controller.developmentBufferSource.text, "")
        // What is left at the end does not go into the app by itself either, until the user writes on.
        write("剩下的", controller); controller.developmentSendKey.sendActions(for: .touchUpInside)
        for _ in 0..<5 { time += 1; controller.developmentAutoTick() }
        await controller.developmentWaitForDelivery()
        XCTAssertEqual(controller.layoutProxy.native.text, "手机上的字"); XCTAssertEqual(controller.developmentBufferSource.text, "剩下的")
        there = await theirs.texts.map(\.text); XCTAssertEqual(there, ["还没写完"])
    }

    func testAPluginOrAClosedBufferEndsContinuousTyping() async throws {
        let theirs = Received(), demo = DeviceLinkDemo(computerInbox: theirs), (window, controller, _) = try await paired(demo)
        defer { window.isHidden = true }
        let plane = controller.developmentSendKey
        try await start(controller); write("第一句。雨是", controller)
        try XCTUnwrap(controller.developmentShortcuts.buttons.first { $0.plugin == .ask }).button.sendActions(for: .touchUpInside)
        XCTAssertEqual(controller.developmentSelectedPlugin, .ask); XCTAssertEqual(controller.developmentBufferSource.text, "雨是")
        XCTAssertFalse(plane.isSelected); XCTAssertFalse(plane.isEnabled, "It is offered for one's own words only")
        write("怎么来的？", controller); XCTAssertEqual(controller.developmentBufferSource.text, "雨是怎么来的？")

        controller.developmentBuffer(""); try await start(controller); write("第二句。第三", controller)
        controller.developmentToggleBuffer()
        let there = try await arrived(theirs, 2)
        XCTAssertEqual(there, ["第一句。", "第二句。"])
        controller.developmentToggleBuffer()
        XCTAssertEqual(controller.developmentBufferSource.text, "第三"); XCTAssertNotNil(plane.menu)
    }

    func testContinuousTypingEndsWithItsMac() async throws {
        let demo = DeviceLinkDemo(), (window, controller, devices) = try await paired(demo)
        defer { window.isHidden = true }
        try await start(controller); write("没写完", controller)
        await demo.phone.link.remove(devices.computers[0].id)
        try await waitUntil { !controller.developmentStatus.isEmpty }
        XCTAssertTrue(controller.developmentStatus.hasPrefix(ContinuousTyping.ended())); XCTAssertEqual(controller.developmentBufferSource.text, "没写完")
        XCTAssertTrue(controller.developmentSendKey.isHidden)
        write("。", controller); XCTAssertEqual(controller.developmentBufferSource.text, "没写完。")
    }

    // MARK: Helpers

    /// A keyboard with an empty Buffer, paired with a Mac.
    private func paired(_ demo: DeviceLinkDemo) async throws -> (UIWindow, KeyboardViewController, KeyboardDevices) {
        let devices = KeyboardDevices(inbox: store, defaults: defaults) { _ in demo.phone.link }
        await demo.pair()
        let (window, controller) = host(devices)
        try await waitUntil { devices.computers.count == 1 }
        controller.developmentBuffer(""); window.layoutIfNeeded()
        return (window, controller, devices)
    }
    /// What the plane key's menu has below the computers.
    private func continuousItem(_ plane: UIButton) -> UIMenuElement? { (plane.menu?.children.last as? UIMenu)?.children.first }
    /// Chosen from the menu, where it is again once the last text has gone.
    private func start(_ controller: KeyboardViewController, file: StaticString = #filePath, line: UInt = #line) async throws {
        try await waitUntil({ continuousItem(controller.developmentSendKey) != nil }, file: file, line: line)
        (continuousItem(controller.developmentSendKey) as? UIAction)?.performWithSender(nil, target: nil)
        XCTAssertTrue(controller.developmentSendKey.isSelected, file: file, line: line)
    }
    /// Key by key, as it is typed.
    private func write(_ text: String, _ controller: KeyboardViewController) { for character in text { controller.developmentType(String(character)) } }
    /// What the Mac has, once it is that many, and a moment later: none may come twice.
    private func arrived(_ theirs: Received, _ count: Int, file: StaticString = #filePath, line: UInt = #line) async throws -> [String] {
        for _ in 0..<140 where await theirs.texts.count < count { try await Task.sleep(nanoseconds: 50_000_000) }
        try await Task.sleep(nanoseconds: 100_000_000)
        let texts = await theirs.texts.map(\.text)
        XCTAssertEqual(texts.count, count, "\(texts)", file: file, line: line)
        return texts
    }
    /// The computer's list of what is waiting for its user.
    private actor Received: DeviceTextInbox {
        var texts: [ReceivedDeviceText] = []
        func receive(_ text: ReceivedDeviceText) async -> DeviceInboxAnswer { texts.append(text); return .accepted }
    }

    private func local() -> KeyboardDevices {
        KeyboardDevices(inbox: store, defaults: defaults) { .inMemory(MemoryDeviceCloud(), platform: .ios, name: "iPhone", inbox: $0) }
    }
    private func receive(_ id: String, _ text: String) throws {
        let sender = try XCTUnwrap(DeviceID(text: String(repeating: "a", count: 26)))
        XCTAssertEqual(store.receive(ReceivedDeviceText(id: id, text: text, title: "", device: sender, deviceName: "书房的 Mac", platform: .macos, sentAt: Date()), now: Date()), .accepted)
    }
    private func id(of characters: Int, in devices: KeyboardDevices) throws -> String {
        try XCTUnwrap(devices.items.first { store.preview($0)?.characters == characters }).id
    }
    /// The names of what the settings panel offers.
    private func chips(_ controller: KeyboardViewController) -> [String] { controller.developmentPanel?.chips.map(\.item.id) ?? [] }
    private func waitUntil(_ condition: () -> Bool, file: StaticString = #filePath, line: UInt = #line) async throws {
        for _ in 0..<100 where !condition() { try await Task.sleep(nanoseconds: 50_000_000) }
        XCTAssertTrue(condition(), file: file, line: line)
    }
    private func host(_ devices: KeyboardDevices, signedIn: Bool = true, access: Bool = true, opened: Bool = true) -> (UIWindow, KeyboardViewController) {
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 900))
        let parent = UIViewController(); window.rootViewController = parent; window.makeKeyAndVisible()
        let controller = KeyboardViewController(); controller.layoutNeedsInputModeSwitchKey = false
        controller.loadViewIfNeeded(); controller.developmentResetPreferences(); controller.developmentClipboardHistory(root: root.appendingPathComponent("clipboard"))
        parent.addChild(controller); parent.view.addSubview(controller.view); controller.didMove(toParent: parent)
        NSLayoutConstraint.activate([controller.view.leadingAnchor.constraint(equalTo: parent.view.leadingAnchor), controller.view.trailingAnchor.constraint(equalTo: parent.view.trailingAnchor), controller.view.bottomAnchor.constraint(equalTo: parent.view.bottomAnchor)])
        controller.viewWillAppear(false); controller.developmentChoose(.english); controller.developmentBuffer(nil)
        controller.layoutProxy.onProxyWrite = { [weak controller] in controller?.textDidChange(nil); controller?.selectionDidChange(nil) }
        controller.developmentDeviceAccess = access; controller.developmentDevices(devices, signedIn: signedIn, opened: opened)
        window.layoutIfNeeded(); return (window, controller)
    }
}
