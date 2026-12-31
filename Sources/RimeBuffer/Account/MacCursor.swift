import AppKit
import Carbon.HIToolbox

/// The cursor in whatever app is in front, as the input method knows it. A text is typed under
/// the conditions the Buffer sends its blocks under: into the field this process has a live
/// lease for, once the app has named a text box there.
@MainActor
final class MacCursor: TypingCursor {
    /// What is asked of macOS and of the app in front. A test answers instead.
    struct System {
        var isScreenLocked = MacCursor.isScreenLocked
        var isInputProtected: () -> Bool = { IsSecureEventInputEnabled() }
        var isInputMethodInUse: () -> Bool = { RimeInputSourceAuthority.currentSourceIsOwn() }
        var isPermitted: () -> Bool = { FocusedInputBoxProbe.isPermitted }
        /// The field that input goes to, if it still is the one asked for.
        var lease: (FocusToken?) -> FocusLease? = { InputFocusCoordinator.shared.liveTarget(expected: $0, forceOverlayVisibilityRefresh: true) }
        var isInUse: (FocusLease) -> Bool = { $0.controller?.isInUse($0) ?? true }
        /// Takes a while, and is not asked for on the main thread.
        var focus: @Sendable (pid_t?) -> Focus = MacCursor.focus
        var insert: (String, FocusLease) -> Bool = { text, lease in lease.controller?.insertReceivedText(text, target: lease) ?? false }
    }

    /// Where an app says its cursor is.
    enum Focus { case textBox, terminal, password, elsewhere, unanswered }

    /// How long an app may take to say that. An Electron app has to get ready for such questions
    /// first, which takes some seconds once.
    private let patience: TimeInterval
    private let system: System
    /// So long after the last key in the field, the user is no longer in the middle of a word. One
    /// typed letter by letter, without candidates, is no composition.
    private static let pause: TimeInterval = 1
    private static let queue = DispatchQueue(label: "com.scholay.rimes.direct-typing", qos: .userInitiated)
    private static let terminals: Set<String> = [
        "com.apple.Terminal", "com.googlecode.iterm2", "com.mitchellh.ghostty", "dev.warp.Warp-Stable", "net.kovidgoyal.kitty",
        "org.alacritty", "com.github.wez.wezterm", "co.zeit.hyper", "org.tabby", "com.raphaelamorim.rio",
    ]
    /// Editors whose own terminal looks like the rest of them from outside. So do those of
    /// JetBrains. The one in VS Code and its like says what it is.
    private static let editors: Set<String> = ["com.google.android.studio", "com.panic.Nova", "dev.zed.Zed", "dev.zed.Zed-Preview"]
    private static func mayBeTerminal(_ app: String) -> Bool { terminals.contains(app) || editors.contains(app) || app.hasPrefix("com.jetbrains.") }

    init(system: System = System(), patience: TimeInterval = 5) {
        self.system = system
        self.patience = patience
    }

    func field() -> Result<CursorField, TypingObstacle> {
        guard !system.isScreenLocked() else { return .failure(.screenLocked) }
        guard !system.isInputProtected() else { return .failure(.protectedInput) }
        guard system.isInputMethodInUse() else { return .failure(.otherInputMethod) }
        guard let lease = system.lease(nil) else { return .failure(.noField) }
        let now = ProcessInfo.processInfo.systemUptime
        guard !system.isInUse(lease), now - (lease.lastAcceptedEventTimestamp ?? 0) >= Self.pause else { return .failure(.composing) }
        return .success(CursorField(token: lease.token, age: now - lease.createdAtUptime,
                                    isTerminal: Self.mayBeTerminal(lease.bundleID)))
    }

    func findTextBox(in field: CursorField) async -> Result<CursorTextBox, TypingObstacle> {
        guard system.isPermitted() else { return .failure(.noPermission) }
        let end = ProcessInfo.processInfo.systemUptime + patience, ask = system.focus
        while let lease = system.lease(field.token) {
            // A system surface, such as Spotlight, is drawn by a process that the lease does not name.
            let owner = lease.hostKind == .frontmostApplication ? lease.processIdentifier : nil
            switch await withCheckedContinuation({ done in Self.queue.async { done.resume(returning: ask(owner)) } }) {
            case .textBox: return .success(.text)
            case .terminal: return .success(.terminal)
            case .password: return .failure(.protectedInput)
            case .elsewhere: return .failure(.noTextBox)
            case .unanswered: break
            }
            guard ProcessInfo.processInfo.systemUptime < end else { return .failure(.unanswered) }
            try? await Task.sleep(nanoseconds: 200_000_000)
        }
        return .failure(.noField)
    }

    func insert(_ text: String, into field: CursorField) -> Bool { system.lease(field.token).map { system.insert(text, $0) } ?? false }

    /// Also while another user of this Mac has the screen.
    private static func isScreenLocked() -> Bool {
        guard let session = CGSessionCopyCurrentDictionary() as? [String: Any] else { return true }
        return session["CGSSessionScreenIsLocked"] as? Bool == true || session[kCGSessionOnConsoleKey as String] as? Bool == false
    }

    @Sendable private nonisolated static func focus(of app: pid_t?) -> Focus {
        let reading = FocusedInputBoxProbe.probeFocusedTextBox(ownedBy: app)
        guard reading.answered else { return .unanswered }
        // An app that draws its own fields says that nothing in it has the focus.
        guard let element = reading.element else { return reading.exposesNoBoxes ? .textBox : .elsewhere }
        var subrole: CFTypeRef?, classes: CFTypeRef?
        guard AXUIElementCopyAttributeValue(element, kAXSubroleAttribute as CFString, &subrole) != .cannotComplete,
              AXUIElementCopyAttributeValue(element, "AXDOMClassList" as CFString, &classes) != .cannotComplete else { return .unanswered }
        guard subrole as? String != kAXSecureTextFieldSubrole else { return .password }
        // Terminals in web pages and in apps made of them, such as VS Code, are made with xterm.js.
        return (classes as? [String])?.contains("xterm-helper-textarea") == true ? .terminal : .textBox
    }
}
