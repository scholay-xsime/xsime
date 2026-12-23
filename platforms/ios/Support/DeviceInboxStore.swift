import CryptoKit
import Foundation
import RimesCore

extension Notification.Name {
    /// The inbox changed, by this process or the other: a text came in, was seen or was deleted.
    static let deviceInboxChanged = Notification.Name("XSIMEDeviceInboxChanged")
}

/// The app and the keyboard are on the screen together in the app's own text fields. This tells
/// the other one that the inbox changed. It carries nothing: the other looks for itself.
enum DeviceInboxSignal {
    private static let name = "org.scholay.rimes.ios.device-inbox" as CFString

    /// Hears the other process, from the first use on. Whatever it changed is announced here too.
    static let listen: Void = CFNotificationCenterAddObserver(CFNotificationCenterGetDarwinNotifyCenter(), nil, { _, _, _, _, _ in
        NotificationCenter.default.post(name: .deviceInboxChanged, object: nil)
    }, name, nil, .deliverImmediately)

    static func send() {
        CFNotificationCenterPostNotification(CFNotificationCenterGetDarwinNotifyCenter(), CFNotificationName(name), nil, nil, true)
    }
}

/// 信箱: texts from the user's own devices, waiting for the user. The app and the keyboard share
/// it. Nothing in here is ever typed, or copied to the clipboard, unless the user asks for it.
///
/// How the texts are kept is known to this file only, so that another store can take its place.
/// Each text is a file. The name says when it came, which message it was, how long it is and
/// whether it has been seen, so counting the new ones reads no file at all; the first line holds
/// what a list shows. The keyboard has little memory and must never read them all. There is no
/// index for two processes to write at once: adding, marking and deleting each touch one file.
struct DeviceInboxStore: Sendable {
    /// One text, without what it says.
    struct Item: Identifiable, Hashable, Sendable {
        /// Names the message it came as. The same message always gets the same one.
        let id: String
        let receivedAt: Date
        let bytes: Int
        /// No list that shows it has been opened yet.
        let isNew: Bool
        fileprivate let name: String
    }

    /// What a list shows of a text.
    struct Preview: Codable, Equatable, Sendable {
        var title: String
        var deviceName: String
        var platform: DevicePlatform
        var sentAt: Date
        var characters: Int
        var excerpt: String
    }

    /// A text is at most this long: the envelope it comes in holds no more.
    static let maximumTextBytes = 65_536
    private static let maximumHeadBytes = 4_096
    private static let maximumTitleBytes = 200, maximumExcerptBytes = 400

    private let root: URL
    private let maximumItems: Int, maximumBytes: Int

