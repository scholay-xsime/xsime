import Foundation

extension Notification.Name {
    /// The notes changed, by this process or the other.
    static let capsuleNotesChanged = Notification.Name("XSIMECapsuleNotesChanged")
}

/// The app and the keyboard are on the screen together in the app's own text fields. This tells the
/// other one that the notes changed. It carries nothing: the other looks for itself.
enum CapsuleNoteSignal {
    private static let name = "org.scholay.rimes.ios.capsule-notes" as CFString

    static let listen: Void = CFNotificationCenterAddObserver(CFNotificationCenterGetDarwinNotifyCenter(), nil, { _, _, _, _, _ in
        NotificationCenter.default.post(name: .capsuleNotesChanged, object: nil)
    }, name, nil, .deliverImmediately)

    static func send() {
        CFNotificationCenterPostNotification(CFNotificationCenterGetDarwinNotifyCenter(), CFNotificationName(name), nil, nil, true)
    }
}

/// 胶囊 › 笔记: texts the user keeps to use again (an address, a stock reply). They stay on this phone,
/// in the folder the app and the keyboard share; nothing here is sent anywhere.
///
/// Each note is one file, named by its id: a first line that holds what a list shows, then the text
/// as it is. There is no index, so the app and the keyboard never write the same bytes for different
/// notes: adding, changing and deleting each replace or remove one file, whole. No lock is taken, so
/// nothing is held when the system suspends the keyboard. Two edits of one note at once: the later
/// one stays. A file that cannot be read is left alone and not listed.
struct CapsuleNoteStore: Sendable {
    struct Note: Identifiable, Equatable, Sendable {
        let id: UUID
        var title: String
        var text: String
        let created: Date
        var updated: Date
    }

    /// One note as a list shows it, without the whole text.
    struct Item: Identifiable, Equatable, Sendable {
        let id: UUID
        let title: String
        /// The beginning of the text.
        let excerpt: String
        let created: Date, updated: Date
        /// The title, or without one the text's first line.
        var heading: String { title.isEmpty ? Self.firstLine(excerpt) : title }
        /// One line of what follows the heading.
        var preview: String {
            let rest = title.isEmpty ? String(excerpt.dropFirst(Self.firstLine(excerpt).count)) : excerpt
            return rest.split(whereSeparator: \.isNewline).map { $0.trimmingCharacters(in: .whitespaces) }.filter { !$0.isEmpty }.joined(separator: " ")
        }
        private static func firstLine(_ text: String) -> String { String(text.prefix { !$0.isNewline }) }
    }

    enum Failure: Error, Equatable { case invalidText, full, missing, unsafeStorage }

    /// As many notes as a list on a phone stays usable with; each as long as the Buffer can hold.
    static let maximumNotes = 200, maximumTextBytes = 16 * 1024, maximumTitleBytes = 200
    private static let maximumHeadBytes = 2_048, maximumExcerptBytes = 240
    private static let fileExtension = "note", newline = UInt8(ascii: "\n")

    private struct Head: Codable {
        var version = 1
        var id: UUID
        var title: String
        var excerpt: String
        var created: Date, updated: Date
    }

    private let root: URL

