import Foundation

/// The host needs the first tap too, so decide before tracking a gesture.
struct StandaloneShiftHostRules {
    static let preferenceKey = "preserveDoubleShiftInIDEHosts"

    var enabled = true
    var additionalBundleIDs: [String] = []

    static var current: Self {
        let defaults = UserDefaults.standard
        return Self(
            enabled: defaults.object(forKey: preferenceKey) as? Bool ?? true,
            additionalBundleIDs: defaults.stringArray(
                forKey: "standaloneShiftPassthroughBundleIDs"
            ) ?? []
        )
    }

    func passesThroughShift(in bundleID: String) -> Bool {
        guard enabled, !bundleID.isEmpty else { return false }
        return bundleID.hasPrefix("com.jetbrains.")
            || bundleID == "com.google.android.studio"
            || bundleID.hasPrefix("com.microsoft.VSCode")
            || additionalBundleIDs.contains(bundleID)
    }
}