    /// Without a `root`, the folder the app and the keyboard share.
    init(root: URL? = nil, maximumItems: Int = 1_000, maximumBytes: Int = 32 * 1024 * 1024) {
        self.root = root ?? (FileManager.default.containerURL(forSecurityApplicationGroupIdentifier: ConfigurationStore.groupID)
            ?? FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0])
            .appendingPathComponent("device-inbox-v1", isDirectory: true)
        self.maximumItems = maximumItems
        self.maximumBytes = maximumBytes
    }

    // MARK: Looking

    /// Every text there is, the last received first. Reads the names of the files only.
    func items() -> [Item] {
        guard isOwnFolder, let names = try? FileManager.default.contentsOfDirectory(atPath: root.path) else { return [] }
        return names.sorted(by: >).compactMap(Self.item)
    }

    /// No further text is taken in until some are deleted. What is sent meanwhile waits at the service.
    func isFull(_ items: [Item]) -> Bool {
        items.count >= maximumItems || items.reduce(0) { $0 + $1.bytes } + Self.maximumTextBytes > maximumBytes
    }

    func preview(_ item: Item) -> Preview? {
        guard let file = open(item) else { return nil }
        defer { try? file.close() }
        guard let start = try? file.read(upToCount: Self.maximumHeadBytes), let end = start.firstIndex(of: Self.newline) else { return nil }
        return try? Self.decoder.decode(Preview.self, from: start[..<end])
    }

    func text(_ item: Item) -> String? {
        guard let file = open(item) else { return nil }
        defer { try? file.close() }
        guard let data = try? file.read(upToCount: Self.maximumHeadBytes + Self.maximumTextBytes), let end = data.firstIndex(of: Self.newline) else { return nil }
        return String(data: data[data.index(after: end)...], encoding: .utf8)
    }

    // MARK: Changing

    /// Takes a text in. It is on disk once this answers `.accepted`.
    func receive(_ text: ReceivedDeviceText, now: Date) -> DeviceInboxAnswer {
        let id = Self.id(text.id), bytes = Data(text.text.utf8)
        guard bytes.count <= Self.maximumTextBytes else { return .tooLarge }
        let items = items()
        // The same message again: this process ended before it could tell the service that it has it.
        guard !items.contains(where: { $0.id == id }) else { return .accepted }
        guard !isFull(items) else { return .later }
        let preview = Preview(title: Self.line(text.title, bytes: Self.maximumTitleBytes), deviceName: Self.line(text.deviceName, bytes: Self.maximumTitleBytes),
                              platform: text.platform, sentAt: text.sentAt, characters: text.text.count, excerpt: Self.line(text.text, bytes: Self.maximumExcerptBytes))
        do {
            let head = try Self.encoder.encode(preview)
            guard head.count < Self.maximumHeadBytes else { return .tooLarge }
            try prepareFolder()
            let time = String(format: "%013lld", Int64(max(0, now.timeIntervalSince1970 * 1_000)))
            let file = root.appendingPathComponent("\(time)-\(id)-\(bytes.count)").appendingPathExtension(Self.new)
            // Closed while the phone is locked. Then this fails, and the text stays at the service.
            try (head + [Self.newline] + bytes).write(to: file, options: [.atomic, .completeFileProtection])
        } catch {
            return .later
        }
        dropCopies(of: id)
        changed()
        return .accepted
    }

    /// The app and the keyboard can be handed the same message at the same moment, when neither
    /// finds the other's file yet. Each looks again once its own is written, so the last to look
    /// sees both, and the earlier one stays.
    private func dropCopies(of id: String) {
        delete(items().filter { $0.id == id }.dropLast())
    }

    /// The user has opened a list that shows these.
    func markSeen(_ items: [Item]) {
        let new = items.filter(\.isNew)
        guard !new.isEmpty else { return }
        for item in new { try? FileManager.default.moveItem(at: url(item, Self.new), to: url(item, Self.seen)) }
        changed()
    }

    func remove(_ items: [Item]) {
        guard !items.isEmpty else { return }
        delete(items[...])
        changed()
    }

    private func delete(_ items: ArraySlice<Item>) {
        // The other process may have marked one as seen meanwhile.
        for item in items { for state in [Self.new, Self.seen] { try? FileManager.default.removeItem(at: url(item, state)) } }
    }

    private func changed() {
        NotificationCenter.default.post(name: .deviceInboxChanged, object: nil)
        DeviceInboxSignal.send()
    }

    // MARK: Files

    private static let new = "new", seen = "seen", newline = UInt8(ascii: "\n")
    private static let encoder: JSONEncoder = { let encoder = JSONEncoder(); encoder.dateEncodingStrategy = .secondsSince1970; return encoder }()
    private static let decoder: JSONDecoder = { let decoder = JSONDecoder(); decoder.dateDecodingStrategy = .secondsSince1970; return decoder }()

    /// A message's own name can hold any character. This one fits a file name.
    private static func id(_ message: String) -> String {
        SHA256.hash(data: Data(message.utf8)).prefix(16).map { String(format: "%02x", $0) }.joined()
    }

    /// Reads a file's name. Anything else in the folder is left alone.
    private static func item(_ name: String) -> Item? {
        let parts = name.split(separator: ".", omittingEmptySubsequences: false)
        guard parts.count == 2, parts[1] == new || parts[1] == seen else { return nil }
        let fields = parts[0].split(separator: "-", omittingEmptySubsequences: false)
        guard fields.count == 3, fields[0].count == 13, let time = Int64(fields[0]), fields[1].count == 32,
              let bytes = Int(fields[2]), (0...maximumTextBytes).contains(bytes) else { return nil }
        return Item(id: String(fields[1]), receivedAt: Date(timeIntervalSince1970: TimeInterval(time) / 1_000), bytes: bytes,
                    isNew: parts[1] == new, name: String(parts[0]))
    }

    private func url(_ item: Item, _ state: String) -> URL { root.appendingPathComponent(item.name).appendingPathExtension(state) }

    private func open(_ item: Item) -> FileHandle? {
        guard isOwnFolder else { return nil }
        // The other process may have marked it as seen since it was listed.
        for state in item.isNew ? [Self.new, Self.seen] : [Self.seen] {
            if let file = try? FileHandle(forReadingFrom: url(item, state)) { return file }
        }
        return nil
    }

    private var isOwnFolder: Bool { (try? root.resourceValues(forKeys: [.isSymbolicLinkKey]).isSymbolicLink) != true }

    private func prepareFolder() throws {
        guard isOwnFolder else { throw CocoaError(.fileWriteNoPermission) }
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true, attributes: [.posixPermissions: 0o700])
        var folder = root, values = URLResourceValues()
        values.isExcludedFromBackup = true
        try folder.setResourceValues(values)
    }

    /// The start of a text on one line, without what could rearrange the list around it.
    private static func line(_ text: String, bytes limit: Int) -> String {
        var line = "", used = 0, isSpaceDue = false
        for character in text {
            if character.isWhitespace { isSpaceDue = !line.isEmpty; continue }
            let scalars = character.unicodeScalars.filter { scalar in
                switch scalar.value {
                case 0x061C, 0x200E, 0x200F, 0x202A...0x202E, 0x2066...0x2069: return false
                default: return scalar.properties.generalCategory != .control
                }
            }
            guard !scalars.isEmpty else { continue }
            let next = (isSpaceDue ? " " : "") + String(String.UnicodeScalarView(scalars))
            guard used + next.utf8.count <= limit else { return line + "…" }
            line += next; used += next.utf8.count; isSpaceDue = false
        }
        return line
    }
}

extension DeviceInboxStore: DeviceTextInbox {
    func receive(_ text: ReceivedDeviceText) async -> DeviceInboxAnswer { receive(text, now: Date()) }
}
