import CryptoKit
import Foundation
import RimesCore

/// Files a text from another device of the account with everything else that waits for the
/// user's decision, and in the Mailbox. It is never put into the Buffer, let alone typed,
/// until the user takes it, unless it is from a phone that the user lets type at the cursor.
final class MacDeviceInbox: DeviceTextInbox, @unchecked Sendable {
    // Used on the main thread only.
    private let bus: () -> InboundBus
    private let typing: DirectTyping?
    private(set) var isWaitingForRoom = false

    /// Without `typing` no phone can type, whatever the user has allowed.
    init(bus: @escaping () -> InboundBus = { .shared }, typing: DirectTyping? = nil) {
        self.bus = bus
        self.typing = typing
    }

    func receive(_ text: ReceivedDeviceText) async -> DeviceInboxAnswer {
        if let typing, await typing.type(text) == nil { return .accepted }
        return await MainActor.run { file(text) }
    }

    private func file(_ text: ReceivedDeviceText) -> DeviceInboxAnswer {
        let result = bus().submitDetailed(
            origin: .remotePeer(deviceID: text.device.text, name: text.deviceName),
            text: text.text, title: text.title.isEmpty ? nil : text.title, threadID: Self.threadID(for: text.id))
        switch result {
        case .pending, .staged: return .accepted
        case .rejected(.tooLarge): return .tooLarge
        case .rejected(.blocked), .rejected(.empty): return .blocked
        case .rejected(.full), .rejected(.persistenceUnavailable):
            isWaitingForRoom = true
            return .later
        }
    }

    /// The user dealt with something that was waiting. True when a text had been turned away
    /// for want of room and can be fetched now.
    func roomWasMade() -> Bool {
        defer { isWaitingForRoom = false }
        return isWaitingForRoom
    }

    /// The same text has the same place in the Mailbox, should it arrive again after a crash.
    static func threadID(for message: String) -> UUID {
        let bytes = Array(SHA256.hash(data: Data(("xsime-device-text\0" + message).utf8)).prefix(16))
        return UUID(uuid: (bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7],
                           bytes[8], bytes[9], bytes[10], bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]))
    }
}

extension MailboxSource {
    private static let devicePrefix = "device:"

    /// A device of the user's own account. The Mailbox file has no kind for it: an older
    /// version of the app could not read a file with a kind it does not know.
    static func device(id: String, name: String) -> MailboxSource {
        MailboxSource(kind: .other, displayName: name.isEmpty ? "我的设备" : String(name.prefix(128)),
                      identifier: devicePrefix + id, replyCapability: .localNotesOnly)
    }

    var deviceID: String? {
        guard kind == .other, let identifier, identifier.hasPrefix(Self.devicePrefix) else { return nil }
        return String(identifier.dropFirst(Self.devicePrefix.count))
    }
}
