import Foundation
import Network

enum MailError: LocalizedError, Equatable {
    case connection(String)
    case timeout(String)
    case authentication(String)
    case server(String)
    case protocolViolation(String)
    case missingPassword

    var errorDescription: String? {
        switch self {
        case let .connection(detail): return "连不上邮件服务器：\(detail)"
        case let .timeout(step): return "邮件服务器在\(step)时没有响应（超时）。如果是 Gmail，请确认代理可用。"
        case let .authentication(detail): return "登录被拒绝：\(detail)。请确认使用的是邮箱网页里生成的 IMAP 授权码 / 应用专用密码，而不是登录密码。"
        case let .server(detail): return "服务器返回错误：\(detail)"
        case let .protocolViolation(detail): return "无法理解服务器响应：\(detail)"
        case .missingPassword: return "钥匙串里没有这个账户的授权码，请重新填写。"
        }
    }
}

/// A byte-stream over Network.framework with line and literal reads.
/// Every wait is bounded; a timeout cancels the connection.
final class MailConnection: @unchecked Sendable {
    private let connection: NWConnection
    private let queue = DispatchQueue(label: "org.scholay.rimes.mail.connection")
    private var buffer = Data()
    private var closed = false
    let timeout: TimeInterval
    static let maximumBuffered = 64 * 1_048_576

    init(host: String, port: UInt16, tls: Bool, timeout: TimeInterval = 30) {
        self.timeout = timeout
        let tcp = NWProtocolTCP.Options()
        tcp.connectionTimeout = Int(timeout)
        tcp.enableKeepalive = true
        let parameters = NWParameters(tls: tls ? NWProtocolTLS.Options() : nil, tcp: tcp)
        MailSystemProxy.apply(to: parameters)
        connection = NWConnection(host: NWEndpoint.Host(host), port: NWEndpoint.Port(rawValue: port) ?? 993, using: parameters)
    }

    func open() async throws {
        try await bounded("连接") { (resume: @escaping (Result<Void, Error>) -> Void) in
            // `bounded` resumes once; later state changes are ignored.
            self.connection.stateUpdateHandler = { state in
                switch state {
                case .ready: resume(.success(()))
                case let .failed(error): resume(.failure(MailError.connection(Self.describe(error))))
                case let .waiting(error):
                    // Waiting means no route yet (DNS, proxy, offline). Report rather than hang.
                    resume(.failure(MailError.connection(Self.describe(error))))
                case .cancelled: resume(.failure(MailError.connection("连接已取消")))
                default: break
                }
            }
            self.connection.start(queue: self.queue)
        }
    }

    func close() {
        queue.async {
            guard !self.closed else { return }
            self.closed = true
            self.connection.cancel()
        }
    }

    func send(_ data: Data) async throws {
        try await bounded("发送") { (resume: @escaping (Result<Void, Error>) -> Void) in
            self.connection.send(content: data, completion: .contentProcessed { error in
                if let error { resume(.failure(MailError.connection(Self.describe(error)))) } else { resume(.success(())) }
            })
        }
    }

    /// Reads through the next LF; returns the line including CRLF.
    func readLine(limit: Int = 1_048_576) async throws -> Data {
        while true {
            if let newline = buffer.firstIndex(of: 0x0A) {
                let line = buffer[buffer.startIndex...newline]
                buffer = Data(buffer[buffer.index(after: newline)...])
                return Data(line)
            }
            guard buffer.count <= limit else { throw MailError.protocolViolation("单行响应过长") }
            try await receiveMore()
        }
    }

    func readBytes(_ count: Int) async throws -> Data {
        guard count <= Self.maximumBuffered else { throw MailError.protocolViolation("响应过大") }
        while buffer.count < count { try await receiveMore() }
        let result = buffer.prefix(count)
        buffer = Data(buffer.dropFirst(count))
        return Data(result)
    }

    private func receiveMore() async throws {
        let chunk: Data = try await bounded("读取") { (resume: @escaping (Result<Data, Error>) -> Void) in
            self.connection.receive(minimumIncompleteLength: 1, maximumLength: 256 * 1024) { data, _, isComplete, error in
                if let error { resume(.failure(MailError.connection(Self.describe(error)))); return }
                if let data, !data.isEmpty { resume(.success(data)); return }
                if isComplete { resume(.failure(MailError.connection("服务器关闭了连接"))); return }
                resume(.success(Data()))
            }
        }
        buffer.append(chunk)
    }

