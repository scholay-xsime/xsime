import Foundation
import RimesCore

/// The app owns writes in the shared container. The keyboard reads receipts and
/// rechecks authorization before publishing or inserting plugin output.
///
/// Every package for the iPhone is in the app, so all of them are there from the start and none
/// is downloaded: once someone has signed in, 犀术AI has to work in the keyboard with nothing
/// else to set up. A plugin the user turned off or removed has a receipt and stays that way.
enum MobileOfficialPlugins {
    static func makeStore(root: URL = ConfigurationStore().pluginRoot) throws -> OfficialPluginStore {
        OfficialPluginStore(root: root, platform: "ios",
            hostVersion: Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "1.1.0",
            catalog: try .bundled(), legacyProfile: true)
    }

    /// Called by the app when it starts. Up to 1.2.1 a new installation recorded that the AI
    /// plugins were not there until they had been downloaded; that record is brought up to date.
    @discardableResult static func prepare(root: URL = ConfigurationStore().pluginRoot) throws -> OfficialPluginStore {
        let store = try makeStore(root: root)
        try store.bootstrap()
        let record = root.appendingPathComponent("migration.json")
        if let data = try? Data(contentsOf: record), (try? JSONDecoder().decode([String: Bool].self, from: data)) == ["legacy": false] {
            try JSONEncoder().encode(["legacy": true]).write(to: record, options: .atomic)
        }
        return store
    }

    /// Puts back a plugin that was removed, from the package in the app. It is off until the user
    /// turns it on. An unreadable or obsolete receipt is revoked first.
    static func install(_ id: String, in store: OfficialPluginStore) throws {
        guard let entry = store.entries.first(where: { $0.id == id }) else { throw OfficialPluginStateError.unavailable }
        if store.state(id) == nil { try store.uninstall(id) }
        try store.install(OfficialPluginCatalog.bundledData(entry), id: id)
    }
}
