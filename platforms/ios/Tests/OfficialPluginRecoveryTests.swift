import Foundation
import XCTest
import RimesCore
@testable import RIMES

final class OfficialPluginRecoveryTests: XCTestCase {
    /// The keyboard's AI works after signing in with nothing else to set up, so its plugins are on from the start.
    func testEveryPluginIsOnFromTheStart() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("PluginsAtStart-\(UUID())")
        defer { try? FileManager.default.removeItem(at: root) }
        // The keyboard can be used before the app has been opened once.
        let beforeTheApp = try MobileOfficialPlugins.makeStore(root: root)
        let store = try MobileOfficialPlugins.prepare(root: root)
        XCTAssertEqual(store.entries.count, 6)
        for entry in store.entries {
            let id = try XCTUnwrap(entry.platforms["ios"]?.legacyID)
            XCTAssertTrue(beforeTheApp.isEnabled(legacyID: id), id); XCTAssertTrue(store.isEnabled(legacyID: id), id)
        }
    }

    func testUpdatingFromAnEarlierVersionKeepsWhatTheUserTurnedOff() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("PluginsAfterUpdate-\(UUID())")
        defer { try? FileManager.default.removeItem(at: root) }
        // A new installation of 1.1.0 to 1.2.1 left the AI plugins out until they were downloaded.
        let earlier = OfficialPluginStore(root: root, platform: "ios", hostVersion: "1.2.1", catalog: try .bundled())
        try earlier.bootstrap()
        try earlier.uninstall("builtin.poem")
        try earlier.setEnabled(false, id: "builtin.apple-translation")
        XCTAssertFalse(earlier.isEnabled(legacyID: "ai.ask"))
        let store = try MobileOfficialPlugins.prepare(root: root)
        XCTAssertTrue(store.isEnabled(legacyID: "ai.ask")); XCTAssertTrue(store.isEnabled(legacyID: "ai.polish")); XCTAssertTrue(store.isEnabled(legacyID: "ai.art"))
        XCTAssertFalse(store.isEnabled(legacyID: "ai.poem")); XCTAssertFalse(store.isEnabled(legacyID: "apple.translation"))
        // A removed plugin comes back from the app itself, and stays off until it is turned on.
        try MobileOfficialPlugins.install("builtin.poem", in: store)
        XCTAssertEqual(store.state("builtin.poem")?.installed, true); XCTAssertFalse(store.isEnabled(legacyID: "ai.poem"))
        try store.setEnabled(true, id: "builtin.poem")
        XCTAssertTrue(try MobileOfficialPlugins.prepare(root: root).isEnabled(legacyID: "ai.poem"))
    }

    /// Every plugin in the state an earlier version of the app left it in, with the package that
    /// version came with. Two of the packages have changed since 1.1.5, and more will.
    private func leaveReceiptsOfAnEarlierVersion(in root: URL, _ change: (OfficialPluginStore, String) throws -> Void) throws {
        let earlier = try MobileOfficialPlugins.prepare(root: root)
        for entry in earlier.entries {
            try change(earlier, entry.id)
            let receipt = root.appendingPathComponent(entry.id + ".state.json")
            var json = try XCTUnwrap(JSONSerialization.jsonObject(with: Data(contentsOf: receipt)) as? [String: Any])
            json["sha256"] = String(repeating: "0", count: 64)
            try JSONSerialization.data(withJSONObject: json).write(to: receipt)
        }
    }

    func testAPluginThatWasOnStaysOnWhenAnUpdateBringsANewPackage() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("PluginsStayOn-\(UUID())")
        defer { try? FileManager.default.removeItem(at: root) }
        // Turned off and on again leaves a receipt; so did downloading, with the old package beside it.
        try leaveReceiptsOfAnEarlierVersion(in: root) { store, id in
            if id == "builtin.ask" { try store.install(OfficialPluginCatalog.bundledData(XCTUnwrap(store.entries.first { $0.id == id })), id: id) }
            else { try store.setEnabled(false, id: id) }
            try store.setEnabled(true, id: id)
            try Data("the package of an earlier version".utf8).write(to: root.appendingPathComponent(id + ".json"))
        }
        let store = try MobileOfficialPlugins.prepare(root: root)
        for entry in store.entries {
            XCTAssertTrue(store.isEnabled(legacyID: try XCTUnwrap(entry.platforms["ios"]?.legacyID)), entry.id)
            // What runs is the package in the app, and the permission stays the same while it runs.
            XCTAssertEqual(try store.package(entry.id).version, entry.version)
            XCTAssertEqual(store.state(entry.id), store.state(entry.id))
            XCTAssertEqual(store.state(entry.id)?.sha256, entry.sha256)
        }
        // And it can still be turned off, which then holds.
        try store.setEnabled(false, id: "builtin.ask")
        XCTAssertFalse(try MobileOfficialPlugins.prepare(root: root).isEnabled(legacyID: "ai.ask"))
    }

    func testAPluginThatWasOffOrRemovedStaysThatWayWhenAnUpdateBringsANewPackage() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("PluginsStayOff-\(UUID())")
        defer { try? FileManager.default.removeItem(at: root) }
        let removed: Set = ["builtin.poem", "builtin.fly-chord-learning"]
        try leaveReceiptsOfAnEarlierVersion(in: root) { store, id in
            if removed.contains(id) { try store.uninstall(id) } else { try store.setEnabled(false, id: id) }
        }
        let store = try MobileOfficialPlugins.prepare(root: root)
        for entry in store.entries {
            XCTAssertFalse(store.isEnabled(legacyID: try XCTUnwrap(entry.platforms["ios"]?.legacyID)), entry.id)
            XCTAssertEqual(store.state(entry.id)?.installed, !removed.contains(entry.id), entry.id)
            XCTAssertThrowsError(try store.package(entry.id))
        }
        // Each is one step from being on again, as before the update.
        try store.setEnabled(true, id: "builtin.ask"); XCTAssertTrue(store.isEnabled(legacyID: "ai.ask"))
        try MobileOfficialPlugins.install("builtin.poem", in: store)
        XCTAssertEqual(store.state("builtin.poem")?.installed, true); XCTAssertFalse(store.isEnabled(legacyID: "ai.poem"))
    }

    /// A receipt that cannot be read says nothing of what the user chose, so nothing runs by it.
    func testExplicitRestoreRepairsADamagedReceiptWithoutEnabling() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("PluginRepair-\(UUID())")
        defer { try? FileManager.default.removeItem(at: root) }
        let packages = root.appendingPathComponent("packages")
        let store = OfficialPluginStore(root: packages, platform: "ios", hostVersion: "1.1.0", catalog: try .bundled())
        try store.bootstrap()
        let userFile = root.appendingPathComponent("private-document.txt")
        try Data("preserved".utf8).write(to: userFile)
        let id = "builtin.apple-translation"
        let receipt = packages.appendingPathComponent(id + ".state.json")
        let damaged = ["corrupt receipt", #"{"installed":true,"enabled":true}"#,
                       // Complete, but not anything the app writes.
                       #"{"installationID":"","installed":true,"enabled":true,"bundled":true,"sha256":"\#(String(repeating: "0", count: 64))"}"#,
                       #"{"installationID":"a","installed":false,"enabled":true,"bundled":true,"sha256":"\#(String(repeating: "0", count: 64))"}"#,
                       #"{"installationID":"a","installed":true,"enabled":true,"bundled":true,"sha256":"unknown"}"#]
        for content in damaged {
            try store.setEnabled(true, id: id)
            let old = try XCTUnwrap(store.state(id))
            try Data(content.utf8).write(to: receipt)
            XCTAssertNil(store.state(id), content)
            XCTAssertFalse(store.isEnabled(legacyID: "apple.translation"), content)
            try MobileOfficialPlugins.install(id, in: store)
            try assertRestored(id, in: store, since: old)
            XCTAssertEqual(try String(contentsOf: userFile), "preserved")
        }
    }

    /// Asked for by the user, a plugin with a receipt of an earlier version is put back afresh.
    func testExplicitRestoreReplacesAnOldReceiptWithoutEnabling() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("PluginReplace-\(UUID())")
        defer { try? FileManager.default.removeItem(at: root) }
        let id = "builtin.apple-translation"
        var old: OfficialPluginStore.State?
        try leaveReceiptsOfAnEarlierVersion(in: root) { store, plugin in
            try store.setEnabled(true, id: plugin)
            if plugin == id { old = store.state(id) }
        }
        let store = try MobileOfficialPlugins.prepare(root: root)
        XCTAssertTrue(store.isEnabled(legacyID: "apple.translation"))
        try MobileOfficialPlugins.install(id, in: store)
        try assertRestored(id, in: store, since: XCTUnwrap(old))
    }

    private func assertRestored(_ id: String, in store: OfficialPluginStore, since old: OfficialPluginStore.State) throws {
        let restored = try XCTUnwrap(store.state(id))
        XCTAssertTrue(restored.installed); XCTAssertFalse(restored.enabled)
        XCTAssertNotEqual(restored.installationID, old.installationID)
        // Something begun before that cannot put its own state back.
        let entry = try XCTUnwrap(store.entries.first { $0.id == id })
        XCTAssertThrowsError(try store.install(OfficialPluginCatalog.bundledData(entry), id: id, expectedState: old))
    }
}
