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

    func testExplicitRestoreRepairsCorruptAndOldReceiptsWithoutEnabling() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("PluginRepair-\(UUID())")
        defer { try? FileManager.default.removeItem(at: root) }
        let packages = root.appendingPathComponent("packages")
        let store = OfficialPluginStore(root: packages, platform: "ios", hostVersion: "1.1.0", catalog: try .bundled())
        try store.bootstrap()
        let userFile = root.appendingPathComponent("private-document.txt")
        try Data("preserved".utf8).write(to: userFile)
        let id = "builtin.apple-translation"
        let receipt = packages.appendingPathComponent(id + ".state.json")
        for obsolete in [false, true] {
            try store.setEnabled(true, id: id)
            let old = try XCTUnwrap(store.state(id))
            if obsolete {
                var json = try XCTUnwrap(JSONSerialization.jsonObject(with: Data(contentsOf: receipt)) as? [String: Any])
                json["sha256"] = String(repeating: "0", count: 64)
                try JSONSerialization.data(withJSONObject: json).write(to: receipt)
            } else { try Data("corrupt receipt".utf8).write(to: receipt) }
            XCTAssertNil(store.state(id))
            XCTAssertFalse(store.isEnabled(legacyID: "apple.translation"))
            try MobileOfficialPlugins.install(id, in: store)
            let repaired = try XCTUnwrap(store.state(id))
            XCTAssertTrue(repaired.installed); XCTAssertFalse(repaired.enabled)
            XCTAssertNotEqual(repaired.installationID, old.installationID)
            let entry = try XCTUnwrap(store.entries.first { $0.id == id })
            XCTAssertThrowsError(try store.install(OfficialPluginCatalog.bundledData(entry), id: id, expectedState: old))
            XCTAssertEqual(try String(contentsOf: userFile), "preserved")
        }
    }
}
