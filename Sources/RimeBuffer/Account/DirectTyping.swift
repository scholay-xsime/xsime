import Foundation
import RimesCore

/// Why a text from a phone is not typed. It goes to the Mailbox then, like any other.
enum TypingObstacle: String, Error {
    /// The user has not allowed this phone to type.
    case notAllowed
    /// It was here before: it was typed then, or it went to the Mailbox.
    case typedBefore, seenBefore
    case late, clocksDiffer, outOfOrder
    case screenLocked, protectedInput, otherInputMethod
    /// No other app has a field with the cursor in it.
    case noField
    /// The user is typing in the field, or what is typed there goes to the Buffer or the Capsule.
    case composing
    /// The cursor came into the field at about the time the text was sent, or later.
    case newField
    /// It holds keys rather than text, such as a line break for a terminal.
    case unsuitable
    /// The app has the keyboard, but the cursor is in none of its text boxes.
    case noTextBox
    /// Whether it is in one could not be found out.
    case noPermission, unanswered
    /// Everything was fine until the very last look.
    case refused
}

/// The field with the cursor, as far as typing a text into it goes.
struct CursorField: Equatable {
    /// One stay of the cursor in one field. When it comes back later, that is another one.
    let token: FocusToken
    /// How long the cursor has been there, without the time this Mac was asleep.
    let age: TimeInterval
    /// A line break there may run what stands before it. Known by the app: a terminal, or an
    /// editor with a terminal of its own that cannot be told from the rest of it.
    var isTerminal = false
}

/// What the app says the cursor is in.
enum CursorTextBox { case text, terminal }

/// What `DirectTyping` has to know about this Mac, and the one thing it does there.
@MainActor
protocol TypingCursor: AnyObject {
    /// The field a text could be typed into at this moment.
    func field() -> Result<CursorField, TypingObstacle>
    /// Asks the app whether the cursor is in a text box, and in what kind. That can take a while.
    func findTextBox(in field: CursorField) async -> Result<CursorTextBox, TypingObstacle>
    /// Types the text if everything still is as `field()` found it. False: nothing was typed.
    func insert(_ text: String, into field: CursorField) -> Bool
}

/// Types what a phone of the same account sends at the cursor of this Mac, for a phone that the
/// user of this Mac has allowed to.
///
/// Nobody looks at such a text before it is typed. So everything has to speak for it: that the
/// user can still expect it, and that the cursor was in this very field when it was sent. In any
/// doubt it goes to the Mailbox with the usual notice.
@MainActor
final class DirectTyping {
    /// A text that took longer is not expected any more.
    nonisolated static let longestWait: TimeInterval = 30
    /// How far apart the clocks of the two devices may be. The time in a text is its phone's.
    nonisolated static let clockTolerance: TimeInterval = 2

    private struct Handled {
        let id: String
        let device: DeviceID
        let sentAt: Date
        let wasTyped: Bool
    }

    private let cursor: TypingCursor
    private let now: () -> Date
    /// The latest texts, the last one at the end. Not kept on disk: after a restart no field has
    /// had the cursor since before those texts were sent, so none of them can be typed again.
    private var handled: [Handled] = []

    init(cursor: TypingCursor, now: @escaping () -> Date = { Date() }) {
        self.cursor = cursor
        self.now = now
    }

    /// Nil when the text is at the cursor. Otherwise nothing was typed, and nothing ever will be:
    /// from then on the text belongs to the Mailbox.
    func type(_ text: ReceivedDeviceText) async -> TypingObstacle? {
        var result = look(at: text)
        if case .success(let field) = result {
            let box = await cursor.findTextBox(in: field)
            // The user could do anything while the app was asked. From here on nothing else runs
            // on the main thread until the text is typed.
            result = box.flatMap { look(at: text, for: $0) }
            if case .success(let current) = result {
                if current.token != field.token { result = .failure(.newField) }
                else if !cursor.insert(text.text, into: current) { result = .failure(.refused) }
            }
        }
        var obstacle: TypingObstacle?
        if case .failure(let found) = result { obstacle = found }
        // Handed in once more, because the answer to the phone could not be written down.
        guard obstacle != .typedBefore else { return nil }
        guard obstacle != .seenBefore else { return obstacle }
        handled.append(Handled(id: text.id, device: text.device, sentAt: text.sentAt, wasTyped: obstacle == nil))
        handled.removeFirst(max(0, handled.count - 200))
        if text.mayType {
            let length = text.text.count
            IMELog.write("text from a phone " + (obstacle.map { "not typed: \($0.rawValue)" } ?? "typed characters=\(length)"))
        }
        return obstacle
    }

    /// The field to type into, or what speaks against it.
    private func look(at text: ReceivedDeviceText, for box: CursorTextBox = .text) -> Result<CursorField, TypingObstacle> {
        if let before = handled.last(where: { $0.id == text.id }) { return .failure(before.wasTyped ? .typedBefore : .seenBefore) }
        guard text.mayType else { return .failure(.notAllowed) }
        let now = now(), age = now.timeIntervalSince(text.sentAt)
        guard age >= -Self.clockTolerance else { return .failure(.clocksDiffer) }
        guard age <= Self.longestWait else { return .failure(.late) }
        // A time still to come is from a clock that has been put right since.
        if let last = handled.last(where: { $0.wasTyped && $0.device == text.device })?.sentAt, last > text.sentAt, last <= now + Self.clockTolerance {
            return .failure(.outOfOrder)
        }
        return cursor.field().flatMap { field in
            guard field.age >= age + Self.clockTolerance else { return .failure(.newField) }
            guard Self.isText(text.text, inTerminal: field.isTerminal || box == .terminal) else { return .failure(.unsuitable) }
            return .success(field)
        }
    }

    /// Whether there is nothing in it but text. Most control characters are keys, such as Escape,
    /// and in a terminal a line break and a tab are keys as well.
    nonisolated static func isText(_ text: String, inTerminal: Bool) -> Bool {
        text.unicodeScalars.allSatisfy { $0.properties.generalCategory != .control || (!inTerminal && ["\n", "\r", "\t"].contains($0)) }
    }
}
