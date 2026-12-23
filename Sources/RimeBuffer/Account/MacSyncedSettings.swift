import Combine
import Foundation
import RimesCore

extension Notification.Name {
    /// The user's input preferences for a scheme were changed and are in force.
    static let inputHabitsDidChange = Notification.Name("RIMESInputHabitsDidChange")
}

/// The settings of this Mac that sync: those `SyncedSettings` lists, and nothing else. API keys,
/// dictionaries, the clipboard and window positions are not reachable from here.
struct MacSyncedSettings: SyncedSettingsSource, @unchecked Sendable {
    // Used on the main thread only.
    private let habits: InputHabitsStore
    private let defaults: UserDefaults
    private let notifications: NotificationCenter
    private let reloadHabits: () -> Void

    init(habits: InputHabitsStore = InputHabitsStore(root: RimesPaths.userDirectory()), defaults: UserDefaults = .standard,
         notifications: NotificationCenter = .default, reloadHabits: @escaping () -> Void = { rimeEngine.reloadInputHabits() }) {
        self.habits = habits
        self.defaults = defaults
        self.notifications = notifications
        self.reloadHabits = reloadHabits
    }

    /// Says that one of these settings may have changed here.
    static var changes: AnyPublisher<Void, Never> {
        let center = NotificationCenter.default
        let languages = center.publisher(for: .pluginConfigurationDidChange)
            .filter { $0.userInfo?[PluginConfigurationNotificationKey.pluginID] as? String == BuiltInPluginID.appleTranslation }
        return languages.merge(with: center.publisher(for: .bufferSpeechDidChange), center.publisher(for: .inputHabitsDidChange))
            .map { _ in }.eraseToAnyPublisher()
    }

    func values() async throws -> [String: SyncedSettingValue] { try await MainActor.run { try read() } }
    func apply(_ values: [String: SyncedSettingValue]) async throws { try await MainActor.run { try write(values) } }

    /// This Mac keeps the preferences of its own schemes under this prefix. Those of a package
    /// the user imported have another, and stay here.
    private static func scope(_ scheme: String) -> String { "builtin:" + scheme }

    private func read() throws -> [String: SyncedSettingValue] {
        var result: [String: SyncedSettingValue] = [:]
        let stored = try readHabits()
        for scheme in SyncedSettings.wubiSchemes {
            for option in SyncedSettings.wubiOptions {
                result[SyncedSettings.habit(scheme: scheme, option: option)] = stored[Self.scope(scheme), option].map { .flag($0) } ?? .standard
            }
        }
        let languages = try PluginConfigurationCatalog.makeRealtimeTranslationModel(defaults: defaults, notificationCenter: notifications).load()
        if let source = languages.string(RealtimeTranslationPluginConfigurationFieldID.sourceLanguage),
           let target = languages.string(RealtimeTranslationPluginConfigurationFieldID.targetLanguage) {
            result[SyncedSettings.translationLanguages] = SyncedSettings.languages(source: source, target: target)
        }
        result[SyncedSettings.speakTranslation] = .flag(BufferSpeechPreferences(defaults: defaults, notificationCenter: notifications).isEnabled)
        return result
    }

    /// A file that cannot be read must not look like one without preferences: that would take
    /// them away on every other device.
    private func readHabits() throws -> InputHabits {
        guard FileManager.default.fileExists(atPath: habits.file.path) else { return InputHabits() }
        let stored = try JSONDecoder().decode(InputHabits.self, from: Data(contentsOf: habits.file))
        guard stored.version == InputHabits().version else { throw InputHabitsError.invalidConfiguration }
        return stored
    }

    private func write(_ values: [String: SyncedSettingValue]) throws {
        var hasHabits = false
        for scheme in SyncedSettings.wubiSchemes {
            for option in SyncedSettings.wubiOptions {
                guard let value = values[SyncedSettings.habit(scheme: scheme, option: option)] else { continue }
                if case .flag(let isOn) = value {
                    try habits.set(isOn, schema: Self.scope(scheme), option: option)
                } else {
                    try habits.set(nil, schema: Self.scope(scheme), option: option)
                }
                hasHabits = true
            }
        }
        if hasHabits { reloadHabits() }
        if let pair = values[SyncedSettings.translationLanguages].flatMap(SyncedSettings.languages) {
            let model = try PluginConfigurationCatalog.makeRealtimeTranslationModel(
                defaults: defaults, notificationCenter: notifications, additionalLanguageIDs: [pair.source, pair.target])
            var next = try model.load()
            next[RealtimeTranslationPluginConfigurationFieldID.sourceLanguage] = .string(pair.source)
            next[RealtimeTranslationPluginConfigurationFieldID.targetLanguage] = .string(pair.target)
            _ = try model.save(next)
        }
        if case .flag(let isOn)? = values[SyncedSettings.speakTranslation] {
            BufferSpeechPreferences(defaults: defaults, notificationCenter: notifications).isEnabled = isOn
        }
    }
}
