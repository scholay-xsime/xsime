import RimesCore
import XCTest

/// The watch app's questions. The iPhone is a stand-in that answers when the test says so, and
/// the service one in front of `URLSession`.
@MainActor final class WatchAskTests: XCTestCase {
    private func grant(_ token: String) -> WatchAIHandoff.Grant {
        .init(baseURL: "https://svc.test/api/ai/v1", token: token, expiresAt: Date() + 3600,
              model: ServiceAIModelNotice(name: "模型", filing: "Filing-1"))
    }

    /// Waits up to twenty seconds: the first request in a simulator that has just started is slow.
    private func until(_ what: String, _ met: () -> Bool) async throws {
        for _ in 0..<2_000 where !met() { try await Task.sleep(for: .milliseconds(10)) }
        XCTAssertTrue(met(), what)
    }

    func testOneGrantServesSeveralQuestions() async throws {
        let phone = StandInPhone([.success(grant("one"))])
        StandInService.plan([.good, .good])
        let model = AskModel(client: StandInService.client, borrow: phone.grant)
        for question in ["第一句", "第二句"] {
            model.ask(question)
            XCTAssertTrue(model.busy); XCTAssertEqual(model.answer, "")
            try await until("an answer") { !model.busy }
            XCTAssertEqual(model.question, question)
            XCTAssertEqual(model.answer, "好的"); XCTAssertNil(model.problem)
        }
        XCTAssertEqual(model.model?.filing, "Filing-1")
        XCTAssertEqual(phone.asked, 1)
        XCTAssertEqual(StandInService.asked.map(\.token), ["one", "one"])
        XCTAssertEqual(StandInService.asked.last?.body.contains("第二句"), true)
    }

    /// The phone replaces its token now and then, and the one before stops working.
    func testATokenNoLongerTakenIsReplacedOnce() async throws {
        let phone = StandInPhone([.success(grant("old")), .success(grant("new")), .success(grant("newest"))])
        StandInService.plan([.refusal(401, "account_token_invalid"), .good, .refusal(401, "account_token_invalid"), .refusal(401, "account_token_invalid")])
        let model = AskModel(client: StandInService.client, borrow: phone.grant)
        model.ask("第一句")
        try await until("an answer") { !model.busy }
        XCTAssertEqual(model.answer, "好的"); XCTAssertNil(model.problem)
        XCTAssertEqual(StandInService.asked.map(\.token), ["old", "new"])
        // Refused with the phone's current token as well: the sign-in itself has ended.
        model.ask("第二句")
        try await until("a reason") { !model.busy }
        XCTAssertEqual(model.problem, WatchAIHandoff.message(.signedOut, chinese: L("zh", "en") == "zh"))
        XCTAssertEqual(StandInService.asked.map(\.token), ["old", "new", "new", "newest"])
    }

    /// The phone can take long to answer. A question stopped in the meantime is not sent, and
    /// what comes of it is not shown under the next one.
    func testAStoppedQuestionLeavesTheNextOneAlone() async throws {
        for late in [Result<WatchAIHandoff.Grant, Error>.failure(WatchAIHandoff.Refusal.unreachable), .success(grant("late"))] {
            let phone = StandInPhone()
            StandInService.plan([.good])
            let model = AskModel(client: StandInService.client, borrow: phone.grant)
            model.ask("第一句")
            try await until("the phone is asked") { phone.asked == 1 }
            model.cancel()
            XCTAssertFalse(model.busy)
            model.ask("第二句")
            try await until("the phone is asked again") { phone.asked == 2 }
            phone.answer(late)
            try await Task.sleep(for: .milliseconds(100))
            XCTAssertTrue(model.busy); XCTAssertNil(model.problem); XCTAssertEqual(model.answer, "")
            XCTAssertEqual(StandInService.asked.count, 0)
            phone.answer(.success(grant("new")))
            try await until("an answer") { !model.busy }
            XCTAssertEqual(model.question, "第二句"); XCTAssertEqual(model.answer, "好的"); XCTAssertNil(model.problem)
            XCTAssertEqual(StandInService.asked.map(\.token), ["new"])
            XCTAssertEqual(StandInService.asked.last?.body.contains("第二句"), true)
        }
    }