    /// Runs a callback-style operation with a deadline. On timeout the
    /// connection is cancelled, which also completes the pending callback.
    private func bounded<T>(_ step: String, _ body: @escaping (@escaping (Result<T, Error>) -> Void) -> Void) async throws -> T {
        try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<T, Error>) in
            let lock = NSLock()
            var done = false
            let finish: (Result<T, Error>) -> Void = { result in
                lock.lock(); defer { lock.unlock() }
                guard !done else { return }
                done = true
                continuation.resume(with: result)
            }
            queue.asyncAfter(deadline: .now() + timeout) { [weak self] in
                lock.lock(); let pending = !done; lock.unlock()
                guard pending else { return }
                finish(.failure(MailError.timeout(step)))
                self?.connection.cancel()
            }
            body(finish)
        }
    }

    static func describe(_ error: NWError) -> String {
        switch error {
        case let .dns(code): return "域名解析失败（\(code)）"
        case let .tls(status): return "TLS 握手失败（\(status)）"
        case let .posix(code): return code.rawValue == 61 ? "端口拒绝连接" : "\(code)"
        default: return "\(error)"
        }
    }
}

/// Raw TCP via NWConnection does not follow the system HTTP proxy by itself.
/// When the user runs a proxy (Surge, Clash) in system-proxy mode, use it.
enum MailSystemProxy {
    struct Endpoint: Equatable { let kind: String; let host: String; let port: Int }

    static func current() -> Endpoint? {
        guard ProcessInfo.processInfo.environment["RIMES_MAIL_NO_PROXY"] == nil,
              let settings = CFNetworkCopySystemProxySettings()?.takeRetainedValue() as? [String: Any] else { return nil }
        func endpoint(_ enable: String, _ host: String, _ port: String, kind: String) -> Endpoint? {
            guard (settings[enable] as? NSNumber)?.boolValue == true,
                  let h = settings[host] as? String, !h.isEmpty,
                  let p = (settings[port] as? NSNumber)?.intValue, p > 0 else { return nil }
            return Endpoint(kind: kind, host: h, port: p)
        }
        return endpoint("SOCKSEnable", "SOCKSProxy", "SOCKSPort", kind: "socks5")
            ?? endpoint("HTTPSEnable", "HTTPSProxy", "HTTPSPort", kind: "https-connect")
    }

    static func apply(to parameters: NWParameters) {
        guard #available(macOS 14.0, *), let proxy = current(),
              let port = NWEndpoint.Port(rawValue: UInt16(clamping: proxy.port)) else { return }
        let endpoint = NWEndpoint.hostPort(host: NWEndpoint.Host(proxy.host), port: port)
        let configuration = proxy.kind == "socks5"
            ? ProxyConfiguration(socksv5Proxy: endpoint)
            : ProxyConfiguration(httpCONNECTProxy: endpoint, tlsOptions: nil)
        let context = NWParameters.PrivacyContext(description: "xsime-mail")
        context.proxyConfigurations = [configuration]
        parameters.setPrivacyContext(context)
    }
}

// MARK: - IMAP values

indirect enum IMAPValue: Equatable {
    case atom(String)
    case string(Data)
    case list([IMAPValue])
    case nilValue

    var text: String? {
        switch self {
        case let .atom(value): return value
        case let .string(data): return String(data: data, encoding: .utf8) ?? String(decoding: data, as: UTF8.self)
        default: return nil
        }
    }
    var data: Data? {
        switch self {
        case let .string(data): return data
        case let .atom(value): return Data(value.utf8)
        default: return nil
        }
    }
}

/// Tokenizes one logical IMAP response whose literals (`{n}\r\n` + n bytes) are inline.
struct IMAPParser {
    private let bytes: [UInt8]
    private var index = 0
    init(_ data: Data) { bytes = [UInt8](data) }

    static func parse(_ data: Data) -> [IMAPValue] {
        var parser = IMAPParser(data)
        var values: [IMAPValue] = []
        while let value = parser.next() { values.append(value) }
        return values
    }

    private mutating func skipSpace() {
        while index < bytes.count, bytes[index] == 0x20 || bytes[index] == 0x0D || bytes[index] == 0x0A { index += 1 }
    }

