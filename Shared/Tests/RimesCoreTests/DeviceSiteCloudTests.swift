import XCTest
#if canImport(FoundationNetworking)
import FoundationNetworking
#endif
@testable import RimesCore

private final class SessionStore: ServiceSecretStore, @unchecked Sendable {
    private let lock = NSLock()
    private var items: [String: Data] = [:]
    func read(_ key: String) throws -> Data? { lock.lock(); defer { lock.unlock() }; return items[key] }
    func write(_ data: Data, key: String) throws { lock.lock(); defer { lock.unlock() }; items[key] = data }
    func delete(_ key: String) throws { lock.lock(); defer { lock.unlock() }; items[key] = nil }
}

/// A site that takes and answers what the Center's contract (`rssd/SITE-SERVICES.md`: Devices,
/// Notifications, The device relay, Storage) says, and nothing else, over the service in memory.
private final class ContractSite: ServiceTransport, DeviceStreamTransport, @unchecked Sendable {
    struct Refusal { var status: Int, code: String, extra: [String: Any] = [:] }

    let cloud: MemoryDeviceCloud
    private let lock = NSLock()
    private var connections: [String: MemoryDeviceConnection] = [:]
    private var refusals: [Refusal] = []
    private var raw: (status: Int, body: Data)?
    private var answers: [String: [String: Any]] = [:]
    private var ending: String?
    private var lines: [String]?
    /// What `changes` hands out in place of the last page, once.
    private var brokenPage: [String: Any]?
    private var expiresCursor = false
    private(set) var problems: [String] = []
    private(set) var paths: [String] = []

    init(_ cloud: MemoryDeviceCloud) { self.cloud = cloud }

    private func with<T>(_ work: () -> T) -> T { lock.lock(); defer { lock.unlock() }; return work() }
    private func complain(_ text: String) { with { problems.append(text) } }

    /// Refuses the next request with this.
    func refuse(_ status: Int, _ code: String, _ extra: [String: Any] = [:]) { with { refusals.append(.init(status: status, code: code, extra: extra)) } }
    /// Answers the next request with this, whatever it was.
    func answerNext(_ status: Int, _ body: String) { with { raw = (status, Data(body.utf8)) } }
    /// Answers this path so from now on.
    func answer(_ path: String, _ json: [String: Any]) { with { answers[path] = json } }
    /// Why every sign-in here is over, as a refresh says it.
    func endSignIns(because reason: String) { with { ending = reason } }
    /// Ends the next list of objects with this in place of its last page.
    func breakNextList(with page: [String: Any]) { with { brokenPage = page } }
    /// Refuses to go on with the next list of objects, once.
    func expireNextCursor() { with { expiresCursor = true } }
    /// What the next stream says, and then ends.
    func say(_ text: [String]) { with { lines = text } }

    func signIn(token: String = "at-" + UUID().uuidString) -> (cloud: SiteDeviceCloud, session: UUID, store: SessionStore) {
        let connection = cloud.signIn(), store = SessionStore()
        with { connections[token] = connection }
        let membership = ServiceMembership(plan: "member", entitlements: ["ai", "relay", "sync"])
        let credentials = ServiceCredentials(address: "https://site.example", email: "a@example.test", accessToken: token, accessExpiresAt: Date() + 3_600,
                                             refreshToken: "rt-" + token, identities: nil, membership: membership)
        try! store.write(JSONEncoder().encode(credentials), key: "site-credentials")
        return (SiteDeviceCloud(account: ServiceAccount(store: store, transport: self), stream: self), connection.session, store)
    }

    // MARK: Requests

    private func connection(_ request: URLRequest) -> MemoryDeviceConnection? {
        guard let header = request.value(forHTTPHeaderField: "Authorization"), header.hasPrefix("Bearer ") else { return nil }
        return with { connections[String(header.dropFirst(7))] }
    }

