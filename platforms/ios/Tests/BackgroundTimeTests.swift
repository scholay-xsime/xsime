import RimesCore
import XCTest
@testable import RIMES

/// The app and the keyboard ask the system for time in different ways. Both have to hand the work's
/// answer on and give the time back, however the work ends.
@MainActor final class BackgroundTimeTests: XCTestCase {
    private struct Trouble: Error, Equatable {}

    func testBothWaysHandTheAnswerOnAndGiveTheTimeBack() async throws {
        for time in [BackgroundTime.app, .keyboard] {
            // More than one at a time, as when a refresh runs inside another piece of work.
            let answer = try await time.run("Outer") { try await time.run("Inner") { 7 } + 1 }
            XCTAssertEqual(answer, 8)
            do {
                _ = try await time.run("Failing") { () async throws -> Int in throw Trouble() }
                XCTFail("an error was swallowed")
            } catch { XCTAssertEqual(error as? Trouble, Trouble()) }
        }
    }

    func testTheCallersCancellationReachesTheWork() async throws {
        for time in [BackgroundTime.app, .keyboard] {
            let work = Task { try await time.run("Cancelled") { try await Task.sleep(for: .seconds(60)) } }
            work.cancel()
            do { try await work.value; XCTFail("it slept on") } catch { XCTAssertTrue(error is CancellationError, "\(error)") }
        }
    }
}
