import XCTest
@testable import RIMES

/// 胶囊 › 笔记 on disk: one file a note, in a folder made for the test.
final class CapsuleNoteStoreTests: XCTestCase {
    private var root: URL!
    private var store: CapsuleNoteStore { CapsuleNoteStore(root: root) }

    override func setUp() {
        super.setUp()
        root = FileManager.default.temporaryDirectory.appendingPathComponent("notes-\(UUID().uuidString)", isDirectory: true)
    }
    override func tearDown() { try? FileManager.default.removeItem(at: root); super.tearDown() }

    private func files() -> [String] { ((try? FileManager.default.contentsOfDirectory(atPath: root.path)) ?? []).sorted() }

    func testANoteComesBackAsItWasWritten() throws {
        XCTAssertEqual(store.items(), [], "No folder yet is no notes, not an error")
        let text = " 上海市徐汇区示例路 100 号\n3 楼 😀\n\n末行 "
        let note = try store.add(text, title: "  地址\n第二行  ", now: Date(timeIntervalSince1970: 1_000))
        XCTAssertEqual(note.title, "地址", "A title is one line")
        // Another process opens the same folder.
        let read = try XCTUnwrap(CapsuleNoteStore(root: root).note(note.id))
        XCTAssertEqual(read.text, text, "The text is kept to the byte"); XCTAssertEqual(read.title, "地址")
        XCTAssertEqual(read.created, Date(timeIntervalSince1970: 1_000)); XCTAssertEqual(read.updated, read.created)
        let item = try XCTUnwrap(store.items().first)
        XCTAssertEqual(item.id, note.id); XCTAssertEqual(item.heading, "地址"); XCTAssertEqual(item.preview, "上海市徐汇区示例路 100 号 3 楼 😀 末行")
        // Without a title the first line heads the row, and the rest follows on one line.
        let plain = try store.add("好的，收到。\n稍后回复\n谢谢", now: Date(timeIntervalSince1970: 2_000))
        let listed = store.items()
        XCTAssertEqual(listed.map(\.id), [plain.id, note.id], "The last changed first")
        XCTAssertEqual(listed[0].heading, "好的，收到。"); XCTAssertEqual(listed[0].preview, "稍后回复 谢谢")
        // One file a note, readable by this user only, and nothing else in the folder.
        XCTAssertEqual(files(), [note.id, plain.id].map { $0.uuidString.lowercased() + ".note" }.sorted())
        let mode = try XCTUnwrap(FileManager.default.attributesOfItem(atPath: root.appendingPathComponent(files()[0]).path)[.posixPermissions] as? NSNumber)
        XCTAssertEqual(mode.intValue & 0o777, 0o600)
        // Changing it keeps when it was made, and moves it to the top.
        let changed = try store.update(note.id, text: "新地址", title: "", now: Date(timeIntervalSince1970: 3_000))
        XCTAssertEqual(changed.created, note.created); XCTAssertEqual(changed.updated, Date(timeIntervalSince1970: 3_000))
        XCTAssertEqual(store.items().map(\.id), [note.id, plain.id]); XCTAssertEqual(store.items()[0].heading, "新地址")
        XCTAssertEqual(store.note(note.id)?.text, "新地址"); XCTAssertEqual(files().count, 2, "No copy is left beside it")
        try store.remove(note.id)
        XCTAssertNil(store.note(note.id)); XCTAssertEqual(store.items().map(\.id), [plain.id])
        // Deleting what is gone is not an error; changing it is refused, and does not bring it back.
        XCTAssertNoThrow(try store.remove(note.id))
        XCTAssertThrowsError(try store.update(note.id, text: "回来", title: "")) { XCTAssertEqual($0 as? CapsuleNoteStore.Failure, .missing) }
        XCTAssertEqual(files().count, 1)
    }

    func testTheCapsOnSizeAndNumber() throws {
        for empty in ["", " \n\t"] { XCTAssertThrowsError(try store.add(empty)) { XCTAssertEqual($0 as? CapsuleNoteStore.Failure, .invalidText) } }
        let most = String(repeating: "字", count: CapsuleNoteStore.maximumTextBytes / 3)
        XCTAssertLessThanOrEqual(most.utf8.count, CapsuleNoteStore.maximumTextBytes)
        let longest = try store.add(most, title: String(repeating: "题", count: 500))
        XCTAssertEqual(store.note(longest.id)?.text, most)
        XCTAssertLessThanOrEqual(try XCTUnwrap(store.note(longest.id)).title.utf8.count, CapsuleNoteStore.maximumTitleBytes)
        XCTAssertThrowsError(try store.add(most + "多一个字")) { XCTAssertEqual($0 as? CapsuleNoteStore.Failure, .invalidText) }
        XCTAssertThrowsError(try store.update(longest.id, text: most + "多一个字", title: "")) { XCTAssertEqual($0 as? CapsuleNoteStore.Failure, .invalidText) }
        XCTAssertEqual(store.note(longest.id)?.text, most, "A refused change leaves the note as it was")
        // A long text shows only its beginning in a list, cut between characters.
        let item = try XCTUnwrap(store.items().first)
        XCTAssertLessThanOrEqual(item.excerpt.utf8.count, 240); XCTAssertTrue(most.hasPrefix(item.excerpt)); XCTAssertFalse(item.excerpt.isEmpty)
        for index in 1..<CapsuleNoteStore.maximumNotes { try store.add("第 \(index) 条", now: Date(timeIntervalSince1970: Double(index))) }
        XCTAssertEqual(store.items().count, CapsuleNoteStore.maximumNotes)
        XCTAssertThrowsError(try store.add("放不下")) { XCTAssertEqual($0 as? CapsuleNoteStore.Failure, .full) }
        XCTAssertEqual(files().count, CapsuleNoteStore.maximumNotes)
        // A full store still takes changes and deletions; then there is room for one again.
        XCTAssertNoThrow(try store.update(longest.id, text: "短了", title: ""))
        try store.remove(longest.id)
        XCTAssertNoThrow(try store.add("放得下了"))
    }

