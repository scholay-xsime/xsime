import XCTest
import UIKit
import RimesCore
@testable import RIMES

@MainActor final class KeyboardLatencyProbeTests: XCTestCase {
    func testRepeatedPresentationsAndContinuousTyping() async throws {
        var samples = [Double]()
        var survivors: [() -> Bool] = []
        for presentation in 0..<12 {
            let controller = KeyboardViewController()
            controller.layoutNeedsInputModeSwitchKey = false
            controller.loadViewIfNeeded(); controller.developmentResetPreferences()
            controller.developmentChoose(.pinyin)
            let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 852))
            let parent = UIViewController(); window.rootViewController = parent; window.makeKeyAndVisible()
            parent.addChild(controller); parent.view.addSubview(controller.view); controller.didMove(toParent: parent)
            controller.view.frame = CGRect(x: 0, y: 400, width: 393, height: 300)
            controller.beginAppearanceTransition(true, animated: false); controller.endAppearanceTransition(); parent.view.layoutIfNeeded()
            for _ in 0..<25 {
                for key in "nihao" {
                    let start = ProcessInfo.processInfo.systemUptime
                    controller.developmentType(String(key)); window.layoutIfNeeded()
                    samples.append((ProcessInfo.processInfo.systemUptime - start) * 1000)
                    await Task.yield()
                }
                controller.developmentSpaceKey.sendActions(for: .touchUpInside)
                await controller.developmentWaitForDelivery()
            }
            XCTAssertTrue(controller.layoutProxy.native.text.contains("你好"))
            controller.beginAppearanceTransition(false, animated: false); controller.endAppearanceTransition()
            controller.willMove(toParent: nil); controller.view.removeFromSuperview(); controller.removeFromParent()
            window.isHidden = true; window.rootViewController = nil
            survivors.append { [weak controller] in controller != nil }
            print("LATENCY_PRESENTATION \(presentation) livePrevious=\(survivors.filter { $0() }.count)")
        }
        try await Task.sleep(for: .milliseconds(100))
        let ordered = samples.sorted()
        print("LATENCY_PROBE samples=\(ordered.count) p50=\(ordered[ordered.count/2]) p95=\(ordered[ordered.count*95/100]) max=\(ordered.last ?? 0) survivors=\(survivors.filter { $0() }.count)")
        XCTAssertEqual(survivors.filter { $0() }.count, 0)
    }
}

@MainActor final class KeyboardResourceTests: XCTestCase {
    private func animations(in layer: CALayer) -> Int {
        (layer.animationKeys()?.count ?? 0) + (layer.sublayers ?? []).reduce(0) { $0 + animations(in: $1) }
    }
    func testStatusLightStopsWhenHiddenOrDetached() {
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 852))
        let parent = UIViewController(); window.rootViewController = parent; window.makeKeyAndVisible()
        defer { window.isHidden = true }
        let light = StatusLight(frame: CGRect(x: 0, y: 0, width: 32, height: 36))
        parent.view.addSubview(light); light.skin = .kitten; light.set(.streaming)
        XCTAssertGreaterThan(animations(in: light.layer), 0)
        light.isHidden = true
        XCTAssertEqual(animations(in: light.layer), 0, "Hidden status animations must stop immediately.")
        light.set(.waiting)
        XCTAssertEqual(animations(in: light.layer), 0, "State changes must not restart a hidden light.")
        light.isHidden = false
        XCTAssertGreaterThan(animations(in: light.layer), 0)
        light.removeFromSuperview()
        XCTAssertEqual(animations(in: light.layer), 0, "Detachment must stop even when UIKit retains the view.")
        parent.view.addSubview(light)
        XCTAssertGreaterThan(animations(in: light.layer), 0)
    }
    func testClosingBufferAndLosingFocusStopStatusAnimations() throws {
        let controller = KeyboardViewController(); controller.layoutNeedsInputModeSwitchKey = false
        controller.loadViewIfNeeded(); controller.developmentResetPreferences()
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 852))
        window.rootViewController = controller; window.makeKeyAndVisible()
        defer { window.isHidden = true }
        controller.developmentBuffer("合成测试"); controller.developmentSkin(.kitten)
        let light = try XCTUnwrap(controller.layoutViews.buffer.subviews.first { $0 is StatusLight } as? StatusLight)
        XCTAssertGreaterThan(animations(in: light.layer), 0)
        controller.developmentBuffer(nil)
        XCTAssertTrue(light.isHidden)
        XCTAssertEqual(animations(in: light.layer), 0)
        let frame = controller.layoutViews.source.frame
        controller.developmentType("nihao"); window.layoutIfNeeded()
        XCTAssertEqual(controller.layoutViews.source.frame, frame, "Ordinary typing must leave hidden Buffer geometry alone.")
        controller.developmentBuffer("合成测试")
        XCTAssertGreaterThan(animations(in: light.layer), 0)
        controller.developmentHostResigned()
        XCTAssertTrue(light.isHidden)
        XCTAssertEqual(animations(in: light.layer), 0)
        controller.developmentResume()
        XCTAssertFalse(light.isHidden)
        XCTAssertGreaterThan(animations(in: light.layer), 0)
    }
    func testZeroAndAccessoryOnlyLinesHaveEmptyMasksAndRecover() throws {
        let line = SingleLineTextView()
        line.text = "合成测试"; line.caretLocation = 2
        let canvas = try XCTUnwrap(line.subviews.first { $0.layer.mask is CAShapeLayer })
        let mask = try XCTUnwrap(canvas.layer.mask as? CAShapeLayer)
        for size in [CGSize.zero, CGSize(width: 4, height: 36), CGSize(width: 100, height: 4), CGSize(width: 44, height: 36)] {
            line.trailingAccessoryWidth = size.width == 44 ? 44 : 0
            line.frame = CGRect(origin: .zero, size: size)
            line.setNeedsLayout(); line.layoutIfNeeded()
            XCTAssertEqual(mask.path?.isEmpty, true)
        }
        line.trailingAccessoryWidth = 44
        line.frame = CGRect(x: 0, y: 0, width: 220, height: 36)
        line.setNeedsLayout(); line.layoutIfNeeded()
        XCTAssertEqual(mask.path?.isEmpty, false)
        XCTAssertEqual(line.text, "合成测试")
        XCTAssertEqual(line.caretLocation, 2)
        XCTAssertTrue(try XCTUnwrap(mask.path).boundingBox.width.isFinite)
    }
}

