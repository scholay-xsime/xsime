import RimesCore
import XCTest
@testable import RIMES

final class MobileSyncedSettingsTests: XCTestCase {
    private var root: URL!
    private var settings: MobileSyncedSettings { MobileSyncedSettings(root: root) }
    private var habits: InputHabitsStore { InputHabitsStore(root: root) }
    private var choices: TranslationChoiceStore { TranslationChoiceStore(root: root) }

    override func setUp() { root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true) }
    override func tearDown() { try? FileManager.default.removeItem(at: root) }

    func testEverythingThatSyncsIsThereAndNothingElse() async throws {
        let values = try await settings.values()
        XCTAssertEqual(Set(values.keys), SyncedSettings.names)
        // Nobody has chosen anything: the scheme decides, and translation is as it comes.
        XCTAssertEqual(values["habit/wubi86/full_shape"], .standard)
        XCTAssertEqual(values["translation/languages"], .text("zh-Hans>en"))
        XCTAssertEqual(values["translation/speak"], .flag(false))
    }

    func testHabitsOfTheOwnSchemesOnly() async throws {
        try habits.set(true, schema: "builtin:rimes_wubi", option: "rimes_wubi_fifth_code")
        try habits.set(false, schema: "builtin:lingxi_wubi", option: "ascii_punct")
        try habits.set(true, schema: "package:rimes_wubi", option: "full_shape")
        try habits.set(true, schema: "builtin:rimes_wubi", option: "made_later")
        let values = try await settings.values()
        XCTAssertEqual(values["habit/wubi86/rimes_wubi_fifth_code"], .flag(true))
        XCTAssertEqual(values["habit/lingxi_wubi/ascii_punct"], .flag(false))
        XCTAssertEqual(values["habit/wubi86/full_shape"], .standard)

        try await settings.apply(["habit/wubi86/rimes_wubi_fifth_code": .standard, "habit/wubi86/full_shape": .flag(true)])
        let stored = habits.load()
        XCTAssertNil(stored["builtin:rimes_wubi", "rimes_wubi_fifth_code"])
        XCTAssertEqual(stored["builtin:rimes_wubi", "full_shape"], true)
        // What was not named, and what does not sync, stays.
        XCTAssertEqual(stored["builtin:lingxi_wubi", "ascii_punct"], false)
        XCTAssertEqual(stored["package:rimes_wubi", "full_shape"], true)
        XCTAssertEqual(stored["builtin:rimes_wubi", "made_later"], true)
    }

    func testWhatCannotBeReadIsNotTakenForNothing() async throws {
        try habits.set(true, schema: "builtin:rimes_wubi", option: "full_shape")
        try Data("{".utf8).write(to: habits.file)
        await XCTAssertThrowsErrorAsync(try await self.settings.values())
        try FileManager.default.removeItem(at: habits.file)
        try choices.save(TranslationChoice())
        try Data("{".utf8).write(to: root.appendingPathComponent("translation-choice-v1.json"))
        await XCTAssertThrowsErrorAsync(try await self.settings.values())
    }

    func testAChoiceMadeInTheKeyboardReachesTheApp() async throws {
        var preferences = KeyboardPreferences()
        // Nothing chosen: there is nothing to tell.
        XCTAssertNil(choices.exchange(with: &preferences, applied: nil, canWrite: true))
        XCTAssertFalse(FileManager.default.fileExists(atPath: root.appendingPathComponent("translation-choice-v1.json").path))

        // The system's own names for the two forms of Chinese.
        preferences.sourceLanguage = "zh"; preferences.targetLanguage = "zh-TW"; preferences.speakTranslation = true
        XCTAssertNil(choices.exchange(with: &preferences, applied: nil, canWrite: false))
        var values = try await settings.values()
        XCTAssertEqual(values["translation/languages"], .text("zh-Hans>en"))
        let applied = choices.exchange(with: &preferences, applied: nil, canWrite: true)
        XCTAssertNotNil(applied)
        values = try await settings.values()
        XCTAssertEqual(values["translation/languages"], .text("zh-Hans>zh-Hant"))
        XCTAssertEqual(values["translation/speak"], .flag(true))
        // Told once, and not taken back as somebody else's.
        XCTAssertEqual(choices.exchange(with: &preferences, applied: applied, canWrite: true), applied)
        XCTAssertEqual(preferences.sourceLanguage, "zh")
    }

    func testAChoiceFromAnotherDeviceIsTakenOverOnce() async throws {
        try await settings.apply(["translation/languages": .text("ja>zh-Hant"), "translation/speak": .flag(true)])
        var preferences = KeyboardPreferences()
        // Reading needs no Full Access.
        let applied = choices.exchange(with: &preferences, applied: nil, canWrite: false)
        XCTAssertEqual([preferences.sourceLanguage, preferences.targetLanguage], ["ja", "zh-Hant"])
        XCTAssertTrue(preferences.speakTranslation)
        // What the user chooses in the keyboard afterwards stands.
        preferences.targetLanguage = "ko"
        XCTAssertEqual(choices.exchange(with: &preferences, applied: applied, canWrite: false), applied)
        XCTAssertEqual(preferences.targetLanguage, "ko")
        XCTAssertNotEqual(choices.exchange(with: &preferences, applied: applied, canWrite: true), applied)
        let values = try await settings.values()
        XCTAssertEqual(values["translation/languages"], .text("ja>ko"))
    }

    func testApplyingTheSameChoiceDoesNotDisturbTheKeyboard() async throws {
        let revision = try choices.save(TranslationChoice())
        try await settings.apply(["translation/languages": .text("zh-Hans>en"), "translation/speak": .flag(false)])
        XCTAssertEqual(try choices.read().revision, revision)
    }

    func testOneLanguageTwiceIsNotAPair() async throws {
        var preferences = KeyboardPreferences()
        preferences.targetLanguage = "zh"
        XCTAssertNotNil(choices.exchange(with: &preferences, applied: nil, canWrite: true))
        let values = try await settings.values()
        XCTAssertNil(values["translation/languages"])
        XCTAssertEqual(values["translation/speak"], .flag(false))
    }

    /// The whole way between two devices, with only the service in between made up.
    @MainActor func testASettingChangedOnTheComputerArrivesHere() async throws {
        let theirs = root.appendingPathComponent("computer", isDirectory: true)
        try InputHabitsStore(root: theirs).set(true, schema: "builtin:rimes_wubi", option: "full_shape")
        let demo = DeviceLinkDemo(computerSettings: MobileSyncedSettings(root: theirs), phoneSettings: settings)
        await demo.pair()
        await demo.computer.link.setSync(true)
        await demo.phone.link.setSync(true)
        for _ in 0..<100 where habits.load()["builtin:rimes_wubi", "full_shape"] != true { try await Task.sleep(nanoseconds: 50_000_000) }
        XCTAssertEqual(habits.load()["builtin:rimes_wubi", "full_shape"], true)
    }
}

private func XCTAssertThrowsErrorAsync<T>(_ work: @autoclosure () async throws -> T, file: StaticString = #filePath, line: UInt = #line) async {
    do { _ = try await work(); XCTFail("No error was thrown", file: file, line: line) } catch {}
}
