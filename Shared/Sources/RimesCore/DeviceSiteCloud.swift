import Foundation

// The devices' service as the site serves it. The contract is the Center's
// `rssd/SITE-SERVICES.md`: Devices, Notifications, The device relay, Storage.

/// Opens a response that goes on arriving, line by line.
protocol DeviceStreamTransport: Sendable {
    func open(_ request: URLRequest) async throws -> (lines: AsyncThrowingStream<String, Error>, response: HTTPURLResponse)
}

/// Keeps nothing on disk and never follows redirects, like the transport for ordinary requests.
final class URLSessionStreamTransport: NSObject, DeviceStreamTransport, URLSessionTaskDelegate, @unchecked Sendable {
    private lazy var session: URLSession = {
        let config = URLSessionConfiguration.ephemeral
        // The service says something every 25 seconds. A connection that is silent for longer is dead.
        config.timeoutIntervalForRequest = 60
        config.httpCookieStorage = nil
        config.urlCache = nil
        return URLSession(configuration: config, delegate: self, delegateQueue: nil)
    }()

    func open(_ request: URLRequest) async throws -> (lines: AsyncThrowingStream<String, Error>, response: HTTPURLResponse) {
        let (bytes, response) = try await session.bytes(for: request)
        guard let http = response as? HTTPURLResponse else { throw ServiceError.badResponse }
        let lines = AsyncThrowingStream<String, Error> { continuation in
            let task = Task {
                do {
                    for try await line in bytes.lines { continuation.yield(line) }
                    continuation.finish()
                } catch {
                    continuation.finish(throwing: error)
                }
            }
            continuation.onTermination = { _ in
                task.cancel()
                bytes.task.cancel()
            }
        }
        return (lines, http)
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse,
                    newRequest request: URLRequest, completionHandler: @escaping (URLRequest?) -> Void) {
        completionHandler(nil)
    }
}

struct SiteDeviceCloud: DeviceCloud {
    let account: ServiceAccount
    var stream: DeviceStreamTransport = URLSessionStreamTransport()

    func entitlements() async -> Set<String>? {
        guard let credentials = await account.credentials() else { return nil }
        guard let membership = credentials.membership, membership.isActive(at: Date()) else { return [] }
        return Set(membership.entitlements)
    }

    func signOut() async { await account.signOut() }

    // MARK: Devices

    func register(record: Data) async throws {
        _ = try await call("POST", "api/account/device", body: ["signedRecord": DeviceBase64.encode(record)])
    }

    func devices() async throws -> CloudDeviceList {
        let json = try await call("GET", "api/account/devices")
        // Without the account's name nobody could tell that the user signed in to another one, and
        // the devices of the last one would still be trusted.
        guard let account = json["account"] as? String, !account.isEmpty, let devices = json["devices"] as? [[String: Any]] else { throw DeviceCloudError.other("bad_response") }
        return CloudDeviceList(account: account, devices: devices.compactMap { device in
            guard let record = (device["signedRecord"] as? String).flatMap(DeviceBase64.decode) else { return nil }
            return .init(record: record, lastSeen: (device["lastSeenAt"] as? String).flatMap(ServiceClient.date), isCurrent: device["current"] as? Bool ?? false)
        })
    }

    func remove(_ device: DeviceID) async throws {
        _ = try await call("POST", "api/account/devices/remove", body: ["deviceId": device.text])
    }

    // MARK: Relay

    func send(_ bytes: Data, id: Data, to device: DeviceID, expiresAt: Date?) async throws {
        var body = ["to": device.text, "id": DeviceBase64.encode(id), "ciphertext": DeviceBase64.encode(bytes)]
        body["expiresAt"] = expiresAt.map(Self.text)
        do {
            _ = try await call("POST", "api/relay/send", body: body)
        } catch DeviceCloudError.other("relay_invalid_request") where expiresAt != nil {
            // The rest of it is as the service wants it, whatever the user sends.
            throw DeviceCloudError.expired
        }
    }

    func inbox(after receipt: String?) async throws -> CloudInbox {
        let last = receipt.map { [URLQueryItem(name: "after", value: $0)] } ?? []
        let json = try await call("GET", "api/relay/inbox", query: [URLQueryItem(name: "limit", value: "50")] + last)
        guard let envelopes = json["envelopes"] as? [[String: Any]] else { throw DeviceCloudError.other("bad_response") }
        return CloudInbox(items: envelopes.compactMap { envelope in
            guard let receipt = envelope["receipt"] as? String else { return nil }
            // What is not written properly is passed on as nothing, to be dropped and acknowledged like any other bad envelope.
            return .init(receipt: receipt, bytes: (envelope["ciphertext"] as? String).flatMap(DeviceBase64.decode) ?? Data())
        }, more: json["more"] as? Bool ?? false)
    }

