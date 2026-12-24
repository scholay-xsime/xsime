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
        XCTAssertFalse(chips(controller).contains { $0.hasPrefix("computer") })
        // Once there is Full Access, what was shown without it no longer counts as new in the app.
        later.reload()
        XCTAssertEqual(later.markSeen(isAllowed: true).count, 1)
        XCTAssertEqual(store.items().map(\.isNew), [false, false])
    }

    func testNothingIsOfferedToSomebodyWhoIsNotSignedIn() throws {
        let (window, controller) = host(local(), signedIn: false); defer { window.isHidden = true }
        controller.developmentBuffer("草稿"); controller.developmentOpenSettings(); window.layoutIfNeeded()
        XCTAssertFalse(chips(controller).contains { $0 == "inbox" || $0.hasPrefix("computer") })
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
        try await waitUntil { devices.computers.count == 1 }
        controller.developmentBuffer("第一句。第二句。"); controller.developmentOpenSettings(); window.layoutIfNeeded()
        XCTAssertTrue(chips(controller).contains("computer0"))
        // Twice in a row is once.
        controller.developmentSendToComputer(devices.computers[0]); controller.developmentSendToComputer(devices.computers[0])
        XCTAssertNil(controller.developmentPanel)
        try await waitUntil { controller.developmentBufferSource.text.isEmpty }
        for _ in 0..<100 where await theirs.texts.isEmpty { try await Task.sleep(nanoseconds: 50_000_000) }
        try await Task.sleep(nanoseconds: 200_000_000)
        let texts = await theirs.texts
        XCTAssertEqual(texts.map(\.text), ["第一句。第二句。"]); XCTAssertEqual(texts.map(\.title), [""])
        XCTAssertTrue(controller.layoutProxy.native.text.isEmpty, "It goes to the computer, not into the app")
        XCTAssertEqual(devices.lastComputer, devices.computers[0].id)
    }

    func testAnAnswerIsSentWithItsLabelAndWhatWasAskedIsNot() async throws {
        let theirs = Received(), demo = DeviceLinkDemo(computerInbox: theirs)
        let devices = KeyboardDevices(inbox: store, defaults: defaults) { _ in demo.phone.link }
        await demo.pair()
        let (window, controller) = host(devices); defer { window.isHidden = true }
        try await waitUntil { devices.computers.count == 1 }
        controller.developmentPlugin(.ask, source: "雨是怎么来的", output: "云里的水滴变重后落下来。")
        controller.developmentSendToComputer(devices.computers[0])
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
        // The next look finds out, and the menu says why instead of offering it.
        devices.refresh()
        try await waitUntil { !devices.state.canSend }
        controller.developmentOpenSettings(); window.layoutIfNeeded()
        XCTAssertFalse(chips(controller).contains("computer0"))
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
        devices.open(isAllowed: true)
        try await waitUntil { devices.computers.count == 2 }
        XCTAssertNil(devices.lastComputer)
        let second = devices.computers[1]
        let sent = await withCheckedContinuation { done in
            devices.send("一段文字", title: "", to: second) { done.resume(returning: ($0, $1)) }
            XCTAssertTrue(devices.isSending, "From the call on, not only once its task runs")
        }
        XCTAssertTrue(sent.0, sent.1); XCTAssertFalse(devices.isSending)
        XCTAssertEqual(devices.computers.first, second)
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
    private func host(_ devices: KeyboardDevices, signedIn: Bool = true, access: Bool = true) -> (UIWindow, KeyboardViewController) {
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 900))
        let parent = UIViewController(); window.rootViewController = parent; window.makeKeyAndVisible()
        let controller = KeyboardViewController(); controller.layoutNeedsInputModeSwitchKey = false
        controller.loadViewIfNeeded(); controller.developmentResetPreferences(); controller.developmentClipboardHistory(root: root.appendingPathComponent("clipboard"))
        parent.addChild(controller); parent.view.addSubview(controller.view); controller.didMove(toParent: parent)
        NSLayoutConstraint.activate([controller.view.leadingAnchor.constraint(equalTo: parent.view.leadingAnchor), controller.view.trailingAnchor.constraint(equalTo: parent.view.trailingAnchor), controller.view.bottomAnchor.constraint(equalTo: parent.view.bottomAnchor)])
        controller.viewWillAppear(false); controller.developmentChoose(.english); controller.developmentBuffer(nil)
        controller.layoutProxy.onProxyWrite = { [weak controller] in controller?.textDidChange(nil); controller?.selectionDidChange(nil) }
        controller.developmentDeviceAccess = access; controller.developmentDevices(devices, signedIn: signedIn)
        window.layoutIfNeeded(); return (window, controller)
    }
}
