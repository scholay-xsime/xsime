import AppKit

/// Keeps a window out of screenshots, recordings and screen sharing while it
/// shows a secret in the clear. A reveal is short-lived, so the window is
/// capturable again as soon as the last secret in it is concealed.
///
/// Counted per window: the rail can hold a revealed card and an unlocked
/// detail view at once, and concealing one must not expose the other.
enum CapsuleSecretScreenShield {
    private static let counts = NSMapTable<NSWindow, NSNumber>.weakToStrongObjects()

    static func begin(_ window: NSWindow?) {
        dispatchPrecondition(condition: .onQueue(.main))
        guard let window else { return }
        let count = (counts.object(forKey: window)?.intValue ?? 0) + 1
        counts.setObject(NSNumber(value: count), forKey: window)
        window.sharingType = .none
    }

    static func end(_ window: NSWindow?) {
        dispatchPrecondition(condition: .onQueue(.main))
        guard let window, let current = counts.object(forKey: window)?.intValue else { return }
        if current <= 1 {
            counts.removeObject(forKey: window)
            window.sharingType = .readOnly
        } else {
            counts.setObject(NSNumber(value: current - 1), forKey: window)
        }
    }

    static func isShielding(_ window: NSWindow) -> Bool {
        counts.object(forKey: window) != nil
    }
}