    mutating func next() -> IMAPValue? {
        skipSpace()
        guard index < bytes.count else { return nil }
        switch bytes[index] {
        case 0x28: // (
            index += 1
            var items: [IMAPValue] = []
            while true {
                skipSpace()
                guard index < bytes.count else { return .list(items) }
                if bytes[index] == 0x29 { index += 1; return .list(items) }
                guard let item = next() else { return .list(items) }
                items.append(item)
            }
        case 0x29: // stray )
            index += 1; return next()
        case 0x22: // "
            index += 1
            var output: [UInt8] = []
            while index < bytes.count, bytes[index] != 0x22 {
                if bytes[index] == 0x5C, index + 1 < bytes.count { index += 1 }
                output.append(bytes[index]); index += 1
            }
            index += 1
            return .string(Data(output))
        case 0x7B: // {n}
            var cursor = index + 1
            var digits = ""
            while cursor < bytes.count, bytes[cursor] >= 0x30, bytes[cursor] <= 0x39 { digits.append(Character(UnicodeScalar(bytes[cursor]))); cursor += 1 }
            if cursor < bytes.count, bytes[cursor] == 0x2B { cursor += 1 } // {n+}
            guard let count = Int(digits), cursor < bytes.count, bytes[cursor] == 0x7D else { return readAtom() }
            cursor += 1
            if cursor < bytes.count, bytes[cursor] == 0x0D { cursor += 1 }
            if cursor < bytes.count, bytes[cursor] == 0x0A { cursor += 1 }
            let end = min(bytes.count, cursor + count)
            index = end
            return .string(Data(bytes[cursor..<end]))
        default:
            return readAtom()
        }
    }

    private mutating func readAtom() -> IMAPValue {
        var output: [UInt8] = []
        var bracket = 0
        while index < bytes.count {
            let byte = bytes[index]
            if byte == 0x5B { bracket += 1 }
            if byte == 0x5D { bracket = max(0, bracket - 1) }
            // Spaces and parentheses inside `BODY[HEADER.FIELDS (...)]` belong to the atom.
            if bracket == 0, byte == 0x20 || byte == 0x28 || byte == 0x29 || byte == 0x0D || byte == 0x0A { break }
            output.append(byte); index += 1
        }
        if output.isEmpty { index += 1; return .atom("") }
        let atom = String(decoding: output, as: UTF8.self)
        return atom.uppercased() == "NIL" ? .nilValue : .atom(atom)
    }
}

// MARK: - IMAP session

struct IMAPEnvelope: Equatable {
    var uid: UInt32
    var flags: [String]
    var size: Int
    var internalDate: Date?
    var header: Data
}

struct IMAPMailboxStatus: Equatable {
    var exists: Int
    var uidValidity: UInt32
    var uidNext: UInt32?
}

final class IMAPSession {
    private let connection: MailConnection
    private var tagCounter = 0
    private(set) var capabilities: Set<String> = []
    private(set) var selected: IMAPMailboxStatus?

    init(host: String, port: UInt16, timeout: TimeInterval = 30) {
        connection = MailConnection(host: host, port: port, tls: true, timeout: timeout)
    }

    deinit { connection.close() }

    func connect() async throws {
        try await connection.open()
        let greeting = try await readResponse()
        let text = String(decoding: greeting, as: UTF8.self)
        guard text.hasPrefix("* OK") || text.hasPrefix("* PREAUTH") else {
            throw MailError.server(text.trimmingCharacters(in: .whitespacesAndNewlines))
        }
        captureCapabilities(text)
    }

