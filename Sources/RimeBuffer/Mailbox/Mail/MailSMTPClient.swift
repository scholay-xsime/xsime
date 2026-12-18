import Foundation

// MARK: - Outgoing message

/// A plain-text message the user composed. Everything that reaches the wire is
/// built here: UTF-8 base64 body, RFC 2047 headers, a fresh Message-ID.
struct MailOutgoing: Equatable {
    var fromAddress: String
    var fromName: String = ""
    var to: [String]
    var cc: [String] = []
    var subject: String
    var body: String
    var inReplyTo: String?
    var references: [String] = []
    var date = Date()
    var messageID: String = MailOutgoing.newMessageID(domain: nil)

    var recipients: [String] { to + cc }

    static func newMessageID(domain: String?) -> String {
        "<\(UUID().uuidString.lowercased()).xsime@\(domain ?? "xsime.local")>"
    }

    /// Splits user input such as `a@b.cn, 张三 <c@d.com>; e@f.org` into bare addresses.
    static func parseAddresses(_ text: String) -> [String] {
        var result: [String] = []
        var current = ""
        var depth = 0
        for character in text {
            if character == "<" { depth += 1 } else if character == ">" { depth = max(0, depth - 1) }
            if depth == 0 && (character == "," || character == ";" || character == "，" || character == "；" || character == "\n") {
                result.append(current); current = ""
            } else { current.append(character) }
        }
        result.append(current)
        return result.compactMap { item in
            let address = MailMIME.displayName(item).address.trimmingCharacters(in: .whitespacesAndNewlines)
            return address.isEmpty ? nil : address
        }
    }

    static func isValidAddress(_ address: String) -> Bool {
        let parts = address.split(separator: "@", omittingEmptySubsequences: false)
        guard parts.count == 2, !parts[0].isEmpty, parts[1].contains("."), !parts[1].hasPrefix("."), !parts[1].hasSuffix(".") else { return false }
        return !address.contains { $0.isWhitespace || $0 == "<" || $0 == ">" || $0 == "\"" }
    }

    /// RFC 5322 message bytes, pure ASCII with CRLF line endings.
    func rfc822() -> Data {
        var lines: [String] = []
        let formatter = DateFormatter()
        formatter.locale = Locale(identifier: "en_US_POSIX")
        formatter.dateFormat = "EEE, dd MMM yyyy HH:mm:ss Z"
        lines.append("Date: " + formatter.string(from: date))
        lines.append("From: " + MailMIME.encodeAddress(name: fromName, address: fromAddress))
        lines.append("To: " + to.joined(separator: ",\r\n "))
        if !cc.isEmpty { lines.append("Cc: " + cc.joined(separator: ",\r\n ")) }
        lines.append("Subject: " + MailMIME.encodeWords(subject))
        lines.append("Message-ID: " + messageID)
        if let inReplyTo, !inReplyTo.isEmpty { lines.append("In-Reply-To: " + inReplyTo) }
        if !references.isEmpty { lines.append("References: " + references.joined(separator: "\r\n ")) }
        lines.append("MIME-Version: 1.0")
        lines.append("Content-Type: text/plain; charset=UTF-8")
        lines.append("Content-Transfer-Encoding: base64")
        lines.append("X-Mailer: XSIME Mailbox")
        let normalized = body.replacingOccurrences(of: "\r\n", with: "\n").replacingOccurrences(of: "\n", with: "\r\n")
        let encoded = Data(normalized.utf8).base64EncodedString(options: [.lineLength76Characters, .endLineWithCarriageReturn, .endLineWithLineFeed])
        return Data((lines.joined(separator: "\r\n") + "\r\n\r\n" + encoded + "\r\n").utf8)
    }

    /// Reply headers for `original`: subject with one 「Re:」, threading ids, quoted text.
    static func reply(to original: MailMessageSummary, body: MailMessageBody?, from account: MailAccount) -> MailOutgoing {
        let subject = original.subject
        let lowered = subject.lowercased()
        let replySubject = lowered.hasPrefix("re:") || lowered.hasPrefix("re：") || subject.hasPrefix("回复：") || subject.hasPrefix("回复:")
            ? subject : "Re: " + subject
        let target = original.replyTo.flatMap { parseAddresses($0).first } ?? original.fromAddress
        var references = (original.references ?? "").split(whereSeparator: { $0.isWhitespace }).map(String.init)
        if let id = original.messageID, !references.contains(id) { references.append(id) }
        var quoted = ""
        if let body {
            let formatter = DateFormatter(); formatter.dateFormat = "yyyy-MM-dd HH:mm"
            let lines = body.text.split(separator: "\n", omittingEmptySubsequences: false).prefix(200)
            quoted = "\n\n在 \(formatter.string(from: original.date))，\(original.fromName) 写道：\n"
                + lines.map { "> " + $0 }.joined(separator: "\n")
        }
        return MailOutgoing(fromAddress: account.address, to: [target], subject: replySubject, body: quoted,
                            inReplyTo: original.messageID, references: Array(references.suffix(20)),
                            messageID: newMessageID(domain: account.address.split(separator: "@").last.map(String.init)))
    }
}

// MARK: - MIME encoding

extension MailMIME {
    /// RFC 2047 B-encoding in UTF-8, only when needed; each encoded word stays under 75 characters.
    static func encodeWords(_ value: String) -> String {
        let plain = value.unicodeScalars.allSatisfy { $0.value >= 0x20 && $0.value < 0x7F }
        if plain && !value.contains("=?") { return value }
        var words: [String] = []
        var chunk = ""
        for character in value {
            if (chunk + String(character)).utf8.count > 45 { words.append(chunk); chunk = "" }
            chunk.append(character)
        }
        if !chunk.isEmpty || words.isEmpty { words.append(chunk) }
        return words.map { "=?UTF-8?B?" + Data($0.utf8).base64EncodedString() + "?=" }.joined(separator: "\r\n ")
    }

