import Foundation
import Security
import RimesCore

func L(_ zh: String, _ en: String) -> String { Locale.preferredLanguages.first?.hasPrefix("zh") == true ? zh : en }

struct AppConfiguration: Codable {
    var scheme: InputScheme = .pinyin
    var schemeSelectionRevision: UUID?
    var chord = ChordProfile.builtIn
    /// Keep the persisted mapping format intact; the default keyboard uses the
    /// same pinyin-to-Ziranma encoding layer as desktop Ziranma chord profiles.
    var keyboardChord: ChordProfile {
        var profile = chord
        if profile.id == ChordProfile.builtIn.id { profile.outputEncoding = .ziranma }
        return profile
    }
    var profiles: [ChordProfile] = []
    var providers: [ProviderConfiguration] = []
    var selectedProvider: UUID?
    var consents: [String] = []
    var translationLanguage = "English"
    /// Optional so configurations saved before AI Poem still decode.
    var poem: PoemLibrary?
    var poemLibrary: PoemLibrary { get { poem ?? .init() } set { poem = newValue } }
    /// Assistant presets and the keyboard's quick entrance bar; optional so older snapshots decode.
    var assistant: AssistantLibrary?
    var assistantLibrary: AssistantLibrary { get { assistant ?? .init() } set { assistant = newValue } }
    /// Status-light looks a tap rotates through, chosen in the app; nil leaves the keyboard's own choice.
    var statusSkins: [String]?
    /// Changes with each app edit so the keyboard applies it once, like the scheme.
    var statusSkinsRevision: UUID?
    /// App-confirmed reset request; contains no learned words. Applied once by the keyboard.
    var associationResetRevision: UUID?
    /// What the app last heard from the signed-in service; optional so older snapshots decode.
    var service: ServiceNote?
    var serviceNote: ServiceNote { get { service ?? .init() } set { service = newValue } }
    var provider: ProviderConfiguration? { providers.first { $0.id == selectedProvider } }
}
/// What the keyboard and the watch show of the account without asking the service themselves.
/// It holds no token and no address, and decides nothing: the service checks every request.
struct ServiceNote: Codable, Equatable {
    var signedIn = false
    /// What the service says of the model behind 犀术AI.
    var model: ServiceAIModelNotice?
    /// The model notice to show, the bundled one included.
    var shownModel: ServiceAIModelNotice { BuiltInAI.modelNotice(from: model) }
}
/// Only the containing app writes this snapshot. The keyboard never requires group write access.
final class ConfigurationStore: ConfigurationStorage {
    static var groupID: String { Bundle.main.object(forInfoDictionaryKey: "RIMESAppGroup") as? String ?? "group.org.scholay.rimes.ios" }
    private var root: URL {
        FileManager.default.containerURL(forSecurityApplicationGroupIdentifier: Self.groupID)
            ?? FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
    }
    private var file: URL { root.appendingPathComponent("configuration-v1.json") }
    var pluginRoot: URL { root.appendingPathComponent("official-plugins-v1", isDirectory: true) }
    var hasPersistedConfiguration: Bool { FileManager.default.fileExists(atPath: file.path) }
    /// False while there is a file that cannot be opened: it is protected and stays closed
    /// until the phone is unlocked. `load()` gives the defaults then, and saving those would
    /// replace everything the user has set.
    var isReadable: Bool { !hasPersistedConfiguration || (try? FileHandle(forReadingFrom: file)) != nil }
    func load() -> AppConfiguration {
        guard let data = try? Data(contentsOf: file), data.count < 8 * 1024 * 1024,
              var value = try? JSONDecoder().decode(AppConfiguration.self, from: data),
              value.providers.count <= 32, value.profiles.count <= 128 else { return AppConfiguration() }
        // The built-in profile is read-only (editing makes a copy), so always use the bundled
        // version; a saved snapshot would otherwise miss later mapping fixes.
        value.chord = value.chord.id == ChordProfile.builtIn.id ? .builtIn : (try? value.chord.validated()) ?? .builtIn
        value.profiles = value.profiles.compactMap { try? $0.validated() }
        return value
    }
    func save(_ value: AppConfiguration) throws {
        _ = try value.chord.validated()
        guard value.providers.count <= 32, value.profiles.count <= 128 else { throw CoreError.tooLarge }
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        try JSONEncoder().encode(value).write(to: file, options: [.atomic, .completeFileProtection])
        // The App Group container root is system-owned on device; only the file itself can be marked.
        var excluded = file; var values = URLResourceValues(); values.isExcludedFromBackup = true; try? excluded.setResourceValues(values)
    }
}
extension ServiceAccount {
    /// The service session shared by the app and the keyboard: one keychain group for the
    /// tokens, and a lock file in the App Group so the two never refresh at the same moment.
    /// `backgroundTime` is how the calling process asks for time: `.app` or `.keyboard`.
    static func sharedOnDevice(backgroundTime: BackgroundTime) -> ServiceAccount {
        let group = (Bundle.main.object(forInfoDictionaryKey: "RIMESKeychainGroup") as? String).flatMap { $0.contains("$(") ? nil : $0 }
        let lock = FileManager.default.containerURL(forSecurityApplicationGroupIdentifier: ConfigurationStore.groupID)?
            .appendingPathComponent("service-refresh.lock")
        return ServiceAccount(store: KeychainServiceSecretStore(accessGroup: group), refreshLock: lock, backgroundTime: backgroundTime)
    }
}
final class KeychainStore: ProviderSecretStore {
    private func query(_ id: UUID) -> [String: Any] {
        var q: [String: Any] = [kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: "org.scholay.rimes.ios.providers", kSecAttrAccount as String: id.uuidString,
            kSecAttrSynchronizable as String: false]
        if let group = Bundle.main.object(forInfoDictionaryKey: "RIMESKeychainGroup") as? String, !group.contains("$(") { q[kSecAttrAccessGroup as String] = group }
        return q
    }
    func read(_ id: UUID) throws -> String {
        var q = query(id); q[kSecReturnData as String] = true; q[kSecMatchLimit as String] = kSecMatchLimitOne
        var object: CFTypeRef?
        let status = SecItemCopyMatching(q as CFDictionary, &object)
        if status == errSecItemNotFound { return "" }
        guard status == errSecSuccess, let data = object as? Data, let key = String(data: data, encoding: .utf8) else { throw NSError(domain: NSOSStatusErrorDomain, code: Int(status)) }
        return key
    }
    func save(_ key: String, id: UUID) throws {
        let attributes: [String: Any] = [kSecValueData as String: Data(key.utf8), kSecAttrAccessible as String: kSecAttrAccessibleWhenUnlockedThisDeviceOnly]
        let q = query(id)
        var status = SecItemUpdate(q as CFDictionary, attributes as CFDictionary)
        if status == errSecItemNotFound { var entry = q; attributes.forEach { entry[$0.key] = $0.value }; status = SecItemAdd(entry as CFDictionary, nil) }
        guard status == errSecSuccess else { throw NSError(domain: NSOSStatusErrorDomain, code: Int(status)) }
    }
    func delete(_ id: UUID) throws {
        let status = SecItemDelete(query(id) as CFDictionary)
        guard status == errSecSuccess || status == errSecItemNotFound else { throw NSError(domain: NSOSStatusErrorDomain, code: Int(status)) }
    }
}

