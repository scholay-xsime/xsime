import XCTest
import UIKit
import RimesCore
@testable import RIMES

/// #184 measurement harness, skipped unless `TEST_RUNNER_RIMES_LATENCY=1` is set for `xcodebuild test`.
/// One keystroke is the press and release on the key surface, the engine and `render()`, the
/// keyboard's layout pass and drawing the key surface: everything up to the CA commit.
/// Uses only development hooks that also exist before the #184 change, so it measures both sides.
@MainActor final class KeystrokeLatencyTests: XCTestCase {
    func testKeystrokeLatencyReport() throws {
        try XCTSkipUnless(ProcessInfo.processInfo.environment["RIMES_LATENCY"] == "1", "Set TEST_RUNNER_RIMES_LATENCY=1 to measure")
        var report: [String: Any] = [:]
        for layout in [OrdinaryKeyboardLayout.qwerty, .nineKey] {
            let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 390, height: 844))
            let parent = UIViewController(); window.rootViewController = parent; window.makeKeyAndVisible()
            defer { window.isHidden = true }
            let keyboard = KeyboardViewController(); keyboard.layoutNeedsInputModeSwitchKey = false
            keyboard.loadViewIfNeeded(); keyboard.developmentResetPreferences()
            parent.addChild(keyboard); parent.view.addSubview(keyboard.view); keyboard.didMove(toParent: parent)
            parent.view.layoutIfNeeded()
            keyboard.developmentOrdinaryAppearance(layout: layout); keyboard.developmentChoose(.pinyin)
            window.layoutIfNeeded()
            let surface = keyboard.layoutViews.keys
            let word = layout == .nineKey ? ["6", "4", "4", "2", "6"] : ["n", "i", "h", "a", "o"]
            // Per phase: gesture (press, release, engine, render), layout, display, commit.
            var phases = [Double](repeating: 0, count: 4)
            func stroke(_ key: String) -> Double {
                let clock = { ProcessInfo.processInfo.systemUptime }
                let start = clock()
                surface.developmentOrdinaryGesture(key: key, duration: 0.05, dy: 0)
                let typed = clock()
                window.layoutIfNeeded()
                let laidOut = clock()
                surface.layer.displayIfNeeded()
                keyboard.view.layer.displayIfNeeded()
                let drawn = clock()
                CATransaction.flush()
                let end = clock()
                for (i, span) in [typed - start, laidOut - typed, drawn - laidOut, end - drawn].enumerated() { phases[i] += span * 1000 }
                return (end - start) * 1000
            }
            for key in word { _ = stroke(key) }
            keyboard.developmentEnter(); window.layoutIfNeeded()
            phases = [Double](repeating: 0, count: 4)
            var samples: [Double] = []
            // RIMES_LATENCY_ROUNDS lengthens a run so a sampling profiler can attach mid-way.
            let rounds = Int(ProcessInfo.processInfo.environment["RIMES_LATENCY_ROUNDS"] ?? "") ?? 60
            for _ in 0..<rounds {
                for key in word { samples.append(stroke(key)) }
                keyboard.developmentEnter(); window.layoutIfNeeded()
            }
            let sorted = samples.sorted()
            func percentile(_ p: Double) -> Double { sorted[min(sorted.count - 1, Int((Double(sorted.count) * p).rounded(.up)) - 1)] }
            let mean = samples.reduce(0, +) / Double(samples.count)
            let split = phases.map { $0 / Double(samples.count) }
            report["\(layout)"] = ["count": samples.count, "mean": mean, "p50": percentile(0.5), "p95": percentile(0.95), "max": sorted.last ?? 0,
                                   "gesture": split[0], "layout": split[1], "display": split[2], "commit": split[3]]
            func ms(_ value: Double) -> String { String(format: "%.3f", value) }
            print("KEYSTROKE_LATENCY \(layout) n=\(samples.count) mean=\(ms(mean)) p50=\(ms(percentile(0.5))) p95=\(ms(percentile(0.95))) ms; gesture=\(ms(split[0])) layout=\(ms(split[1])) display=\(ms(split[2])) commit=\(ms(split[3]))")
        }
        let data = try JSONSerialization.data(withJSONObject: report, options: [.prettyPrinted, .sortedKeys])
        let attachment = XCTAttachment(data: data, uniformTypeIdentifier: "public.json"); attachment.name = "keystroke-latency"; attachment.lifetime = .keepAlways; add(attachment)
    }
}