    static func encodeAddress(name: String, address: String) -> String {
        let name = name.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !name.isEmpty, name != address else { return address }
        let quotable = name.unicodeScalars.allSatisfy { $0.value >= 0x20 && $0.value < 0x7F } && !name.contains("\"") && !name.contains("\\")
        return (quotable ? "\"\(name)\"" : encodeWords(name)) + " <\(address)>"
    }

    /// SMTP transparency: a line starting with "." gets one more.
    static func dotStuffed(_ message: Data) -> Data {
        var text = String(decoding: message, as: UTF8.self)
        if text.hasPrefix(".") { text = "." + text }
        text = text.replacingOccurrences(of: "\r\n.", with: "\r\n..")
        if !text.hasSuffix("\r\n") { text += "\r\n" }
        return Data((text + ".\r\n").utf8)
    }
}

// MARK: - SMTP

struct SMTPReply: Equatable {
    var code: Int
    var lines: [String]
    var text: String { lines.joined(separator: " ") }
}

/// SMTP over implicit TLS (port 465), AUTH PLAIN or LOGIN with the same
/// authorization code as IMAP. One message per session.
final class SMTPSession {
    private let connection: MailConnection
    private(set) var extensions: Set<String> = []
    private(set) var authMethods: Set<String> = []

    init(host: String, port: UInt16, timeout: TimeInterval = 30) {
        connection = MailConnection(host: host, port: port, tls: true, timeout: timeout)
    }

    deinit { connection.close() }

    func connect(clientName: String = "xsime.local") async throws {
        try await connection.open()
        try expect(try await reply(), 220, step: "问候")
        let hello = try await command("EHLO \(clientName)")
        try expect(hello, 250, step: "EHLO")
        for line in hello.lines.dropFirst() {
            let upper = line.uppercased()
            extensions.insert(String(upper.split(separator: " ").first ?? ""))
            if upper.hasPrefix("AUTH") {
                let rest = upper.dropFirst(4).replacingOccurrences(of: "=", with: " ")
                rest.split(separator: " ").forEach { authMethods.insert(String($0)) }
            }
        }
    }

    func login(user: String, password: String) async throws {
        let result: SMTPReply
        if authMethods.contains("PLAIN") || !authMethods.contains("LOGIN") {
            let token = Data(("\u{0}" + user + "\u{0}" + password).utf8).base64EncodedString()
            result = try await command("AUTH PLAIN \(token)", redacted: "AUTH PLAIN")
        } else {
            try expect(try await command("AUTH LOGIN"), 334, step: "AUTH LOGIN")
            try expect(try await command(Data(user.utf8).base64EncodedString(), redacted: "AUTH LOGIN 用户名"), 334, step: "AUTH LOGIN 用户名")
            result = try await command(Data(password.utf8).base64EncodedString(), redacted: "AUTH LOGIN 授权码")
        }
        guard result.code == 235 else { throw MailError.authentication("SMTP \(result.code) \(result.text)") }
    }

    func send(_ message: MailOutgoing) async throws {
        try expect(try await command("MAIL FROM:<\(message.fromAddress)>"), 250, step: "MAIL FROM")
        for recipient in message.recipients {
            let result = try await command("RCPT TO:<\(recipient)>")
            guard result.code == 250 || result.code == 251 else {
                throw MailError.server("收件人 \(recipient) 被拒绝：\(result.code) \(result.text)")
            }
        }
        try expect(try await command("DATA"), 354, step: "DATA")
        try await connection.send(MailMIME.dotStuffed(message.rfc822()))
        try expect(try await reply(), 250, step: "发送正文")
    }

    func quit() async {
        _ = try? await command("QUIT")
        connection.close()
    }

    // MARK: Wire

    private func command(_ text: String, redacted: String? = nil) async throws -> SMTPReply {
        try await connection.send(Data((text + "\r\n").utf8))
        return try await reply()
    }

    /// Reads one possibly multi-line reply (`250-…` continues, `250 …` ends).
    private func reply() async throws -> SMTPReply {
        var lines: [String] = []
        while true {
            let raw = String(decoding: try await connection.readLine(limit: 64 * 1024), as: UTF8.self)
                .trimmingCharacters(in: .whitespacesAndNewlines)
            guard let parsed = Self.parseLine(raw) else { throw MailError.protocolViolation("SMTP 响应格式错误：\(raw.prefix(60))") }
            lines.append(parsed.text)
            if !parsed.continues { return SMTPReply(code: parsed.code, lines: lines) }
        }
    }

    static func parseLine(_ line: String) -> (code: Int, continues: Bool, text: String)? {
        let characters = Array(line)
        guard characters.count >= 3, let code = Int(String(characters[0..<3])), (200...599).contains(code) else { return nil }
        let continues = characters.count > 3 && characters[3] == "-"
        let text = characters.count > 4 ? String(characters[4...]) : ""
        return (code, continues, text)
    }

    private func expect(_ reply: SMTPReply, _ code: Int, step: String) throws {
        guard reply.code == code else {
            if reply.code == 535 || reply.code == 530 { throw MailError.authentication("SMTP \(reply.code) \(reply.text)") }
            throw MailError.server("\(step)：\(reply.code) \(reply.text)")
        }
    }
}