/// iOS ends a process that it suspends with the user dictionary open (`0xdead10cc`).
@MainActor final class KeyboardUserDictionaryTests: XCTestCase {
    /// Leaves it to the test when the keyboard shows.
    private final class Host: UIViewController {
        override var shouldAutomaticallyForwardAppearanceMethods: Bool { false }
    }
    private var open: [String] { RimeMobile.openDatabases().map { ($0 as NSString).lastPathComponent } }

    override func setUpWithError() throws {
        // An earlier test's keyboard may still have it open. Checking schemes closes everything.
        let empty = FileManager.default.temporaryDirectory.appendingPathComponent("no-schemes-\(UUID())")
        try FileManager.default.createDirectory(at: empty, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: empty) }
        _ = RimeMobile.validateResources(empty.path, schemaIDs: [])
        XCTAssertEqual(open, [])
    }

    func testItIsOpenOnlyWhileTheKeyboardShows() {
        let controller = KeyboardViewController(); controller.layoutNeedsInputModeSwitchKey = false
        controller.loadViewIfNeeded(); controller.developmentResetPreferences()
        XCTAssertEqual(open, [], "iOS also loads the keyboard where another one is in use.")
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 852)), parent = Host()
        window.rootViewController = parent; window.makeKeyAndVisible()
        defer { window.isHidden = true }
        parent.addChild(controller); parent.view.addSubview(controller.view); controller.didMove(toParent: parent)
        controller.developmentResume()
        XCTAssertEqual(open, [], "An app becomes active with the keyboard hidden.")

        controller.beginAppearanceTransition(true, animated: false); controller.endAppearanceTransition()
        XCTAssertEqual(open, ["pinyin_simp.userdb"])
        controller.developmentType("nihao")
        XCTAssertEqual(controller.developmentRaw, "nihao")
        controller.developmentHostResigned()
        XCTAssertEqual(open, [], "A system alert or Notification Center covers the app.")
        controller.developmentResume()
        XCTAssertEqual(open, ["pinyin_simp.userdb"])
        controller.beginAppearanceTransition(false, animated: false); controller.endAppearanceTransition()
        XCTAssertEqual(open, [])
        controller.developmentResume()
        XCTAssertEqual(open, [])
        controller.developmentType("n")
        XCTAssertEqual(controller.developmentRaw, "n", "A key means that the keyboard shows after all.")
        controller.developmentHostResigned()
        XCTAssertEqual(open, [])
    }

    func testItClosesWhenTheTimeIsUpAndTypingGoesOn() throws {
        var activities: [(Bool) -> Void] = []
        RimeMobile.developmentTime = { activities.append($0) }
        defer { RimeMobile.developmentTime = nil }
        let engine = MobileEngine(asleep: true)
        XCTAssertTrue(engine.select(schema: "rimes_pinyin"))
        XCTAssertEqual(activities.count, 0)
        XCTAssertTrue(engine.wake())
        XCTAssertEqual(activities.count, 1)
        activities[0](true)
        XCTAssertEqual(open, ["pinyin_simp.userdb"], "No time to be had: the keyboard closes it when it goes away.")

        let first = expectation(description: "The time is given back when it is up.")
        DispatchQueue.global().async { [activity = activities[0]] in activity(false); first.fulfill() }
        for _ in 0..<300 where !open.isEmpty { activities[0](true); usleep(10_000) }
        XCTAssertEqual(open, [])
        wait(for: [first], timeout: 5)

        for key in "nihao".unicodeScalars { _ = engine.process(key: Int32(key.value)) }
        XCTAssertTrue(engine.currentSnapshot.candidates.contains("你好"))
        XCTAssertEqual(open, ["pinyin_simp.userdb"])
        XCTAssertEqual(activities.count, 2)
        activities[0](true)
        XCTAssertEqual(open, ["pinyin_simp.userdb"], "That time is long over.")
        let second = expectation(description: "The time is given back when it closes.")
        DispatchQueue.global().async { [activity = activities[1]] in activity(false); second.fulfill() }
        engine.suspend()
        XCTAssertEqual(open, [])
        wait(for: [second], timeout: 5)
    }
}