final class KeyboardPreferenceStore {
    private let defaults: UserDefaults
    init(defaults: UserDefaults = .standard) { self.defaults = defaults }
    func load() -> KeyboardPreferences {
        guard let data = defaults.data(forKey: "keyboard-preferences-v1"),
              let value = try? JSONDecoder().decode(KeyboardPreferences.self, from: data) else { return .init() }
        return value
    }
    func save(_ value: KeyboardPreferences) {
        if let data = try? JSONEncoder().encode(value) { defaults.set(data, forKey: "keyboard-preferences-v1") }
    }
}

#if DEBUG
/// Opt-in physical-device probe. Only random synthetic values are exchanged;
/// no provider configuration, existing credentials, or user text is touched.
enum SharedStorageDeviceSmoke {
    private struct Request: Codable {
        let nonce: UUID, appKey: UUID, keyboardKey: UUID
        let created: Date
    }
    private struct Receipt: Codable {
        let nonce: UUID
        let keyRead: Bool, keyWrite: Bool, fullAccess: Bool
        let bundle: String
    }
    private static var root: URL? {
        FileManager.default.containerURL(forSecurityApplicationGroupIdentifier: ConfigurationStore.groupID)
    }
    private static let requestName = "development-shared-storage-request.json"
    private static let receiptName = "development-shared-storage-receipt.json"
    private static func cleanup(_ request: Request, root: URL) {
        try? KeychainStore().delete(request.appKey)
        try? KeychainStore().delete(request.keyboardKey)
        try? FileManager.default.removeItem(at: root.appendingPathComponent(requestName))
        try? FileManager.default.removeItem(at: root.appendingPathComponent(receiptName))
    }
    static func prepare() throws {
        guard let root else { throw NSError(domain: "SharedStorageDeviceSmoke", code: 1) }
        if let data = try? Data(contentsOf: root.appendingPathComponent(requestName)),
           let old = try? JSONDecoder().decode(Request.self, from: data) { cleanup(old, root: root) }
        let request = Request(nonce: UUID(), appKey: UUID(), keyboardKey: UUID(), created: Date())
        try KeychainStore().save(request.nonce.uuidString, id: request.appKey)
        do {
            try JSONEncoder().encode(request).write(to: root.appendingPathComponent(requestName), options: [.atomic, .completeFileProtection])
        } catch { cleanup(request, root: root); throw error }
    }
    static func keyboard(fullAccess: Bool) {
        guard let root, let data = try? Data(contentsOf: root.appendingPathComponent(requestName)),
              let request = try? JSONDecoder().decode(Request.self, from: data),
              (0...600).contains(Date().timeIntervalSince(request.created)) else { return }
        let read = (try? KeychainStore().read(request.appKey)) == request.nonce.uuidString
        let write: Bool
        do { try KeychainStore().save(request.nonce.uuidString + "-keyboard", id: request.keyboardKey); write = true }
        catch { write = false }
        let receipt = Receipt(nonce: request.nonce, keyRead: read, keyWrite: write, fullAccess: fullAccess,
                              bundle: Bundle.main.bundleIdentifier ?? "")
        try? JSONEncoder().encode(receipt).write(to: root.appendingPathComponent(receiptName), options: [.atomic, .completeFileProtection])
    }
    static func verify() throws -> [String: Any] {
        guard let root else { throw NSError(domain: "SharedStorageDeviceSmoke", code: 1) }
        let request = try JSONDecoder().decode(Request.self, from: Data(contentsOf: root.appendingPathComponent(requestName)))
        defer { cleanup(request, root: root) }
        let receipt = try JSONDecoder().decode(Receipt.self, from: Data(contentsOf: root.appendingPathComponent(receiptName)))
        let readBack = try KeychainStore().read(request.keyboardKey) == request.nonce.uuidString + "-keyboard"
        let identity = receipt.nonce == request.nonce && receipt.bundle == "org.scholay.rimes.ios.keyboard"
        return ["allPassed": identity && receipt.keyRead && receipt.keyWrite && readBack,
                "appGroupRoundTrip": identity, "keyboardReadAppKey": receipt.keyRead,
                "appReadKeyboardKey": readBack, "fullAccess": receipt.fullAccess,
                "keyboardBundle": receipt.bundle, "environment": "signed physical app and keyboard extension"]
    }
}
#endif
