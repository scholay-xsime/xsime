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
        // 信箱 is always in the row; a dot on it says that something new has come in.
        let entries = controller.developmentEntries, mailbox = entries.button(.mailbox)
        XCTAssertFalse(entries.isHidden); XCTAssertFalse(mailbox.showsDot)
        let caps = entries.caps.map { $0.button.convert($0.button.bounds, to: controller.view) }

        let phone = await demo.computer.link.currentState.phones.first?.id
        _ = try await demo.computer.link.send("明天见。\n带伞", title: "", to: try XCTUnwrap(phone))
        try await waitUntil { devices.unread == 1 }
        window.layoutIfNeeded()
        XCTAssertTrue(mailbox.showsDot); XCTAssertEqual(mailbox.accessibilityLabel, L("信箱，1 条新的", "Mailbox, 1 new"))
        XCTAssertEqual(entries.caps.map { $0.button.convert($0.button.bounds, to: controller.view) }, caps, "A text coming in must not move the entries under a finger")

        controller.developmentBuffer("前后"); controller.developmentBufferCursor(1)
        mailbox.sendActions(for: .touchUpInside); window.layoutIfNeeded()
        XCTAssertEqual(controller.developmentSelectedEntry, .mailbox); XCTAssertTrue(mailbox.isSelected)
        XCTAssertEqual(controller.developmentPanel?.ribbon.buttons.map(\.item.id), ["inbox", "computers"])
        XCTAssertEqual(controller.developmentPanel?.ribbon.selected, "inbox")
        let panel = try XCTUnwrap(controller.developmentInboxPanel)
        XCTAssertEqual(store.items().map(\.isNew), [false])
        XCTAssertEqual(controller.developmentBufferSource.text, "前后")
        panel.onSelect?(devices.items[0].id)
        XCTAssertEqual(controller.developmentBufferSource.text, "前明天见。\n带伞后")
        XCTAssertNil(controller.developmentInboxPanel); XCTAssertNil(controller.developmentPanel)
        XCTAssertTrue(controller.layoutProxy.native.text.isEmpty)
        XCTAssertTrue(controller.developmentBufferOn); XCTAssertEqual(controller.developmentSelectedEntry, .keyboard)
        // It stays in the inbox until the user deletes it.
        XCTAssertEqual(store.items().count, 1)
        XCTAssertFalse(mailbox.showsDot)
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
        // With the Buffer on, so that a text taken below waits in it.
        controller.developmentBuffer(""); controller.developmentOpenInbox()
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
        controller.developmentBuffer("草稿"); window.layoutIfNeeded()
        XCTAssertTrue(controller.developmentSendKey.isHidden)
        // 信箱 is in the row all the same. Both of its pages say what signing in is for, and offer nothing.
        let signIn = DeviceLinkText.signInFirst(chinese: L("zh", "en") == "zh")
        controller.developmentEntries.button(.mailbox).sendActions(for: .touchUpInside); window.layoutIfNeeded()
        func label(_ id: String) -> UILabel? { controller.developmentInboxPanel?.subviews.first { $0.accessibilityIdentifier == id } as? UILabel }
        XCTAssertEqual(label("keyboard.inbox.empty")?.text, signIn); XCTAssertEqual(label("keyboard.inbox.empty")?.isHidden, false)
        controller.developmentTurnRibbon("computers"); window.layoutIfNeeded()
        XCTAssertEqual(controller.developmentPanel?.ribbon.selected, "computers")
        XCTAssertTrue(chips(controller).isEmpty)
        controller.developmentClosePanel()
        // What came in before the user signed out can still be read.
        try receive("a", "旧的"); controller.developmentDevices(local(), signedIn: false)
        controller.developmentOpenInbox(); window.layoutIfNeeded()
        let table = try XCTUnwrap(controller.developmentInboxPanel?.subviews.first { $0 is UITableView } as? UITableView)
        XCTAssertEqual(table.numberOfRows(inSection: 0), 1); XCTAssertFalse(table.isHidden)
    }

    func testTheComputersPageSaysWhereToPairUntilThereIsAComputer() async throws {
        let demo = DeviceLinkDemo(), devices = KeyboardDevices(inbox: store, defaults: defaults) { _ in demo.phone.link }
        let (window, controller) = host(devices); defer { window.isHidden = true }
        try await waitUntil { devices.state.isLoaded }
        controller.developmentBuffer("发到电脑"); controller.developmentOpenInbox(); controller.developmentTurnRibbon("computers"); window.layoutIfNeeded()
        XCTAssertEqual(controller.developmentSelectedEntry, .mailbox)
        XCTAssertEqual(controller.developmentPanel?.ribbon.selected, "computers")
        XCTAssertTrue(chips(controller).isEmpty)
        var labels: [String] = []
        func collect(_ view: UIView) { if let label = view as? UILabel, let text = label.text { labels.append(text) }; view.subviews.forEach(collect) }
        collect(try XCTUnwrap(controller.developmentPanel))
        XCTAssertTrue(labels.contains { $0.contains(L("我的 → 我的设备", "Me → My devices")) }, "\(labels)")
    }

    func testTheComputersPageSendsWhatThePlaneKeyWould() async throws {
        let theirs = Received(), demo = DeviceLinkDemo(computerInbox: theirs)
        let devices = KeyboardDevices(inbox: store, defaults: defaults) { _ in demo.phone.link }
        await demo.pair()
        let (window, controller) = host(devices); defer { window.isHidden = true }
        try await waitUntil { devices.computers.count == 1 }
        controller.developmentBuffer("发到电脑。"); window.layoutIfNeeded()
        controller.developmentEntries.button(.mailbox).sendActions(for: .touchUpInside)
        controller.developmentTurnRibbon("computers"); window.layoutIfNeeded()
        // One row for each computer, by name, with its two actions.
        let computers = try XCTUnwrap(controller.developmentComputersPanel)
        XCTAssertEqual(computers.rows.map(\.computer.name), ["书房的 Mac"])
        let cell = try XCTUnwrap(computers.developmentCell(devices.computers[0].id))
        XCTAssertEqual(cell.send.title(for: .normal), L("发送", "Send")); XCTAssertEqual(cell.fetch.title(for: .normal), L("取剪贴板", "Fetch clipboard"))
        cell.send.sendActions(for: .touchUpInside)
        try await waitUntil { controller.developmentBufferSource.text.isEmpty }
        for _ in 0..<100 where await theirs.texts.isEmpty { try await Task.sleep(nanoseconds: 50_000_000) }
        let texts = await theirs.texts
        XCTAssertEqual(texts.map(\.text), ["发到电脑。"])
        XCTAssertTrue(controller.layoutProxy.native.text.isEmpty, "It goes to the computer, not into the app")
        // Sending puts the panel away; the Buffer stays for the next sentence.
        XCTAssertNil(controller.developmentPanel); XCTAssertTrue(controller.developmentBufferOn)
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
        XCTAssertFalse(plane.isHidden); XCTAssertFalse(plane.isEnabled, "There is nothing to send yet")
        controller.developmentBuffer("第一句。第二句。"); window.layoutIfNeeded()
        XCTAssertTrue(plane.isEnabled); XCTAssertTrue(insert.isHidden)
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
        XCTAssertEqual(plane.menu?.children.map(\.title), devices.computers.map(\.name))
        plane.sendActions(for: .touchUpInside)
        XCTAssertFalse(devices.isSending)
        let sent = await withCheckedContinuation { done in
            devices.send("一段文字", title: "", to: second) { done.resume(returning: ($0, $1)) }
            XCTAssertTrue(devices.isSending, "From the call on, not only once its task runs")
        }
        XCTAssertEqual(sent.0, .sent, sent.1); XCTAssertFalse(devices.isSending)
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

    // MARK: Helpers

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
