import Foundation
import RimesCore

/// What the user chose for live translation in the keyboard, for settings sync, which runs in the
/// app. The keyboard's own copy is in its preferences and works without Full Access; this one, in
/// the App Group, carries a change from either side to the other.
struct TranslationChoice: Codable, Equatable {
    var source: String
    var target: String
    /// Read a translation aloud when it is sent.
    var speak: Bool
    /// New with every change, so that the other side takes it over once.
    var revision: UUID?

    /// What the keyboard starts with, and so what it has when there is no file.
    init(_ preferences: KeyboardPreferences = .init()) {
        source = Self.language(preferences.sourceLanguage)
        target = Self.language(preferences.targetLanguage)
        speak = preferences.speakTranslation
    }

    /// Spells a language as every platform does. The system lists Chinese as `zh` and `zh-TW`.
    static func language(_ identifier: String) -> String {
        let language = Locale.Language(identifier: identifier)
        guard language.languageCode?.identifier == "zh" else { return language.minimalIdentifier }
        return language.script?.identifier == "Hant" ? "zh-Hant" : "zh-Hans"
    }

    func hasSameChoice(as other: TranslationChoice) -> Bool {
        source == other.source && target == other.target && speak == other.speak
    }
}

struct TranslationChoiceStore {
    private let file: URL

    init(root: URL? = nil) {
        file = (root ?? FileManager.default.containerURL(forSecurityApplicationGroupIdentifier: ConfigurationStore.groupID)
            ?? FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0])
            .appendingPathComponent("translation-choice-v1.json")
    }

    /// Throws when there is a choice that cannot be read. That is not the same as none.
    func read() throws -> TranslationChoice {
        guard FileManager.default.fileExists(atPath: file.path) else { return TranslationChoice() }
        let data = try Data(contentsOf: file)
        guard data.count < 4_096 else { throw CoreError.tooLarge }
        return try JSONDecoder().decode(TranslationChoice.self, from: data)
    }

    @discardableResult func save(_ choice: TranslationChoice) throws -> UUID {
        var next = choice
        let revision = UUID()
        next.revision = revision
        try FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
        try JSONEncoder().encode(next).write(to: file, options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication])
        return revision
    }

    /// For the keyboard: takes over a choice that settings sync brought, once, or else tells the
    /// app of one made here. `applied` is the last revision seen; returns the one to remember.
    /// Without Full Access nothing can be written, and the choice made here is told later.
    func exchange(with preferences: inout KeyboardPreferences, applied: UUID?, canWrite: Bool) -> UUID? {
        guard let saved = try? read() else { return applied }
        if let revision = saved.revision, revision != applied {
            preferences.sourceLanguage = saved.source
            preferences.targetLanguage = saved.target
            preferences.speakTranslation = saved.speak
            return revision
        }
        let own = TranslationChoice(preferences)
        guard canWrite, !own.hasSameChoice(as: saved) else { return applied }
        return (try? save(own)) ?? applied
    }
}