    /// Without a `root`, the folder the app and the keyboard share.
    init(root: URL? = nil) {
        self.root = root ?? (FileManager.default.containerURL(forSecurityApplicationGroupIdentifier: ConfigurationStore.groupID)
            ?? FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0])
            .appendingPathComponent("capsule-notes-v1", isDirectory: true)
    }

    // MARK: Looking

    /// Every note, the last changed first. Reads the first line of each file only.
    func items() -> [Item] {
        guard safe(root), let names = try? FileManager.default.contentsOfDirectory(atPath: root.path) else { return [] }
        let items = names.compactMap { name -> Item? in
            guard let id = Self.id(name), let head = head(id) else { return nil }
            return Item(id: head.id, title: head.title, excerpt: head.excerpt, created: head.created, updated: head.updated)
        }
        return Array(items.sorted { ($0.updated, $0.id.uuidString) > ($1.updated, $1.id.uuidString) }.prefix(Self.maximumNotes))
    }

    func note(_ id: UUID) -> Note? {
        guard let data = read(id, upTo: Self.maximumHeadBytes + Self.maximumTextBytes + 1), let end = data.firstIndex(of: Self.newline),
              let head = try? Self.decoder.decode(Head.self, from: data[..<end]), head.version == 1, head.id == id,
              let text = String(data: data[data.index(after: end)...], encoding: .utf8), Self.valid(text) else { return nil }
        return Note(id: id, title: head.title, text: text, created: head.created, updated: head.updated)
    }

    // MARK: Changing

    /// Keeps a text as a new note.
    @discardableResult func add(_ text: String, title: String = "", now: Date = Date()) throws -> Note {
        guard Self.valid(text) else { throw Failure.invalidText }
        guard items().count < Self.maximumNotes else { throw Failure.full }
        let note = Note(id: UUID(), title: Self.line(title, bytes: Self.maximumTitleBytes), text: text, created: now, updated: now)
        try write(note); return note
    }

    /// Replaces a note's text and title. A note deleted meanwhile is not brought back.
    @discardableResult func update(_ id: UUID, text: String, title: String, now: Date = Date()) throws -> Note {
        guard Self.valid(text) else { throw Failure.invalidText }
        guard var note = note(id) else { throw Failure.missing }
        note.text = text; note.title = Self.line(title, bytes: Self.maximumTitleBytes); note.updated = max(now, note.updated)
        try write(note); return note
    }

    func remove(_ id: UUID) throws {
        guard safe(root), safe(file(id)) else { throw Failure.unsafeStorage }
        do { try FileManager.default.removeItem(at: file(id)) }
        catch let error as CocoaError where error.code == .fileNoSuchFile { return }
        CapsuleNoteSignal.send()
    }

    // MARK: Files

    static func valid(_ text: String) -> Bool {
        !text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty && text.utf8.count <= maximumTextBytes
    }

    private func file(_ id: UUID) -> URL { root.appendingPathComponent(id.uuidString.lowercased()).appendingPathExtension(Self.fileExtension) }

    private static func id(_ name: String) -> UUID? {
        guard name.hasSuffix("." + fileExtension) else { return nil }
        return UUID(uuidString: String(name.dropLast(fileExtension.count + 1)))
    }

    private func safe(_ url: URL) -> Bool { (try? url.resourceValues(forKeys: [.isSymbolicLinkKey]).isSymbolicLink) != true }

    /// The beginning of a note's file. The handle is closed before this returns.
    private func read(_ id: UUID, upTo bytes: Int) -> Data? {
        let url = file(id)
        guard safe(root), safe(url), let handle = try? FileHandle(forReadingFrom: url) else { return nil }
        defer { try? handle.close() }
        return try? handle.read(upToCount: bytes)
    }

    private func head(_ id: UUID) -> Head? {
        guard let data = read(id, upTo: Self.maximumHeadBytes), let end = data.firstIndex(of: Self.newline),
              let head = try? Self.decoder.decode(Head.self, from: data[..<end]), head.version == 1, head.id == id else { return nil }
        return head
    }

    private func write(_ note: Note) throws {
        guard safe(root), safe(file(note.id)) else { throw Failure.unsafeStorage }
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true, attributes: [.posixPermissions: 0o700])
        let head = try Self.encoder.encode(Head(id: note.id, title: note.title, excerpt: Self.beginning(note.text, bytes: Self.maximumExcerptBytes),
                                                created: note.created, updated: note.updated))
        guard head.count < Self.maximumHeadBytes, !head.contains(Self.newline) else { throw Failure.invalidText }
        // Written beside the file and moved over it: a reader sees the old note or the new one, never a part.
        try (head + [Self.newline] + Data(note.text.utf8)).write(to: file(note.id), options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication])
        try? FileManager.default.setAttributes([.posixPermissions: 0o600], ofItemAtPath: file(note.id).path)
        CapsuleNoteSignal.send()
    }

    /// One line of at most `bytes`, cut between characters.
    private static func line(_ text: String, bytes: Int) -> String {
        beginning(String(text.trimmingCharacters(in: .whitespacesAndNewlines).prefix { !$0.isNewline }), bytes: bytes)
    }
    /// The beginning of a text, at most `bytes`, cut between characters.
    private static func beginning(_ text: String, bytes: Int) -> String {
        var beginning = ""
        for character in text.trimmingCharacters(in: .whitespacesAndNewlines) {
            guard beginning.utf8.count + String(character).utf8.count <= bytes else { break }
            beginning.append(character)
        }
        return beginning
    }

    private static let encoder: JSONEncoder = {
        let encoder = JSONEncoder(); encoder.dateEncodingStrategy = .millisecondsSince1970; encoder.outputFormatting = [.sortedKeys]
        return encoder
    }()
    private static let decoder: JSONDecoder = {
        let decoder = JSONDecoder(); decoder.dateDecodingStrategy = .millisecondsSince1970
        return decoder
    }()
}