    func testADamagedOrForeignFileIsLeftAloneAndTheOthersStillShow() throws {
        let good = try store.add("好的一条", now: Date(timeIntervalSince1970: 1_000))
        let broken = try store.add("会坏的一条", now: Date(timeIntervalSince1970: 2_000))
        let file = root.appendingPathComponent(broken.id.uuidString.lowercased() + ".note")
        for damage in [Data(), Data("not json\n正文".utf8), Data("{\"version\":1".utf8), Data([0xFF, 0xFE, 0x0A, 0xFF]),
                       Data("{\"version\":2,\"id\":\"\(broken.id.uuidString)\",\"title\":\"\",\"excerpt\":\"\",\"created\":0,\"updated\":0}\n新版本".utf8)] {
            try damage.write(to: file)
            XCTAssertEqual(store.items().map(\.id), [good.id]); XCTAssertNil(store.note(broken.id))
            XCTAssertEqual(try Data(contentsOf: file), damage, "What cannot be read is not deleted or repaired")
        }
        // A head that names another note is not that note.
        try FileManager.default.removeItem(at: file)
        try FileManager.default.copyItem(at: root.appendingPathComponent(good.id.uuidString.lowercased() + ".note"), to: file)
        XCTAssertEqual(store.items().map(\.id), [good.id]); XCTAssertNil(store.note(broken.id))
        // Files that are not notes, and a folder, are passed over.
        try Data("x".utf8).write(to: root.appendingPathComponent("readme.txt"))
        try Data("x".utf8).write(to: root.appendingPathComponent("not-a-uuid.note"))
        try FileManager.default.createDirectory(at: root.appendingPathComponent(UUID().uuidString.lowercased() + ".note"), withIntermediateDirectories: false)
        XCTAssertEqual(store.items().map(\.id), [good.id])
        // The damaged one can still be deleted, and new ones written.
        try store.remove(broken.id)
        XCTAssertNoThrow(try store.add("又一条"))
        // A folder that is a link to somewhere else is not used at all.
        let elsewhere = FileManager.default.temporaryDirectory.appendingPathComponent("elsewhere-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: elsewhere, withIntermediateDirectories: true); defer { try? FileManager.default.removeItem(at: elsewhere) }
        let link = FileManager.default.temporaryDirectory.appendingPathComponent("link-\(UUID().uuidString)"); defer { try? FileManager.default.removeItem(at: link) }
        try FileManager.default.createSymbolicLink(at: link, withDestinationURL: elsewhere)
        let linked = CapsuleNoteStore(root: link)
        XCTAssertThrowsError(try linked.add("不该写到别处")) { XCTAssertEqual($0 as? CapsuleNoteStore.Failure, .unsafeStorage) }
        XCTAssertEqual(linked.items(), []); XCTAssertEqual(try FileManager.default.contentsOfDirectory(atPath: elsewhere.path), [])
    }

    func testTheAppAndTheKeyboardWritingAtOnceLoseNothingAndNeverLeaveAHalfWrittenNote() throws {
        let shared = try store.add("起点", now: Date(timeIntervalSince1970: 1))
        let root = try XCTUnwrap(self.root)
        let texts = ["甲", "乙"].map { String(repeating: $0, count: 4_000) }
        let failures = Failures()
        // Two writers, as two processes would be: each its own store on the same folder. Both add notes of
        // their own and both rewrite the one they share, while a reader lists and reads all the time.
        DispatchQueue.concurrentPerform(iterations: 3) { worker in
            let store = CapsuleNoteStore(root: root)
            if worker == 2 {
                for _ in 0..<300 {
                    for item in store.items() { if store.note(item.id) == nil, item.id == shared.id { failures.add("the shared note could not be read") } }
                    if let text = store.note(shared.id)?.text, text != "起点", !texts.contains(text) { failures.add("a half-written note was read") }
                }
                return
            }
            for index in 0..<40 {
                do {
                    try store.add("\(worker)-\(index)")
                    try store.update(shared.id, text: texts[worker], title: "")
                } catch { failures.add("\(error)") }
            }
        }
        XCTAssertEqual(failures.all, [])
        let items = store.items()
        XCTAssertEqual(items.count, 81); XCTAssertEqual(Set(items.map(\.id)).count, 81)
        for worker in 0..<2 { for index in 0..<40 { XCTAssertTrue(items.contains { $0.excerpt == "\(worker)-\(index)" }, "\(worker)-\(index)") } }
        XCTAssertTrue(texts.contains(try XCTUnwrap(store.note(shared.id)).text), "The later of two changes stays, whole")
        XCTAssertEqual(files().filter { !$0.hasSuffix(".note") }, [], "No temporary file is left behind")
    }
}

private final class Failures: @unchecked Sendable {
    private let lock = NSLock()
    private var messages: [String] = []
    func add(_ message: String) { lock.lock(); messages.append(message); lock.unlock() }
    var all: [String] { lock.lock(); defer { lock.unlock() }; return messages }
}