    private func reply(_ request: URLRequest, _ status: Int, _ json: [String: Any]) -> (Data, HTTPURLResponse) {
        (try! JSONSerialization.data(withJSONObject: json), HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: nil, headerFields: nil)!)
    }

    private func refusal(_ error: Error, storage: Bool) throws -> Refusal {
        switch error as? DeviceCloudError {
        case .offline: throw URLError(.notConnectedToInternet)
        case .signedOut: return .init(status: 401, code: "account_token_invalid")
        case .notRegistered: return .init(status: 409, code: "relay_device_required")
        case .deviceBound: return .init(status: 409, code: "account_device_bound")
        case .staleRecord(let sequence): return .init(status: 409, code: "account_device_stale", extra: ["seq": String(sequence)])
        case .membership: return .init(status: 403, code: storage ? "storage_membership_required" : "relay_membership_required")
        case .unknownRecipient: return .init(status: 404, code: "relay_recipient_unknown")
        case .recipientFull: return .init(status: 409, code: "relay_inbox_full")
        case .tooLarge: return .init(status: 413, code: "relay_too_large")
        case .expired: return .init(status: 400, code: "relay_invalid_request")
        case .epochChanged: return .init(status: 409, code: "storage_epoch_changed", extra: ["epoch": 2])
        case .other(let code): return .init(status: 400, code: code)
        default: throw error
        }
    }

    func send(_ request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        let path = request.url!.path
        with { paths.append(request.httpMethod! + " " + path) }
        if let raw = with({ () -> (status: Int, body: Data)? in defer { raw = nil }; return raw }) {
            return (raw.body, HTTPURLResponse(url: request.url!, statusCode: raw.status, httpVersion: nil, headerFields: nil)!)
        }
        if let json = with({ answers[path] }) { return reply(request, 200, json) }
        // Tokens are not what is tested here: a refresh ends the sign-in.
        if !path.hasPrefix("/api/relay/"), !path.hasPrefix("/api/storage/"), !path.hasPrefix("/api/account/device") {
            var body = ["code": "account_grant_invalid", "message": "x"]
            body["reason"] = with { ending }
            return reply(request, 401, ["error": body])
        }
        var failure = with { refusals.isEmpty ? nil : refusals.removeFirst() }
        if path == "/api/storage/changes", query(request)["after"] != "0", with({ defer { expiresCursor = false }; return expiresCursor }) {
            failure = .init(status: 410, code: "storage_cursor_expired", extra: ["epoch": 1])
        }
        if failure == nil, request.url!.scheme != "https" { complain("not HTTPS") }
        if failure == nil {
            guard let connection = connection(request) else { return reply(request, 401, ["error": ["code": "account_token_invalid", "message": "x"]]) }
            do {
                return reply(request, 200, try await handle(request, path, connection))
            } catch {
                failure = try refusal(error, storage: path.hasPrefix("/api/storage/"))
            }
        }
        var body: [String: Any] = ["code": failure!.code, "message": "在页面上显示的文字"]
        body.merge(failure!.extra) { $1 }
        return reply(request, failure!.status, ["error": body])
    }

    private func body(_ request: URLRequest, _ fields: Set<String>, optional: Set<String> = []) throws -> [String: Any] {
        guard request.httpMethod == "POST", request.value(forHTTPHeaderField: "Content-Type") == "application/json",
              let json = request.httpBody.flatMap({ try? JSONSerialization.jsonObject(with: $0) }) as? [String: Any], Set(json.keys).subtracting(optional) == fields
        else {
            complain("body of \(request.url!.path)")
            throw DeviceCloudError.other("invalid_request")
        }
        return json
    }

    private func bytes(_ value: Any?, _ what: String) throws -> Data {
        guard let text = value as? String, let data = DeviceBase64.decode(text), !data.isEmpty else {
            complain(what)
            throw DeviceCloudError.other("invalid_request")
        }
        return data
    }

    private static func time(_ date: Date) -> String {
        let formatter = ISO8601DateFormatter()
        formatter.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        return formatter.string(from: date)
    }

    private func query(_ request: URLRequest) -> [String: String] {
        Dictionary(uniqueKeysWithValues: (URLComponents(url: request.url!, resolvingAgainstBaseURL: false)?.queryItems ?? []).map { ($0.name, $0.value ?? "") })
    }

    private func object(_ object: CloudObject) -> [String: Any] {
        ["version": object.version, "deleted": false, "ciphertext": object.bytes.map { DeviceBase64.encode($0) as Any } ?? NSNull(), "updatedAt": Self.time(Date())]
    }

    private func handle(_ request: URLRequest, _ path: String, _ connection: MemoryDeviceConnection) async throws -> [String: Any] {
        switch request.httpMethod! + " " + path {
        case "POST /api/account/device":
            try await connection.register(record: bytes(body(request, ["signedRecord"])["signedRecord"], "signedRecord"))
            return ["device": [String: Any]()]
        case "GET /api/account/devices":
            let list = try await connection.devices()
            return ["account": list.account, "devices": list.devices.map { device -> [String: Any] in
                let record = try! DeviceRecord(signed: device.record)
                return ["deviceId": record.id.text, "signedRecord": DeviceBase64.encode(device.record), "platform": record.platform.rawValue, "name": record.name,
                        "registeredAt": Self.time(Date()), "lastSeenAt": Self.time(device.lastSeen ?? Date()), "current": device.isCurrent]
            }]
        case "POST /api/account/devices/remove":
            guard let device = (try body(request, ["deviceId"])["deviceId"] as? String).flatMap(DeviceID.init(text:)) else { throw DeviceCloudError.other("invalid_request") }
            let isThere = try await connection.devices().devices.contains { (try? DeviceRecord(signed: $0.record))?.id == device }
            try await connection.remove(device)
            // The Center also answers this way when somebody else was quicker. That is no failure.
            return ["removed": isThere]
        case "POST /api/relay/send":
            let json = try body(request, ["to", "id", "ciphertext"], optional: ["expiresAt"]), expires = (json["expiresAt"] as? String).flatMap(ServiceClient.date)
            guard let to = (json["to"] as? String).flatMap(DeviceID.init(text:)), let id = json["id"] as? String, (16...64).contains(id.count),
                  id.allSatisfy({ $0.isASCII && ($0.isLetter || $0.isNumber || $0 == "-" || $0 == "_") }), (json["expiresAt"] == nil) == (expires == nil)
            else {
                complain("send")
                throw DeviceCloudError.other("relay_invalid_request")
            }
            let sent = try bytes(json["ciphertext"], "ciphertext")
            // An envelope says when it is over. A message of a pairing leaves that to the service.
            if sent.starts(with: Data("XSP".utf8)) != (expires == nil) { complain("expiresAt") }
            try await connection.send(sent, id: Data(id.utf8), to: to, expiresAt: expires)
            return ["id": id, "stored": true, "expiresAt": Self.time(expires ?? Date() + 7 * 86_400)]
        case "GET /api/relay/inbox":
            let asked = query(request)
            guard let limit = asked["limit"].flatMap(Int.init), (1...50).contains(limit), asked["after"].map({ Int($0) != nil }) ?? true, Set(asked.keys).isSubset(of: ["limit", "after"])
            else { throw DeviceCloudError.other("relay_invalid_request") }
            let inbox = try await connection.inbox(after: asked["after"])
            return ["envelopes": inbox.items.map { ["receipt": $0.receipt, "id": "x", "from": "x", "sentAt": Self.time(Date()), "expiresAt": Self.time(Date()), "ciphertext": DeviceBase64.encode($0.bytes)] },
                    "more": inbox.more]
        case "POST /api/relay/ack":
            guard let receipts = try body(request, ["receipts"])["receipts"] as? [String], (1...200).contains(receipts.count) else { throw DeviceCloudError.other("relay_invalid_request") }
            try await connection.acknowledge(receipts)
            return ["deleted": receipts.count]
        case "GET /api/storage/changes":
            guard let collection = query(request)["collection"] else { throw DeviceCloudError.other("storage_invalid_request") }
            // The object comes on the second page. What a cursor looks like is up to the service.
            let found = try await connection.object(className: collection, object: "shared"), next = "100-151"
            if query(request)["after"] == "0" { return ["epoch": found.epoch, "cursor": next, "more": true, "changes": [["collection": collection, "id": "other", "version": 1, "deleted": true, "ciphertext": NSNull()]]] }
            guard query(request)["after"] == next else {
                complain("cursor")
                throw DeviceCloudError.other("storage_invalid_request")
            }
            if let page = with({ () -> [String: Any]? in defer { brokenPage = nil }; return brokenPage }) { return page }
            var change = object(found)
            change["collection"] = collection
            change["id"] = "shared"
            return ["epoch": found.epoch, "cursor": "152", "more": false, "changes": found.version == 0 ? [] : [change]]
        case "POST /api/storage/write":
            let json = try body(request, ["epoch", "writes"])
            guard let epoch = json["epoch"] as? Int, let writes = json["writes"] as? [[String: Any]], writes.count == 1, let entry = writes.first,
                  Set(entry.keys) == ["collection", "id", "base", "ciphertext"], let name = entry["collection"] as? String, let id = entry["id"] as? String, let base = entry["base"] as? UInt64
            else {
                complain("write")
                throw DeviceCloudError.other("storage_invalid_request")
            }
            var result: [String: Any] = ["collection": name, "id": id]
            switch try await connection.write(bytes(entry["ciphertext"], "ciphertext"), className: name, object: id, over: CloudObject(epoch: epoch, version: base, bytes: nil)) {
            case .written(let version): result["version"] = version
            case .conflict(let current):
                result["error"] = "storage_conflict"
                result["current"] = object(current)
            }
            return ["epoch": epoch, "results": [result]]
        case "POST /api/storage/reset":
            guard let epoch = try body(request, ["epoch"])["epoch"] as? Int else { throw DeviceCloudError.other("storage_invalid_request") }
            try await connection.clear(epoch: epoch)
            return ["epoch": epoch + 1, "cursor": "0"]
        default:
            complain(path)
            throw DeviceCloudError.other("invalid_request")
        }
    }

    // MARK: The stream

    func open(_ request: URLRequest) async throws -> (lines: AsyncThrowingStream<String, Error>, response: HTTPURLResponse) {
        with { paths.append(request.httpMethod! + " " + request.url!.path) }
        if request.url!.path != "/api/account/events" || request.httpMethod != "GET" { complain("stream") }
        func answer(_ status: Int, _ lines: AsyncThrowingStream<String, Error>) -> (lines: AsyncThrowingStream<String, Error>, response: HTTPURLResponse) {
            (lines, HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: nil, headerFields: nil)!)
        }
        func text(_ all: [String]) -> AsyncThrowingStream<String, Error> { AsyncThrowingStream { continuation in all.forEach { continuation.yield($0) }; continuation.finish() } }
        if let refusal = with({ refusals.isEmpty ? nil : refusals.removeFirst() }) { return answer(refusal.status, text([#"{"error":{"code":""# + refusal.code + #"","message":"x"}}"#])) }
        if let said = with({ () -> [String]? in defer { lines = nil }; return lines }) { return answer(200, text(said)) }
        guard let connection = connection(request) else { return answer(401, text([#"{"error":{"code":"account_token_invalid","message":"x"}}"#])) }
        let events = try await connection.events()
        return answer(200, AsyncThrowingStream { continuation in
            let task = Task {
                do {
                    for try await event in events {
                        switch event {
                        case .ready: continuation.yield("event: ready"); continuation.yield(#"data: {"relay":{"waiting":false},"storage":{"epoch":1,"cursor":"0"},"heartbeat":25}"#)
                        case .relay: continuation.yield("event: relay"); continuation.yield(#"data: {"waiting":true}"#)
                        case .storage: continuation.yield("event: storage"); continuation.yield(#"data: {"epoch":1,"cursor":"43"}"#)
                        case .devices: continuation.yield("event: devices"); continuation.yield("data: {}")
                        case .replaced: continuation.yield("event: end"); continuation.yield(#"data: {"reason":"replaced"}"#)
                        }
                    }
                } catch DeviceCloudError.signedOut {
                    continuation.yield("event: end")
                    continuation.yield(#"data: {"reason":"signed_out"}"#)
                } catch {
                    return continuation.finish(throwing: URLError(.networkConnectionLost))
                }
                continuation.finish()
            }
            continuation.onTermination = { _ in task.cancel() }
        })
    }
}

/// The devices over the site's routes.
final class DeviceSiteCloudTests: XCTestCase {
    private func device(_ site: ContractSite, _ platform: DevicePlatform, _ name: String, settings: [String: SyncedSettingValue] = [:]) -> TestDevice {
        let (cloud, session, _) = site.signIn()
        return TestDevice(TestConnection(cloud, session: session), platform, name, settings: settings)
    }

    func testTwoDevicesOverTheSitesRoutes() async throws {
        let site = ContractSite(MemoryDeviceCloud()), habit = SyncedSettings.habit(scheme: "wubi86", option: "full_shape")
        let mac = device(site, .macos, "测试 Mac", settings: [habit: .flag(true)]), phone = device(site, .ios, "测试 iPhone")
        try await pair(mac, phone)
        await mac.link.start()
        try await eventually { await site.cloud.listenerCount == 1 }
        let text = String(repeating: "字", count: 20_000)
        try await phone.link.send(text, title: "标题", to: mac.id())
        try await eventually { await mac.inbox.texts.map(\.text) == [text] }
        try await eventually {
            await phone.link.refresh()
            return await phone.link.currentState.transfers.map(\.state) == [.delivered]
        }

        await mac.link.setSync(true)
        await phone.link.setSync(true)
        try await eventually {
            await phone.link.refresh()
            return await phone.settings.current[habit] == .flag(true)
        }
        // A change made here is written over what the other has written meanwhile.
        phone.connection.onNextWrite {
            await mac.settings.set(SyncedSettings.speakTranslation, .flag(true))
            await mac.link.syncNow()
        }
        await phone.settings.set(habit, .flag(false))
        await phone.link.refresh()
        try await eventually { await mac.settings.current[habit] == .flag(false) }
        let spoken = await phone.settings.current[SyncedSettings.speakTranslation]
        XCTAssertEqual(spoken, .flag(true))

        // Removing ends the phone's sign-in.
        try await phone.link.clearSync()
        let objects = await site.cloud.objects.count
        XCTAssertEqual(objects, 0)
        await mac.link.remove(try phone.id())
        await phone.link.refresh()
        let state = await phone.link.currentState
        XCTAssertFalse(state.isSignedIn)
        await mac.link.stop()
        XCTAssertEqual(site.problems, [])
        for path in ["POST /api/account/device", "GET /api/account/devices", "POST /api/account/devices/remove", "GET /api/account/events", "POST /api/relay/send",
                     "GET /api/relay/inbox", "POST /api/relay/ack", "GET /api/storage/changes", "POST /api/storage/write", "POST /api/storage/reset"] {
            XCTAssertTrue(site.paths.contains(path), path)
        }
    }

    func testRefusals() async throws {
        let site = ContractSite(MemoryDeviceCloud()), to = DeviceIdentity().id
        let cases: [(Int, String, DeviceCloudError)] = [
            (400, "relay_invalid_request", .expired), (400, "invalid_request", .other("invalid_request")), (403, "service_unavailable", .unavailable), (403, "relay_membership_required", .membership),
            (404, "relay_recipient_unknown", .unknownRecipient), (404, "not_found", .unavailable), (409, "relay_device_required", .notRegistered), (409, "relay_inbox_full", .recipientFull),
            (409, "account_device_bound", .deviceBound), (409, "account_device_removed", .deviceRemoved), (413, "relay_too_large", .tooLarge), (429, "relay_rate_limited", .busy),
            (429, "anything", .busy), (500, "anything", .offline), (502, "", .offline), (503, "account_events_busy", .busy), (409, "storage_epoch_changed", .epochChanged),
        ]
        let (cloud, _, _) = site.signIn()
        for (status, code, expected) in cases {
            site.refuse(status, code)
            do {
                try await cloud.send(Data([1]), id: DeviceRandom.bytes(16), to: to, expiresAt: Date() + 60)
                XCTFail(code)
            } catch {
                XCTAssertEqual(error as? DeviceCloudError, expected, "\(status) \(code)")
            }
        }
        // What names no time cannot have expired.
        site.refuse(400, "relay_invalid_request")
        do {
            try await cloud.send(Data([1]), id: DeviceRandom.bytes(16), to: to, expiresAt: nil)
            XCTFail("refused")
        } catch {
            XCTAssertEqual(error as? DeviceCloudError, .other("relay_invalid_request"))
        }
        site.refuse(409, "account_device_stale", ["seq": "18446744073709551615"])
        do {
            try await cloud.register(record: Data([1]))
            XCTFail("stale")
        } catch {
            XCTAssertEqual(error as? DeviceCloudError, .staleRecord(.max))
        }
        await site.cloud.setOffline(true)
        do {
            _ = try await cloud.inbox(after: nil)
            XCTFail("offline")
        } catch {
            XCTAssertEqual(error as? DeviceCloudError, .offline)
        }
    }

    /// An object that could not be looked for to the end is not one that is not there: what is
    /// written over nothing has to be meant so.
    func testAListIsReadToItsEnd() async throws {
        let site = ContractSite(MemoryDeviceCloud()), (cloud, _, _) = site.signIn(), bytes = Data([1, 2, 3])
        let nothing = try await cloud.object(className: "settings.v1", object: "shared")
        XCTAssertEqual(nothing, CloudObject(epoch: 1, version: 0, bytes: nil))
        let written = try await cloud.write(bytes, className: "settings.v1", object: "shared", over: nothing)
        XCTAssertEqual(written, .written(version: 1))
        let there = CloudObject(epoch: 1, version: 1, bytes: bytes)
        let found = try await cloud.object(className: "settings.v1", object: "shared")
        XCTAssertEqual(found, there)

        for page in [["epoch": 1, "more": true, "changes": [[String: Any]]()], ["epoch": 1, "more": true, "changes": [[String: Any]](), "cursor": "100-151"],
                     ["epoch": 1, "more": true, "changes": [[String: Any]](), "cursor": 200]] as [[String: Any]] {
            site.breakNextList(with: page)
            do {
                let object = try await cloud.object(className: "settings.v1", object: "shared")
                XCTFail("\(object)")
            } catch {
                XCTAssertEqual(error as? DeviceCloudError, .other("bad_response"))
            }
        }
        // Something was deleted for good meanwhile. The list begins again.
        site.expireNextCursor()
        let again = try await cloud.object(className: "settings.v1", object: "shared")
        XCTAssertEqual(again, there)
        XCTAssertEqual(site.problems, [])
    }

    func testASignInThatIsOverLeavesNothingBehind() async throws {
        let site = ContractSite(MemoryDeviceCloud()), (cloud, _, store) = site.signIn()
        site.refuse(401, "account_token_invalid")
        do {
            _ = try await cloud.devices()
            XCTFail("signed out")
        } catch {
            XCTAssertEqual(error as? DeviceCloudError, .signedOut)
        }
        XCTAssertNil(try store.read("site-credentials"))
        let entitlements = await cloud.entitlements()
        XCTAssertNil(entitlements)
    }

    /// Without it nobody could tell that the user has signed in to another account, and the
    /// devices of the last one would still be trusted.
    func testAnAnswerWithoutTheAccountIsNotUsed() async throws {
        let site = ContractSite(MemoryDeviceCloud()), mac = device(site, .macos, "Mac")
        for json in [["devices": [[String: Any]]()], ["account": "", "devices": [[String: Any]]()], ["account": NSNull(), "devices": [[String: Any]]()]] as [[String: Any]] {
            site.answer("/api/account/devices", json)
            await mac.link.loadDevices()
            let problem = await mac.link.currentState.problem
            XCTAssertEqual(problem, .service(.other("bad_response")))
        }
        let registered = await site.cloud.devices.count
        XCTAssertEqual(registered, 0, "nothing is registered either")
        XCTAssertNil(try mac.vault().account)
    }

    /// The Center refuses a very large body before it looks at it, and not in its usual words.
    func testARefusalByTheServerItselfIsUnderstood() async throws {
        let site = ContractSite(MemoryDeviceCloud()), (cloud, _, _) = site.signIn()
        for body in ["", "<html>Payload Too Large</html>", #"{"statusCode":413,"message":"request entity too large"}"#] {
            site.answerNext(413, body)
            do {
                try await cloud.send(Data([1]), id: DeviceRandom.bytes(16), to: DeviceIdentity().id, expiresAt: Date() + 60)
                XCTFail(body)
            } catch {
                XCTAssertEqual(error as? DeviceCloudError, .tooLarge, body)
            }
        }
    }

    func testARemovalThatWasDoneAlreadyIsNoFailure() async throws {
        let site = ContractSite(MemoryDeviceCloud()), mac = device(site, .macos, "Mac"), gone = DeviceIdentity().id
        await mac.link.loadDevices()
        await mac.link.remove(gone)
        let problem = await mac.link.currentState.problem
        XCTAssertNil(problem)
        XCTAssertEqual(try mac.vault().removalsToReport, [])
        XCTAssertTrue(site.paths.contains("POST /api/account/devices/remove"))
    }

    /// The stream ends first. What the account page shows is asked for before the sign-in is gone.
    func testWhyASignInEndedIsKeptForTheAccountPage() async throws {
        for reason in ["device_removed", "signed_out"] {
            let site = ContractSite(MemoryDeviceCloud()), (cloud, _, store) = site.signIn()
            site.endSignIns(because: reason)
            site.say(["event: ready", "data: {}", "event: end", #"data: {"reason":""# + reason + #""}"#])
            do {
                for try await _ in try await cloud.events() {}
                XCTFail("not signed out")
            } catch {
                XCTAssertEqual(error as? DeviceCloudError, .signedOut)
            }
            XCTAssertNil(try store.read("site-credentials"))
            let ending = await cloud.account.ending()
            XCTAssertEqual(ending?.isDeviceRemoved, reason == "device_removed")
        }
    }

    func testSigningOutReachesTheSite() async throws {
        let site = ContractSite(MemoryDeviceCloud()), (cloud, _, store) = site.signIn()
        await cloud.signOut()
        XCTAssertNil(try store.read("site-credentials"))
        XCTAssertEqual(site.paths.count, 1)
    }

    func testTheStream() async throws {
        let site = ContractSite(MemoryDeviceCloud())
        func events() async throws -> ([DeviceCloudEvent], DeviceCloudError?) {
            let cloud = site.signIn().cloud
            var seen: [DeviceCloudEvent] = []
            do {
                for try await event in try await cloud.events() { seen.append(event) }
                return (seen, nil)
            } catch {
                return (seen, error as? DeviceCloudError)
            }
        }
        site.say([": a comment", "event: ready", #"data: {"relay":null,"storage":null,"heartbeat":25}"#, "", "event: ping", "data: {}", "event:relay", "data:{}", "event: later", "data: {}",
                  "data: {}", "event: storage", "data: {}", "event: devices", "data: {}", "event: end", #"data: {"reason":"replaced"}"#, "event: relay", "data: {}"])
        var (seen, error) = try await events()
        XCTAssertEqual(seen, [.ready, .relay, .storage, .devices, .replaced])
        XCTAssertNil(error)
        site.say(["event: ready", "data: {}", "event: end", #"data: {"reason":"signed_out"}"#])
        (seen, error) = try await events()
        XCTAssertEqual(seen, [.ready])
        XCTAssertEqual(error, .signedOut)
        site.say(["event: end", #"data: {"reason":"device_removed"}"#])
        (seen, error) = try await events()
        XCTAssertEqual(error, .signedOut)
        site.refuse(503, "account_events_busy")
        (seen, error) = try await events()
        XCTAssertEqual(seen, [])
        XCTAssertEqual(error, .busy)
    }

    func testAMembershipThatIsOverGivesNothing() async throws {
        let site = ContractSite(MemoryDeviceCloud()), (cloud, _, store) = site.signIn()
        var credentials = try JSONDecoder().decode(ServiceCredentials.self, from: XCTUnwrap(store.read("site-credentials")))
        var entitlements = await cloud.entitlements()
        XCTAssertEqual(entitlements, ["ai", "relay", "sync"])
        credentials.membership?.until = Date() - 1
        try store.write(JSONEncoder().encode(credentials), key: "site-credentials")
        entitlements = await cloud.entitlements()
        XCTAssertEqual(entitlements, [])
        credentials.membership = nil
        try store.write(JSONEncoder().encode(credentials), key: "site-credentials")
        entitlements = await cloud.entitlements()
        XCTAssertEqual(entitlements, [])
    }
}