    func acknowledge(_ receipts: [String]) async throws {
        _ = try await call("POST", "api/relay/ack", body: ["receipts": receipts])
    }

    // MARK: Storage

    private static func object(_ json: [String: Any], epoch: Int) throws -> CloudObject {
        guard let version = json["version"] as? UInt64 else { throw DeviceCloudError.other("bad_response") }
        guard let text = json["ciphertext"] as? String else { return CloudObject(epoch: epoch, version: version, bytes: nil) }
        // An object that cannot be read must not look like one that is not there.
        return CloudObject(epoch: epoch, version: version, bytes: DeviceBase64.decode(text) ?? Data())
    }

    func object(className: String, object: String) async throws -> CloudObject {
        // Only the service can read a cursor. It goes back as it came.
        var after = "0"
        for _ in 0..<100 {
            let json: [String: Any]
            do {
                json = try await call("GET", "api/storage/changes", query: [URLQueryItem(name: "collection", value: className), URLQueryItem(name: "after", value: after)])
            } catch DeviceCloudError.other("storage_cursor_expired") where after != "0" {
                after = "0"
                continue
            }
            guard let epoch = json["epoch"] as? Int, let changes = json["changes"] as? [[String: Any]] else { throw DeviceCloudError.other("bad_response") }
            if let found = changes.first(where: { $0["collection"] as? String == className && $0["id"] as? String == object }) { return try Self.object(found, epoch: epoch) }
            guard json["more"] as? Bool == true else { return CloudObject(epoch: epoch, version: 0, bytes: nil) }
            // A list that cannot be read to its end does not say that the object is not there.
            guard let cursor = json["cursor"] as? String, cursor != after else { break }
            after = cursor
        }
        throw DeviceCloudError.other("bad_response")
    }

    func write(_ bytes: Data, className: String, object: String, over current: CloudObject) async throws -> CloudWrite {
        let entry: [String: Any] = ["collection": className, "id": object, "base": current.version, "ciphertext": DeviceBase64.encode(bytes)]
        let json = try await call("POST", "api/storage/write", body: ["epoch": current.epoch, "writes": [entry]])
        guard let epoch = json["epoch"] as? Int, let result = (json["results"] as? [[String: Any]])?.first else { throw DeviceCloudError.other("bad_response") }
        guard let refusal = result["error"] as? String else {
            guard let version = result["version"] as? UInt64 else { throw DeviceCloudError.other("bad_response") }
            return .written(version: version)
        }
        guard refusal == "storage_conflict", let now = result["current"] as? [String: Any] else { throw Self.error(status: 200, code: refusal) }
        return .conflict(try Self.object(now, epoch: epoch))
    }

    func clear(epoch: Int) async throws {
        _ = try await call("POST", "api/storage/reset", body: ["epoch": epoch])
    }

    // MARK: Notifications

    func events() async throws -> AsyncThrowingStream<DeviceCloudEvent, Error> {
        let lines = try await translated {
            try await account.authorized { client, token in
                var request = client.deviceRequest("GET", "api/account/events", token: token)
                request.setValue("text/event-stream", forHTTPHeaderField: "Accept")
                let (lines, response) = try await stream.open(request)
                guard response.statusCode == 200 else {
                    var body = ""
                    for try await line in lines where body.utf8.count < 4_096 { body += line }
                    throw ServiceClient.deviceError(response.statusCode, Data(body.utf8))
                }
                return lines
            }
        }
        return AsyncThrowingStream { continuation in
            let task = Task {
                do {
                    var name = ""
                    // Every event is an `event:` line and one `data:` line.
                    for try await line in lines {
                        if let value = Self.value(of: "event", line) { name = value }
                        guard let data = Self.value(of: "data", line) else { continue }
                        switch name {
                        case "ready": continuation.yield(.ready)
                        case "relay": continuation.yield(.relay)
                        case "storage": continuation.yield(.storage)
                        case "devices": continuation.yield(.devices)
                        case "end":
                            let reason = ((try? JSONSerialization.jsonObject(with: Data(data.utf8))) as? [String: Any])?["reason"] as? String
                            if reason == "replaced" { continuation.yield(.replaced) }
                            guard reason == "signed_out" || reason == "device_removed" else { return continuation.finish() }
                            // Finds the sign-in gone, and keeps the reason for the account page.
                            try? await account.checkSession()
                            return continuation.finish(throwing: DeviceCloudError.signedOut)
                        default: break
                        }
                        name = ""
                    }
                    continuation.finish()
                } catch {
                    continuation.finish(throwing: Self.translate(error))
                }
            }
            continuation.onTermination = { _ in task.cancel() }
        }
    }

    private static func value(of field: String, _ line: String) -> String? {
        guard line.hasPrefix(field + ":") else { return nil }
        let value = line.dropFirst(field.count + 1)
        return String(value.hasPrefix(" ") ? value.dropFirst() : value)
    }

    // MARK: Requests