    func testWordsTheReviewStoppedAreTakenBack() async throws {
        let phone = StandInPhone([.success(grant("one"))])
        StandInService.plan([.init(events: [StandInService.words, #"{"type":"error","error":{"type":"invalid_request_error","code":"ai_content_refused","message":"no"}}"#]), .good])
        let model = AskModel(client: StandInService.client, borrow: phone.grant)
        var shown: [String] = []
        let watching = model.$answer.sink { shown.append($0) }
        defer { watching.cancel() }
        model.ask("第一句")
        try await until("a refusal") { !model.busy }
        XCTAssertTrue(shown.contains("好的"), "nothing was shown before")
        XCTAssertEqual(model.answer, ""); XCTAssertNotNil(model.problem); XCTAssertFalse(model.canAskAgain)
        model.ask("第二句")
        try await until("an answer") { !model.busy }
        XCTAssertEqual(model.answer, "好的"); XCTAssertNil(model.problem); XCTAssertTrue(model.canAskAgain)
    }

    func testSaysWhyThePhoneGivesNoGrant() async throws {
        for refusal in [WatchAIHandoff.Refusal.noAI, .signedOut, .locked, .unreachable, .failed] {
            let phone = StandInPhone([.failure(refusal), .success(grant("one"))])
            StandInService.plan([.good])
            let model = AskModel(client: StandInService.client, borrow: phone.grant)
            model.ask("第一句")
            try await until("a reason") { !model.busy }
            XCTAssertEqual(model.problem, WatchAIHandoff.message(refusal, chinese: L("zh", "en") == "zh"))
            XCTAssertTrue(model.canAskAgain); XCTAssertEqual(StandInService.asked.count, 0)
            // Once that is settled on the phone, the question need not be spoken again.
            model.again()
            try await until("an answer") { !model.busy }
            XCTAssertEqual(model.answer, "好的"); XCTAssertNil(model.problem)
        }
    }
}

/// Gives the planned grants at once. Without one left, the watch waits until the test answers.
@MainActor private final class StandInPhone {
    private(set) var asked = 0
    private var planned: [Result<WatchAIHandoff.Grant, Error>]
    private var waiting: [CheckedContinuation<WatchAIHandoff.Grant, Error>] = []

    init(_ planned: [Result<WatchAIHandoff.Grant, Error>] = []) { self.planned = planned }
    func grant() async throws -> WatchAIHandoff.Grant {
        asked += 1
        if !planned.isEmpty { return try planned.removeFirst().get() }
        return try await withCheckedThrowingContinuation { waiting.append($0) }
    }
    func answer(_ result: Result<WatchAIHandoff.Grant, Error>) { waiting.removeFirst().resume(with: result) }
}

/// Gives one planned answer after another and keeps what it was asked.
private final class StandInService: URLProtocol {
    struct Answer {
        var status = 200, events: [String]
        static let good = Answer(events: [words, #"{"type":"message_delta","delta":{"stop_reason":"end_turn"}}"#, #"{"type":"message_stop"}"#])
        static func refusal(_ status: Int, _ code: String) -> Answer {
            Answer(status: status, events: [#"{"type":"error","error":{"type":"authentication_error","code":"\#(code)","message":"no"}}"#])
        }
    }
    static let words = #"{"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":"好的"}}"#
    private static let lock = NSLock()
    nonisolated(unsafe) private static var planned: [Answer] = []
    nonisolated(unsafe) private static var requests: [(token: String, body: String)] = []
    static func plan(_ answers: [Answer]) { lock.withLock { planned = answers; requests = [] } }
    static var asked: [(token: String, body: String)] { lock.withLock { requests } }
    static var client: AIClient {
        AIClient(configuration: {
            let configuration = URLSessionConfiguration.ephemeral
            configuration.protocolClasses = [StandInService.self]
            return configuration
        })
    }

    override class func canInit(with request: URLRequest) -> Bool { true }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }
    override func stopLoading() {}
    override func startLoading() {
        var body = request.httpBody ?? Data()
        if let stream = request.httpBodyStream {
            stream.open(); defer { stream.close() }
            var bytes = [UInt8](repeating: 0, count: 4096)
            while case let count = stream.read(&bytes, maxLength: bytes.count), count > 0 { body.append(contentsOf: bytes[..<count]) }
        }
        let token = request.value(forHTTPHeaderField: "Authorization")?.replacingOccurrences(of: "Bearer ", with: "") ?? ""
        let answer = Self.lock.withLock { () -> Answer in
            Self.requests.append((token, String(decoding: body, as: UTF8.self)))
            return Self.planned.isEmpty ? Answer(status: 500, events: []) : Self.planned.removeFirst()
        }
        // A refusal is one JSON object; an answer comes as a stream of events.
        let text = answer.status == 200 ? answer.events.map { "data: \($0)\n\n" }.joined() : answer.events.joined()
        client?.urlProtocol(self, didReceive: HTTPURLResponse(url: request.url!, statusCode: answer.status, httpVersion: nil, headerFields: nil)!, cacheStoragePolicy: .notAllowed)
        client?.urlProtocol(self, didLoad: Data(text.utf8))
        client?.urlProtocolDidFinishLoading(self)
    }
}
