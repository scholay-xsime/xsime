import Foundation
import RimesCore

/// The settings of this iPhone that sync: those `SyncedSettings` lists, and nothing else. API keys,
/// dictionaries, the clipboard and texts are not reachable from here.
struct MobileSyncedSettings: SyncedSettingsSource {
    /// Where the settings are kept, or nil for the folder the app and the keyboard share.
    var root: URL?

    private var habits: InputHabitsStore { root.map { InputHabitsStore(root: $0) } ?? mobileInputHabitsStore() }
    private var translation: TranslationChoiceStore { TranslationChoiceStore(root: root) }

    /// The keyboard's own schemes, by the names every platform uses for them. Those of a package
    /// the user imported stay here.
    private static let schemes: [(shared: String, own: String)] = [
        ("wubi86", "builtin:" + InputScheme.wubi86.schemaID),
        ("lingxi_wubi", "builtin:" + InputScheme.lingxiWubi.schemaID),
    ]

    func values() async throws -> [String: SyncedSettingValue] {
        var result: [String: SyncedSettingValue] = [:]
        let stored = try readHabits()
        for scheme in Self.schemes {
            for option in SyncedSettings.wubiOptions {
                result[SyncedSettings.habit(scheme: scheme.shared, option: option)] = stored[scheme.own, option].map { .flag($0) } ?? .standard
            }
        }
        let choice = try translation.read()
        // The same language twice translates nothing. The keyboard allows it while one is being
        // chosen; the other devices keep what they have until it is a pair again.
        if choice.source != choice.target {
            result[SyncedSettings.translationLanguages] = SyncedSettings.languages(source: choice.source, target: choice.target)
        }
        result[SyncedSettings.speakTranslation] = .flag(choice.speak)
        return result
    }

    /// The keyboard takes these over the next time it opens.
    func apply(_ values: [String: SyncedSettingValue]) async throws {
        for scheme in Self.schemes {
            for option in SyncedSettings.wubiOptions {
                switch values[SyncedSettings.habit(scheme: scheme.shared, option: option)] {
                case .flag(let isOn): try habits.set(isOn, schema: scheme.own, option: option)
                case .standard: try habits.set(nil, schema: scheme.own, option: option)
                case .text, nil: break
                }
            }
        }
        let saved = try translation.read()
        var choice = saved
        if let pair = values[SyncedSettings.translationLanguages].flatMap(SyncedSettings.languages) {
            choice.source = TranslationChoice.language(pair.source)
            choice.target = TranslationChoice.language(pair.target)
        }
        if case .flag(let isOn) = values[SyncedSettings.speakTranslation] { choice.speak = isOn }
        if !choice.hasSameChoice(as: saved) { try translation.save(choice) }
    }

    /// A file that cannot be read must not look like one without preferences: that would take
    /// them away on every other device.
    private func readHabits() throws -> InputHabits {
        let store = habits
        guard FileManager.default.fileExists(atPath: store.file.path) else { return InputHabits() }
        let stored = try JSONDecoder().decode(InputHabits.self, from: Data(contentsOf: store.file))
        guard stored.version == InputHabits().version else { throw InputHabitsError.invalidConfiguration }
        return stored
    }
}