    private func call(_ method: String, _ path: String, query: [URLQueryItem] = [], body: [String: Any]? = nil) async throws -> [String: Any] {
        let body = try body.map { try JSONSerialization.data(withJSONObject: $0) }
        let answer = try await translated {
            try await account.authorized { client, token in
                let (data, response) = try await client.transport.send(client.deviceRequest(method, path, query: query, token: token, body: body))
                guard (200..<300).contains(response.statusCode) else { throw ServiceClient.deviceError(response.statusCode, data) }
                return data
            }
        }
        guard let json = (try? JSONSerialization.jsonObject(with: answer)) as? [String: Any] else { throw DeviceCloudError.other("bad_response") }
        return json
    }

    private func translated<T>(_ work: () async throws -> T) async throws -> T {
        do {
            return try await work()
        } catch {
            throw Self.translate(error)
        }
    }

    private static func translate(_ error: Error) -> Error {
        switch error {
        case let error as DeviceCloudError: return error
        case let error as ServiceError: return Self.error(status: error.status, code: error.code)
        case is CancellationError: return error
        case let error as URLError where error.code == .cancelled: return CancellationError()
        default: return DeviceCloudError.offline
        }
    }

    static func error(status: Int, code: String) -> DeviceCloudError {
        switch code {
        case "account_device_bound": return .deviceBound
        case "account_device_removed": return .deviceRemoved
        case "relay_device_required": return .notRegistered
        case "relay_membership_required", "storage_membership_required": return .membership
        case "relay_recipient_unknown": return .unknownRecipient
        case "relay_inbox_full": return .recipientFull
        case "relay_too_large", "storage_too_large", "storage_full": return .tooLarge
        case "storage_epoch_changed": return .epochChanged
        case "account_rate_limited", "relay_rate_limited", "storage_rate_limited", "account_events_busy": return .busy
        case "service_unavailable": return .unavailable
        default: break
        }
        switch status {
        case 401: return .signedOut
        // A site that does not have these routes.
        case 404, 405: return .unavailable
        // The Center refuses a very large body before it looks at it, and in words of its own.
        case 413: return .tooLarge
        case 429: return .busy
        case 500...: return .offline
        default: return .other(code)
        }
    }

    private static func text(_ date: Date) -> String {
        let formatter = ISO8601DateFormatter()
        formatter.formatOptions = [.withInternetDateTime]
        return formatter.string(from: date)
    }
}

extension ServiceClient {
    func deviceRequest(_ method: String, _ path: String, query: [URLQueryItem] = [], token: String, body: Data? = nil) -> URLRequest {
        var url = baseURL.appendingPathComponent(path)
        if !query.isEmpty, var parts = URLComponents(url: url, resolvingAgainstBaseURL: false) {
            parts.queryItems = query
            url = parts.url ?? url
        }
        var request = URLRequest(url: url)
        request.httpMethod = method
        request.cachePolicy = .reloadIgnoringLocalAndRemoteCacheData
        request.setValue("application/json", forHTTPHeaderField: "Accept")
        request.setValue("Bearer " + token, forHTTPHeaderField: "Authorization")
        if let body {
            request.httpBody = body
            request.setValue("application/json", forHTTPHeaderField: "Content-Type")
        }
        return request
    }

    /// Reads a refusal. A 401 stays a `ServiceError`, which is what makes the account trade its tokens.
    static func deviceError(_ status: Int, _ body: Data) -> Error {
        let error = ((try? JSONSerialization.jsonObject(with: body)) as? [String: Any])?["error"] as? [String: Any]
        let code = error?["code"] as? String ?? "http_\(status)"
        if code == "account_device_stale", let sequence = (error?["seq"] as? String).flatMap(UInt64.init) { return DeviceCloudError.staleRecord(sequence) }
        return ServiceError(status: status, code: code, message: "")
    }
}

extension DeviceLink {
    /// This device's part in the account that `account` is signed in to.
    ///
    /// `name` is what the system calls the device. `inbox` takes received texts, and `settings`
    /// reads and changes the settings that sync; a process that has no part in one leaves it out.
    /// `backgroundTime` is for a process that the system may suspend: while this holds the lock on
    /// what is stored, it must not be. `clipboard` is this computer's clipboard for the phones
    /// of its user; without one, a phone that asks is told that this device gives nothing.
    public init(account: ServiceAccount, storage: DeviceLinkStorage, platform: DevicePlatform, name: String,
                inbox: DeviceTextInbox? = nil, settings: SyncedSettingsSource? = nil, clipboard: DeviceClipboardSource? = nil,
                backgroundTime: BackgroundTime = .unlimited) {
        self.init(cloud: SiteDeviceCloud(account: account), storage: storage, platform: platform, name: name, inbox: inbox, settings: settings,
                  clipboard: clipboard, backgroundTime: backgroundTime)
    }
}
