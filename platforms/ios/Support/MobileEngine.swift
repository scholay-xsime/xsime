import Foundation
import RimesCore

final class MobileEngine: InputEngine {
    private var bridge: RimeMobile?
    private var rawSnapshot = EngineSnapshot()
    private var provenance = RawInputProvenance()
    private var resourceIdentity: String?
    private(set) var candidateReadings: [String] = []
    var rawInput: String { bridge?.rawInput ?? "" }
    var literalInput: String { provenance.literal }
    var traditional = false
    private(set) var available = false
    private(set) var lastError = ""
    /// Refresh presentation without consuming Rime state or replaying a commit.
    var currentSnapshot: EngineSnapshot {
        .init(preedit: rawSnapshot.preedit, candidates: rawSnapshot.candidates.map(output))
    }
    /// Asleep, it keeps the user dictionary closed and only remembers what is chosen.
    private(set) var isAsleep: Bool
    private var chosenAsleep: (() -> Bool)?
    /// The keyboard starts with the engine `asleep` and wakes it when it shows. iOS also loads the keyboard where
    /// another one is in use, does not say when it is done with it, and ends a process that it suspends with the
    /// user dictionary open (`0xdead10cc`).
    init(asleep: Bool = false) {
        isAsleep = asleep
        // Imported learned words stay on disk even if no imported scheme is selected again.
        try? Self.excludeImportedUserDataFromBackup()
        if !asleep { _ = configureBuiltIn() }
    }
    /// Opens what was chosen in the meantime. False when that fails; choosing it again then says why.
    @discardableResult func wake() -> Bool {
        isAsleep = false
        defer { chosenAsleep = nil }
        return chosenAsleep?() ?? true
    }
    private func choose(_ open: @escaping () -> Bool) -> Bool {
        rawSnapshot = .init(); candidateReadings = []; provenance.reset(); lastError = ""
        guard isAsleep else { return open() }
        chosenAsleep = open; available = true
        return true
    }
    private static var applicationSupport: URL { FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0] }
    /// Imported schemes learn into `RimeImported/<package>`, apart from the built-in RimeUser.
    /// Marking the parent keeps every package out of device backups at once: directories from
    /// versions that never set the flag, and learned words kept after their package was deleted.
    static func excludeImportedUserDataFromBackup(in base: URL = MobileEngine.applicationSupport) throws {
        var root = base.appendingPathComponent("RimeImported", isDirectory: true)
        var values = URLResourceValues(); values.isExcludedFromBackup = true
        try root.setResourceValues(values)
    }
    /// The directory handed to Rime for one package, prepared on every selection because it
    /// may already exist without the flag. Throws rather than return one that is backed up.
    static func importedUserDirectory(packageID: String, in base: URL = MobileEngine.applicationSupport) throws -> URL {
        var user = base.appendingPathComponent("RimeImported/\(packageID)", isDirectory: true)
        try FileManager.default.createDirectory(at: user, withIntermediateDirectories: true, attributes: [.protectionKey: FileProtectionType.completeUntilFirstUserAuthentication])
        var values = URLResourceValues(); values.isExcludedFromBackup = true
        try user.setResourceValues(values)
        try excludeImportedUserDataFromBackup(in: base)
        return user
    }
    private func configureBuiltIn() -> Bool {
        guard let resources = Bundle.main.url(forResource: "EngineData", withExtension: nil),
              FileManager.default.fileExists(atPath: resources.appendingPathComponent("build/rimes_pinyin.schema.yaml").path) else { return false }
        if resourceIdentity == "builtin", bridge != nil { return true }
        var user = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0].appendingPathComponent("RimeUser", isDirectory: true)
        do {
            try FileManager.default.createDirectory(at: user, withIntermediateDirectories: true, attributes: [.protectionKey: FileProtectionType.completeUntilFirstUserAuthentication])
            var values = URLResourceValues(); values.isExcludedFromBackup = true; try user.setResourceValues(values)
            bridge = RimeMobile(resources: resources.path, userDirectory: user.path)
            available = bridge != nil
            resourceIdentity = "builtin"
        } catch { available = false }
        return available
    }
    func select(schema: String) -> Bool { choose { [unowned self] in open(schema: schema) } }
    private func open(schema: String) -> Bool {
        available = configureBuiltIn() && (bridge?.selectSchema(schema) ?? false)
        if available { bridge?.setInputOptions((mobileInputHabitsStore().load().schemes["builtin:" + schema] ?? [:]).mapValues { NSNumber(value: $0) }) }
        if !available { lastError = bridge?.lastError ?? "输入引擎不可用" }
        return available
    }
    func selectImported(_ selection: RimeSchemeSelection, store: RimeSchemeStore = .init(), schemaID: String? = nil) -> Bool {
        // A package that was deleted is known without opening anything.
        if isAsleep && store.resolve(selection) == nil { return false }
        return choose { [unowned self] in openImported(selection, store: store, schemaID: schemaID) }
    }
    private func openImported(_ selection: RimeSchemeSelection, store: RimeSchemeStore, schemaID: String?) -> Bool {
        guard let resolved = store.resolve(selection) else { bridge = nil; resourceIdentity = nil; available = false; return false }
        do {
            // As with RimeUser, a scheme whose learned words cannot be kept out of backups does not load.
            let user = try Self.importedUserDirectory(packageID: selection.packageID)
            if resourceIdentity != resolved.resources.path || bridge == nil {
                bridge = RimeMobile(resources: resolved.resources.path, userDirectory: user.path)
                resourceIdentity = resolved.resources.path
            }
        } catch { bridge = nil; resourceIdentity = nil }
        let selectedSchema = schemaID ?? selection.schemaID
        // Layout variants are restricted to deployed, dictionary-matched
        // siblings from this package, including its compiled dependencies.
        if selectedSchema != selection.schemaID {
            let layouts = store.keyboardLayouts(for: selection)
            guard selectedSchema == layouts?.qwertySchemaID || selectedSchema == layouts?.nineKeySchemaID else {
                available = false; lastError = "方案包未提供此键位布局"; return false
            }
        }
        available = bridge?.selectSchema(selectedSchema) ?? false
        if available { bridge?.setInputOptions((mobileInputHabitsStore().load().schemes[selection.packageID + ":" + selectedSchema] ?? [:]).mapValues { NSNumber(value: $0) }) }
        if !available { lastError = bridge?.lastError ?? "导入方案无法加载" }
        return available
    }
    func process(key: Int32) -> EngineSnapshot { wake(); return snapshot(bridge?.processKey(key)) }
    func handledKey(_ key: Int32, generatedSeparator: Bool = false) -> (EngineSnapshot, Bool) {
        // A key means that the keyboard shows, whatever it was told.
        wake()
        let before = rawInput, caret = Int(bridge?.inputCaret ?? 0)
        let value = bridge?.processKey(key)
        let state = snapshot(value)
        if generatedSeparator, key == 39, caret <= before.utf8.count {
            let expected = String(before.prefix(caret)) + "'" + String(before.dropFirst(caret))
            if rawInput == expected { provenance.update(rawInput, generatedSeparatorAt: caret) }
        }
        return (state, value?["handled"] as? Bool ?? false)
    }
    func candidate(_ index: Int) -> EngineSnapshot { snapshot(bridge?.selectCandidate(UInt(index))) }
    func clear() { bridge?.clear(); rawSnapshot = .init(); candidateReadings = []; provenance.reset() }
    /// Closes the user dictionary and goes to sleep.
    func suspend() {
        isAsleep = true
        bridge?.suspend()
        rawSnapshot = .init(); candidateReadings = []; provenance.reset(); lastError = ""
    }
    private func snapshot(_ value: [AnyHashable: Any]?) -> EngineSnapshot {
        lastError = value?["error"] as? String ?? ""
        candidateReadings = value?["readings"] as? [String] ?? []
        provenance.update(rawInput)
        rawSnapshot = .init(preedit: value?["preedit"] as? String ?? "", candidates: value?["candidates"] as? [String] ?? [], commit: value?["commit"] as? String ?? "")
        return .init(preedit: rawSnapshot.preedit, candidates: rawSnapshot.candidates.map(output), commit: output(rawSnapshot.commit))
    }
    private func output(_ text: String) -> String {
        // Keep native candidate indices and learning intact. Foundation's local
        // ICU transform projects both the candidates and their committed text.
        guard traditional, !text.isEmpty else { return text }
        return text.applyingTransform(StringTransform("Hans-Hant"), reverse: false) ?? text
    }
}