    func login(user: String, password: String) async throws {
        do {
            let lines = try await command("LOGIN \(Self.quote(user)) \(Self.quote(password))", redacted: "LOGIN")
            lines.forEach { captureCapabilities(String(decoding: $0, as: UTF8.self)) }
        } catch let MailError.server(detail) {
            throw MailError.authentication(detail)
        }
        if capabilities.isEmpty || !capabilities.contains("ID") {
            if let lines = try? await command("CAPABILITY") {
                lines.forEach { captureCapabilities(String(decoding: $0, as: UTF8.self)) }
            }
        }
        // NetEase (163/126/yeah) refuses SELECT with "Unsafe Login" unless the client identifies itself.
        if capabilities.contains("ID") {
            _ = try? await command(#"ID ("name" "XSIME" "version" "1.0" "vendor" "scholay")"#)
        }
    }

    @discardableResult
    func select(_ mailbox: String = "INBOX", readOnly: Bool = true) async throws -> IMAPMailboxStatus {
        let lines = try await command("\(readOnly ? "EXAMINE" : "SELECT") \(Self.quote(mailbox))")
        var status = IMAPMailboxStatus(exists: 0, uidValidity: 0, uidNext: nil)
        for line in lines {
            let text = String(decoding: line, as: UTF8.self)
            let parts = text.split(separator: " ")
            if parts.count >= 3, parts[2].uppercased().hasPrefix("EXISTS"), let count = Int(parts[1]) { status.exists = count }
            if let value = Self.bracketNumber("UIDVALIDITY", in: text) { status.uidValidity = value }
            if let value = Self.bracketNumber("UIDNEXT", in: text) { status.uidNext = value }
        }
        selected = status
        return status
    }

    /// Fetches flags, size and selected headers of the newest `limit` messages.
    func fetchRecentHeaders(limit: Int) async throws -> [IMAPEnvelope] {
        guard let selected, selected.exists > 0, limit > 0 else { return [] }
        let first = max(1, selected.exists - limit + 1)
        let lines = try await command("FETCH \(first):\(selected.exists) (UID FLAGS INTERNALDATE RFC822.SIZE BODY.PEEK[HEADER.FIELDS (FROM TO CC REPLY-TO SUBJECT DATE MESSAGE-ID REFERENCES CONTENT-TYPE)])")
        return lines.compactMap(Self.envelope)
    }

    /// Fetches at most `maximumBytes` of the full RFC 822 message without setting \Seen.
    func fetchBody(uid: UInt32, maximumBytes: Int) async throws -> (data: Data, truncated: Bool) {
        let lines = try await command("UID FETCH \(uid) (UID RFC822.SIZE BODY.PEEK[]<0.\(maximumBytes)>)")
        for line in lines {
            guard let attributes = Self.fetchAttributes(line) else { continue }
            var data: Data?
            var size = 0
            for (key, value) in attributes {
                if key.hasPrefix("BODY[") { data = value.data }
                if key == "RFC822.SIZE" { size = Int(value.text ?? "") ?? 0 }
            }
            if let data { return (data, size > data.count) }
        }
        throw MailError.server("邮件已不在服务器上")
    }

    func markSeen(uid: UInt32) async throws {
        _ = try await command("UID STORE \(uid) +FLAGS.SILENT (\\Seen)")
    }

    struct ListedMailbox: Equatable {
        var name: String
        var flags: [String]
    }

    func listMailboxes() async throws -> [ListedMailbox] {
        let lines = try await command(#"LIST "" "*""#)
        return lines.compactMap(Self.listedMailbox)
    }

    static func listedMailbox(_ response: Data) -> ListedMailbox? {
        let values = IMAPParser.parse(response)
        guard values.count >= 5, values[0] == .atom("*"), values[1].text?.uppercased() == "LIST",
              case let .list(flags) = values[2], let name = values[4].text else { return nil }
        return ListedMailbox(name: name, flags: flags.compactMap(\.text))
    }

    /// The folder that holds sent mail: the `\Sent` special-use flag, else a common name.
    static func sentMailbox(in mailboxes: [ListedMailbox]) -> String? {
        if let flagged = mailboxes.first(where: { $0.flags.contains { $0.caseInsensitiveCompare("\\Sent") == .orderedSame } }) {
            return flagged.name
        }
        // "&XfJT0ZAB-" is 已发送 in IMAP modified UTF-7 (QQ, NetEase).
        let names = ["Sent Messages", "Sent", "Sent Items", "&XfJT0ZAB-", "已发送"]
        for candidate in names {
            if let match = mailboxes.first(where: { $0.name.caseInsensitiveCompare(candidate) == .orderedSame }) { return match.name }
        }
        return nil
    }

    /// Stores a copy of a sent message (flagged \Seen) with a synchronizing literal.
    func append(_ message: Data, to mailbox: String) async throws {
        tagCounter += 1
        let tag = "X\(tagCounter)"
        try await connection.send(Data("\(tag) APPEND \(Self.quote(mailbox)) (\\Seen) {\(message.count)}\r\n".utf8))
        let ready = try await readResponse()
        guard ready.first == UInt8(ascii: "+") else {
            throw MailError.server("APPEND: \(String(decoding: ready.prefix(120), as: UTF8.self).trimmingCharacters(in: .whitespacesAndNewlines))")
        }
        try await connection.send(message + Data("\r\n".utf8))
        while true {
            let response = try await readResponse()
            let head = String(decoding: response.prefix(256), as: UTF8.self)
            guard head.hasPrefix("\(tag) ") else { continue }
            let rest = head.dropFirst(tag.count + 1)
            if rest.uppercased().hasPrefix("OK") { return }
            throw MailError.server("APPEND: \(rest.trimmingCharacters(in: .whitespacesAndNewlines))")
        }
    }

    func logout() async {
        _ = try? await command("LOGOUT")
        connection.close()
    }

    // MARK: Wire

    private func command(_ text: String, redacted: String? = nil) async throws -> [Data] {
        tagCounter += 1
        let tag = "X\(tagCounter)"
        try await connection.send(Data("\(tag) \(text)\r\n".utf8))
        var untagged: [Data] = []
        while true {
            let response = try await readResponse()
            let head = String(decoding: response.prefix(256), as: UTF8.self)
            if head.hasPrefix("\(tag) ") {
                let rest = head.dropFirst(tag.count + 1)
                if rest.uppercased().hasPrefix("OK") { return untagged }
                let detail = String(rest).trimmingCharacters(in: .whitespacesAndNewlines)
                throw MailError.server("\(redacted ?? String(text.prefix(24))): \(detail)")
            }
            if head.hasPrefix("+") { throw MailError.protocolViolation("意外的继续请求") }
            untagged.append(response)
        }
    }

    /// Reads one logical response line, splicing in any literals.
    private func readResponse() async throws -> Data {
        var response = Data()
        while true {
            let line = try await connection.readLine()
            response.append(line)
            guard let count = Self.trailingLiteralLength(line) else { return response }
            response.append(try await connection.readBytes(count))
        }
    }

    static func trailingLiteralLength(_ line: Data) -> Int? {
        var end = line.endIndex
        while end > line.startIndex, line[line.index(before: end)] == 0x0A || line[line.index(before: end)] == 0x0D { end = line.index(before: end) }
        guard end > line.startIndex, line[line.index(before: end)] == 0x7D else { return nil }
        var start = line.index(before: end)
        while start > line.startIndex, line[line.index(before: start)] != 0x7B { start = line.index(before: start) }
        guard start > line.startIndex else { return nil }
        let digits = String(decoding: line[start..<line.index(before: end)], as: UTF8.self).replacingOccurrences(of: "+", with: "")
        return Int(digits)
    }

    static func quote(_ value: String) -> String {
        "\"" + value.replacingOccurrences(of: "\\", with: "\\\\").replacingOccurrences(of: "\"", with: "\\\"") + "\""
    }

    static func bracketNumber(_ key: String, in text: String) -> UInt32? {
        guard let range = text.range(of: "[\(key) ") else { return nil }
        let digits = text[range.upperBound...].prefix { $0.isNumber }
        return UInt32(digits)
    }

    private func captureCapabilities(_ text: String) {
        let upper = text.uppercased()
        guard let range = upper.range(of: "CAPABILITY ") else { return }
        let tail = upper[range.upperBound...].prefix { $0 != "]" && $0 != "\r" && $0 != "\n" }
        capabilities.formUnion(tail.split(separator: " ").map(String.init))
    }

    /// Returns the key/value pairs of a `* n FETCH (...)` response.
    static func fetchAttributes(_ response: Data) -> [(String, IMAPValue)]? {
        let values = IMAPParser.parse(response)
        guard values.count >= 4, values[0] == .atom("*"), values[2].text?.uppercased() == "FETCH",
              case let .list(items) = values[3] else { return nil }
        var pairs: [(String, IMAPValue)] = []
        var index = 0
        while index + 1 < items.count {
            pairs.append(((items[index].text ?? "").uppercased(), items[index + 1]))
            index += 2
        }
        return pairs
    }

    static func envelope(_ response: Data) -> IMAPEnvelope? {
        guard let attributes = fetchAttributes(response) else { return nil }
        var result = IMAPEnvelope(uid: 0, flags: [], size: 0, internalDate: nil, header: Data())
        for (key, value) in attributes {
            switch key {
            case "UID": result.uid = UInt32(value.text ?? "") ?? 0
            case "FLAGS": if case let .list(flags) = value { result.flags = flags.compactMap(\.text) }
            case "RFC822.SIZE": result.size = Int(value.text ?? "") ?? 0
            case "INTERNALDATE": result.internalDate = MailMIME.parseDate(value.text)
            default: if key.hasPrefix("BODY[") { result.header = value.data ?? Data() }
            }
        }
        return result.uid == 0 ? nil : result
    }
}
