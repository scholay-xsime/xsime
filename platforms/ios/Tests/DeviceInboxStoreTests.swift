import RimesCore
import XCTest
@testable import RIMES

final class DeviceInboxStoreTests: XCTestCase {
    private var root: URL!
    private let start = Date(timeIntervalSince1970: 1_798_000_000)

    override func setUp() { root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true) }
    override func tearDown() { try? FileManager.default.removeItem(at: root) }

    private func received(_ text: String, id: String = UUID().uuidString, title: String = "", from name: String = "书房的 Mac") throws -> ReceivedDeviceText {
        // Sixteen zero bytes, as a device number is written.
        let device = try XCTUnwrap(DeviceID(text: String(repeating: "a", count: 26)))
        return ReceivedDeviceText(id: id, text: text, title: title, device: device, deviceName: name, platform: .macos, sentAt: start)
    }

    func testATextIsKeptAsItCameAndListedNewestFirst() throws {
        let store = DeviceInboxStore(root: root), text = " \n第一行\n中😀e\u{301}\r\n{\"a\":1}\n "
        XCTAssertTrue(store.items().isEmpty)
        XCTAssertEqual(store.receive(try received(text, title: "AI 生成"), now: start), .accepted)
        XCTAssertEqual(store.receive(try received("second"), now: start.addingTimeInterval(1)), .accepted)

        // Another process reads the same files.
        let items = DeviceInboxStore(root: root).items()
        XCTAssertEqual(items.map { store.text($0) }, ["second", text])
        XCTAssertEqual(items.map(\.receivedAt), [start.addingTimeInterval(1), start])
        XCTAssertEqual(items.map(\.bytes), ["second".utf8.count, text.utf8.count])
        XCTAssertTrue(items.allSatisfy(\.isNew))
        let preview = try XCTUnwrap(store.preview(items[1]))
        XCTAssertEqual(preview, .init(title: "AI 生成", deviceName: "书房的 Mac", platform: .macos, sentAt: start, characters: text.count,
                                      excerpt: "第一行 中😀e\u{301} {\"a\":1}"))
    }

    func testTheSameMessageIsKeptOnceEvenAfterItWasSeen() throws {
        let store = DeviceInboxStore(root: root), message = "a+/b=/../c"
        XCTAssertEqual(store.receive(try received("once", id: message), now: start), .accepted)
        XCTAssertEqual(store.receive(try received("once", id: message), now: start.addingTimeInterval(5)), .accepted)
        store.markSeen(store.items())
        XCTAssertEqual(store.receive(try received("once", id: message), now: start.addingTimeInterval(9)), .accepted)
        XCTAssertEqual(store.items().map(\.receivedAt), [start])
        XCTAssertEqual(store.items().map(\.isNew), [false])
    }

    /// The app and the keyboard fetch at the same moment, and both are handed the same text.
    func testTwoThatAreHandedTheSameTextAtOnceKeepOne() throws {
        let stores = [DeviceInboxStore(root: root), DeviceInboxStore(root: root)]
        for round in 0..<40 {
            let text = try received("text \(round)"), now = start.addingTimeInterval(Double(round))
            DispatchQueue.concurrentPerform(iterations: 4) { index in
                XCTAssertEqual(stores[index % 2].receive(text, now: now.addingTimeInterval(Double(index) / 1_000)), .accepted)
            }
            XCTAssertEqual(stores[0].items().count, round + 1)
        }
        XCTAssertEqual(Set(stores[0].items().map(\.id)).count, 40)
    }

    func testSeenAndDeletedAcrossTwoProcesses() throws {
        let app = DeviceInboxStore(root: root), keyboard = DeviceInboxStore(root: root)
        for (index, text) in ["one", "two", "three"].enumerated() {
            XCTAssertEqual(app.receive(try received(text), now: start.addingTimeInterval(Double(index))), .accepted)
        }
        let listed = app.items()
        keyboard.markSeen([listed[0]])
        // What the app listed before still leads to the text, and can still be deleted.
        XCTAssertEqual(app.text(listed[0]), "three")
        XCTAssertEqual(app.items().map(\.isNew), [false, true, true])
        app.remove([listed[0], listed[2]])
        XCTAssertEqual(keyboard.items().map { keyboard.text($0) }, ["two"])
        XCTAssertNil(keyboard.text(listed[0]))
        keyboard.markSeen(listed)
        XCTAssertEqual(app.items().map(\.isNew), [false])
    }

    func testAChangeMadeByTheOtherProcessIsHeard() {
        DeviceInboxSignal.listen
        let heard = expectation(forNotification: .deviceInboxChanged, object: nil)
        DeviceInboxSignal.send()
        wait(for: [heard], timeout: 5)
    }

    func testAFullInboxTurnsTextsAwayUntilThereIsRoom() throws {
        let few = DeviceInboxStore(root: root, maximumItems: 2)
        XCTAssertEqual(few.receive(try received("one"), now: start), .accepted)
        XCTAssertEqual(few.receive(try received("two", id: "two"), now: start), .accepted)
        XCTAssertTrue(few.isFull(few.items()))
        XCTAssertEqual(few.receive(try received("three"), now: start), .later)
        // One it has already is not turned away.
        XCTAssertEqual(few.receive(try received("two", id: "two"), now: start), .accepted)
        XCTAssertEqual(few.items().count, 2)
        few.remove([few.items()[0]])
        XCTAssertFalse(few.isFull(few.items()))
        XCTAssertEqual(few.receive(try received("three"), now: start), .accepted)

        // Room is kept for the longest text there can be, so full means full for every text.
        let small = DeviceInboxStore(root: root.appendingPathComponent("small"), maximumBytes: DeviceInboxStore.maximumTextBytes + 10)
        XCTAssertEqual(small.receive(try received(String(repeating: "x", count: 11)), now: start), .accepted)
        XCTAssertEqual(small.receive(try received("y"), now: start), .later)
        XCTAssertEqual(small.receive(try received(String(repeating: "字", count: 22_000)), now: start), .tooLarge)
    }

    func testAListReadsOnlyTheStartOfALongText() throws {
        let store = DeviceInboxStore(root: root)
        // Quotes and slashes take twice their length in the first line.
        let text = String(repeating: "\"\\/", count: 6_600), title = String(repeating: "\"", count: 500)
        XCTAssertEqual(store.receive(try received(text, title: title, from: String(repeating: "\\", count: 128)), now: start), .accepted)
        let item = try XCTUnwrap(store.items().first), preview = try XCTUnwrap(store.preview(item))
        XCTAssertEqual(preview.characters, text.count)
        XCTAssertLessThanOrEqual(preview.excerpt.utf8.count, 400 + "…".utf8.count)
        XCTAssertTrue(preview.excerpt.hasSuffix("…"))
        XCTAssertLessThanOrEqual(preview.title.utf8.count, 200 + "…".utf8.count)
        XCTAssertEqual(store.text(item), text)
    }

    func testNamesCannotRearrangeTheList() throws {
        let store = DeviceInboxStore(root: root)
        XCTAssertEqual(store.receive(try received("a\u{202E}b\u{0}c\u{2066}d", title: "\u{202E}\n", from: "Mac\u{200F}"), now: start), .accepted)
        let preview = try XCTUnwrap(store.items().first.flatMap(store.preview))
        XCTAssertEqual([preview.title, preview.deviceName, preview.excerpt], ["", "Mac", "abcd"])
        XCTAssertEqual(store.items().first.flatMap(store.text), "a\u{202E}b\u{0}c\u{2066}d")
    }

    func testFilesArePrivateLeftOutOfBackupsAndNothingElseIsTouched() throws {
        let store = DeviceInboxStore(root: root)
        XCTAssertEqual(store.receive(try received("local"), now: start), .accepted)
        XCTAssertEqual(try root.resourceValues(forKeys: [.isExcludedFromBackupKey]).isExcludedFromBackup, true)
        XCTAssertEqual(try FileManager.default.attributesOfItem(atPath: root.path)[.posixPermissions] as? Int, 0o700)
        let strangers = ["notes.txt", "1798000000000-short-5.new", "1798000000000-\(String(repeating: "a", count: 32))-99999999.new"]
        for name in strangers { try Data("untouched".utf8).write(to: root.appendingPathComponent(name)) }
        XCTAssertEqual(store.items().count, 1)
        store.remove(store.items())
        XCTAssertEqual(try FileManager.default.contentsOfDirectory(atPath: root.path).sorted(), strangers.sorted())

        // A folder that leads elsewhere is neither read nor written.
        let link = root.appendingPathComponent("link"), outside = root.appendingPathComponent("outside", isDirectory: true)
        XCTAssertEqual(DeviceInboxStore(root: outside).receive(try received("theirs"), now: start), .accepted)
        try FileManager.default.createSymbolicLink(at: link, withDestinationURL: outside)
        XCTAssertTrue(DeviceInboxStore(root: link).items().isEmpty)
        XCTAssertEqual(DeviceInboxStore(root: link).receive(try received("mine"), now: start), .later)
        XCTAssertEqual(DeviceInboxStore(root: outside).items().count, 1)
    }

    func testADamagedFileShowsNothingAndCanBeDeleted() throws {
        let store = DeviceInboxStore(root: root)
        XCTAssertEqual(store.receive(try received("whole"), now: start), .accepted)
        let item = try XCTUnwrap(store.items().first)
        let name = try XCTUnwrap(FileManager.default.contentsOfDirectory(atPath: root.path).first)
        try Data("not a head".utf8).write(to: root.appendingPathComponent(name))
        XCTAssertNil(store.preview(item))
        XCTAssertNil(store.text(item))
        store.remove([item])
        XCTAssertTrue(store.items().isEmpty)
    }

    /// The whole way, with only the service in between made up: a computer sends, the phone's
    /// inbox takes it in, and one that is full leaves the text at the service until there is room.
    @MainActor func testTextsFromAPairedComputerArriveHere() async throws {
        let store = DeviceInboxStore(root: root, maximumItems: 1), demo = DeviceLinkDemo(phoneInbox: store)
        await demo.pair()
        let paired = await demo.computer.link.currentState.phones.first?.id
        let phone = try XCTUnwrap(paired)
        _ = try await demo.computer.link.send("第一条", title: "", to: phone)
        try await waitUntil { store.items().count == 1 }
        XCTAssertEqual(store.items().first.flatMap(store.preview)?.deviceName, "书房的 Mac")
        _ = try await demo.computer.link.send("第二条", title: "", to: phone)
        try await Task.sleep(nanoseconds: 300_000_000)
        XCTAssertEqual(store.items().compactMap { store.text($0) }, ["第一条"])
        store.remove(store.items())
        await demo.phone.link.inboxHasRoom()
        XCTAssertEqual(store.items().compactMap { store.text($0) }, ["第二条"])
    }

    /// The app is left and opened again before the main thread got round to either. If what closes
    /// the connection came after what opens the next one, texts would stay away from an open app.
    @MainActor func testComingBackToTheAppAtOnceKeepsTheConnection() async throws {
        let store = DeviceInboxStore(root: root), demo = DeviceLinkDemo(phoneInbox: store)
        await demo.pair()
        demo.phone.rest()
        demo.phone.come()
        try await Task.sleep(nanoseconds: 300_000_000)
        let paired = await demo.computer.link.currentState.phones.first?.id
        _ = try await demo.computer.link.send("还连着", title: "", to: try XCTUnwrap(paired))
        try await waitUntil { store.items().count == 1 }
    }

    private func waitUntil(_ condition: () -> Bool) async throws {
        for _ in 0..<100 where !condition() { try await Task.sleep(nanoseconds: 50_000_000) }
        XCTAssertTrue(condition())
    }
}
