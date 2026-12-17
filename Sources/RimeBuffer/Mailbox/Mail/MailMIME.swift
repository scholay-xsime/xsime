import Foundation

/// Minimal, bounded RFC 5322 / MIME decoder for reading mail as plain text.
/// It never loads remote content: HTML parts are reduced to text locally.
enum MailMIME {
    static let maximumDepth = 12
    static let maximumParts = 200

    struct Header {
        var fields: [(name: String, value: String)] = []
        func value(_ name: String) -> String? {
            fields.first { $0.name.caseInsensitiveCompare(name) == .orderedSame }?.value
        }
    }

    struct Decoded: Equatable {
        var text: String
        var attachments: [String]
        var wasHTML: Bool
    }

    // MARK: Headers

    static func splitHeaderAndBody(_ data: Data) -> (header: Data, body: Data) {
        let bytes = [UInt8](data)
        var index = 0
        while index < bytes.count {
            if bytes[index] == 0x0A {
                if index + 1 < bytes.count, bytes[index + 1] == 0x0A {
                    return (Data(bytes[0..<index]), Data(bytes[(index + 2)...]))
                }
                if index + 2 < bytes.count, bytes[index + 1] == 0x0D, bytes[index + 2] == 0x0A {
                    return (Data(bytes[0..<index]), Data(bytes[(index + 3)...]))
                }
            }
            index += 1
        }
        return (data, Data())
    }

    static func parseHeader(_ data: Data) -> Header {
        let text = decodeRawHeaderBytes(data)
        var header = Header()
        var current: (String, String)?
        for rawLine in text.components(separatedBy: "\n") {
            let line = rawLine.hasSuffix("\r") ? String(rawLine.dropLast()) : rawLine
            if line.isEmpty { continue }
            if let first = line.first, first == " " || first == "\t" {
                if current != nil { current!.1 += " " + line.trimmingCharacters(in: .whitespaces) }
                continue
            }
            if let current { header.fields.append((current.0, current.1)) }
            guard let colon = line.firstIndex(of: ":") else { current = nil; continue }
            current = (String(line[..<colon]).trimmingCharacters(in: .whitespaces),
                       String(line[line.index(after: colon)...]).trimmingCharacters(in: .whitespaces))
        }
        if let current { header.fields.append((current.0, current.1)) }
        return header
    }

    /// Some Chinese mailers send raw GBK bytes in headers instead of RFC 2047 words.
    static func decodeRawHeaderBytes(_ data: Data) -> String {
        if let utf8 = String(data: data, encoding: .utf8) { return utf8 }
        if let gb = String(data: data, encoding: encoding(forCharset: "gb18030")) { return gb }
        return String(decoding: data, as: UTF8.self)
    }

    /// Decode RFC 2047 encoded words; whitespace between adjacent encoded words is dropped.
    static func decodeWords(_ value: String) -> String {
        guard value.contains("=?") else { return value }
        let pattern = #"=\?([^?\s]+)\?([BbQq])\?([^?]*)\?="#
        guard let regex = try? NSRegularExpression(pattern: pattern) else { return value }
        let ns = value as NSString
        var result = ""
        var cursor = 0
        var previousWasWord = false
        for match in regex.matches(in: value, range: NSRange(location: 0, length: ns.length)) {
            let between = ns.substring(with: NSRange(location: cursor, length: match.range.location - cursor))
            if !(previousWasWord && between.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty) { result += between }
            var charset = ns.substring(with: match.range(at: 1))
            if let star = charset.firstIndex(of: "*") { charset = String(charset[..<star]) } // RFC 2231 language
            let mode = ns.substring(with: match.range(at: 2)).uppercased()
            let payload = ns.substring(with: match.range(at: 3))
            let bytes: Data? = mode == "B"
                ? decodeBase64(Data(payload.utf8))
                : decodeQuotedPrintable(Data(payload.replacingOccurrences(of: "_", with: " ").utf8), header: true)
            if let bytes { result += decodeText(bytes, charset: charset) } else { result += ns.substring(with: match.range) }
            cursor = match.range.location + match.range.length
            previousWasWord = true
        }
        result += ns.substring(from: cursor)
        return result
    }

    /// Returns the display part of an address list, e.g. `"张三" <a@b.cn>` -> 张三.
    static func displayName(_ raw: String) -> (name: String, address: String) {
        let decoded = decodeWords(raw).trimmingCharacters(in: .whitespaces)
        if let open = decoded.lastIndex(of: "<"), let close = decoded.lastIndex(of: ">"), open < close {
            let address = String(decoded[decoded.index(after: open)..<close]).trimmingCharacters(in: .whitespaces)
            var name = String(decoded[..<open]).trimmingCharacters(in: .whitespaces)
            name = name.trimmingCharacters(in: CharacterSet(charactersIn: "\"' "))
            return (name.isEmpty ? address : name, address)
        }
        return (decoded, decoded)
    }

    static func parseDate(_ raw: String?) -> Date? {
        guard var text = raw?.trimmingCharacters(in: .whitespaces), !text.isEmpty else { return nil }
        if let paren = text.firstIndex(of: "(") { text = String(text[..<paren]).trimmingCharacters(in: .whitespaces) }
        text = text.replacingOccurrences(of: #"\s+"#, with: " ", options: .regularExpression)
        let formatter = DateFormatter()
        formatter.locale = Locale(identifier: "en_US_POSIX")
        for format in ["EEE, d MMM yyyy HH:mm:ss Z", "d MMM yyyy HH:mm:ss Z", "EEE, d MMM yyyy HH:mm Z",
                       "EEE, d MMM yyyy HH:mm:ss zzz", "d MMM yyyy HH:mm:ss zzz", "dd-MMM-yyyy HH:mm:ss Z",
                       "EEE, d MMM yy HH:mm:ss Z"] {
            formatter.dateFormat = format
            if let date = formatter.date(from: text) { return date }
        }
        return nil
    }

    // MARK: Content-Type

    struct ContentType {
        var type = "text/plain"
        var parameters: [String: String] = [:]
    }

    static func parseParameters(_ value: String?) -> (main: String, parameters: [String: String]) {
        guard let value else { return ("", [:]) }
        var parts: [String] = []
        var current = ""
        var quoted = false
        for character in value {
            if character == "\"" { quoted.toggle(); current.append(character); continue }
            if character == ";" && !quoted { parts.append(current); current = ""; continue }
            current.append(character)
        }
        parts.append(current)
        let main = parts.first?.trimmingCharacters(in: .whitespaces).lowercased() ?? ""
        var parameters: [String: String] = [:]
        var continuations: [String: [(Int, String, Bool)]] = [:]
        for part in parts.dropFirst() {
            guard let equals = part.firstIndex(of: "=") else { continue }
            var name = part[..<equals].trimmingCharacters(in: .whitespaces).lowercased()
            var raw = part[part.index(after: equals)...].trimmingCharacters(in: .whitespaces)
            if raw.hasPrefix("\"") && raw.hasSuffix("\"") && raw.count >= 2 { raw = String(raw.dropFirst().dropLast()) }
            // RFC 2231: name*0*=..., name*=charset''percent-encoded
            if let star = name.firstIndex(of: "*") {
                let base = String(name[..<star])
                let rest = name[name.index(after: star)...]
                let extended = rest.hasSuffix("*") || rest.isEmpty
                let index = Int(rest.trimmingCharacters(in: CharacterSet(charactersIn: "*"))) ?? 0
                continuations[base, default: []].append((index, raw, extended))
                continue
            }
            name = name.trimmingCharacters(in: .whitespaces)
            parameters[name] = raw
        }
        for (name, pieces) in continuations {
            var charset = "utf-8"
            var bytes = Data()
            for (offset, piece) in pieces.sorted(by: { $0.0 < $1.0 }).enumerated() {
                var text = piece.1
                if piece.2 {
                    if offset == 0, let first = text.firstIndex(of: "'"),
                       let second = text[text.index(after: first)...].firstIndex(of: "'") {
                        let declared = String(text[..<first])
                        if !declared.isEmpty { charset = declared }
                        text = String(text[text.index(after: second)...])
                    }
                    bytes.append(percentDecode(text))
                } else {
                    bytes.append(Data(text.utf8))
                }
            }
            parameters[name] = decodeText(bytes, charset: charset)
        }
        return (main, parameters)
    }

    static func contentType(_ header: Header) -> ContentType {
        let parsed = parseParameters(header.value("Content-Type"))
        return ContentType(type: parsed.main.isEmpty ? "text/plain" : parsed.main, parameters: parsed.parameters)
    }

    // MARK: Body

    static func decodeMessage(_ data: Data) -> Decoded {
        let (headerData, body) = splitHeaderAndBody(data)
        var state = WalkState()
        walk(header: parseHeader(headerData), body: body, depth: 0, state: &state)
        let text: String
        var wasHTML = false
        if let plain = state.plain.first(where: { !$0.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty }) {
            text = plain
        } else if let html = state.html.first {
            text = htmlToText(html); wasHTML = true
        } else {
            text = state.plain.first ?? ""
        }
        return Decoded(text: normalizeText(text), attachments: state.attachments, wasHTML: wasHTML)
    }

    private struct WalkState {
        var plain: [String] = []
        var html: [String] = []
        var attachments: [String] = []
        var parts = 0
    }

    private static func walk(header: Header, body: Data, depth: Int, state: inout WalkState) {
        state.parts += 1
        guard depth <= maximumDepth, state.parts <= maximumParts else { return }
        let type = contentType(header)
        let disposition = parseParameters(header.value("Content-Disposition"))
        let filename = disposition.parameters["filename"] ?? type.parameters["name"]
        if type.type.hasPrefix("multipart/"), let boundary = type.parameters["boundary"], !boundary.isEmpty {
            // text/plain wins over text/html at decode time; HTML stays as a fallback.
            for part in splitMultipart(body, boundary: boundary) {
                let (h, b) = splitHeaderAndBody(part)
                walk(header: parseHeader(h), body: b, depth: depth + 1, state: &state)
            }
            return
        }
        if type.type == "message/rfc822" {
            let (h, b) = splitHeaderAndBody(decodeTransfer(body, encoding: header.value("Content-Transfer-Encoding")))
            walk(header: parseHeader(h), body: b, depth: depth + 1, state: &state)
            return
        }
        let isAttachment = disposition.main == "attachment" || (filename != nil && !type.type.hasPrefix("text/"))
        if isAttachment || !(type.type == "text/plain" || type.type == "text/html") {
            if let filename { state.attachments.append(decodeWords(filename)) }
            else if !type.type.hasPrefix("multipart/") && type.type != "text/plain" && type.type != "text/html" {
                state.attachments.append(type.type)
            }
            return
        }
        let bytes = decodeTransfer(body, encoding: header.value("Content-Transfer-Encoding"))
        var charset = type.parameters["charset"] ?? ""
        if charset.isEmpty, type.type == "text/html" { charset = sniffHTMLCharset(bytes) ?? "" }
        let text = decodeText(bytes, charset: charset)
        if type.type == "text/html" { state.html.append(text) } else { state.plain.append(text) }
    }

    static func splitMultipart(_ body: Data, boundary: String) -> [Data] {
        let delimiter = Data(("--" + boundary).utf8)
        var parts: [Data] = []
        var searchStart = body.startIndex
        var partStart: Data.Index?
        while let range = body.range(of: delimiter, in: searchStart..<body.endIndex) {
            // Delimiters must start a line.
            let atLineStart = range.lowerBound == body.startIndex || body[body.index(before: range.lowerBound)] == 0x0A
            if !atLineStart { searchStart = range.upperBound; continue }
            if let start = partStart {
                var end = range.lowerBound
                if end > start, body[body.index(before: end)] == 0x0A { end = body.index(before: end) }
                if end > start, body[body.index(before: end)] == 0x0D { end = body.index(before: end) }
                parts.append(body.subdata(in: start..<max(start, end)))
            }
            var after = range.upperBound
            if after + 1 < body.endIndex, body[after] == 0x2D, body[after + 1] == 0x2D { return parts } // closing --
            while after < body.endIndex, body[after] != 0x0A { after = body.index(after: after) }
            if after < body.endIndex { after = body.index(after: after) }
            partStart = after
            searchStart = after
            if parts.count >= maximumParts { break }
        }
        if let start = partStart, start < body.endIndex { parts.append(body.subdata(in: start..<body.endIndex)) } // truncated body
        return parts
    }

    static func decodeTransfer(_ body: Data, encoding: String?) -> Data {
        switch encoding?.trimmingCharacters(in: .whitespaces).lowercased() {
        case "base64": return decodeBase64(body) ?? body
        case "quoted-printable": return decodeQuotedPrintable(body, header: false) ?? body
        default: return body
        }
    }

    static func decodeBase64(_ data: Data) -> Data? {
        var cleaned = data.filter { byte in
            (byte >= 0x41 && byte <= 0x5A) || (byte >= 0x61 && byte <= 0x7A) || (byte >= 0x30 && byte <= 0x39)
                || byte == 0x2B || byte == 0x2F
        }
        // Truncated partial fetches may end mid-quantum; drop the incomplete tail.
        if cleaned.count % 4 == 1 { cleaned.removeLast() }
        while cleaned.count % 4 != 0 { cleaned.append(0x3D) }
        return Data(base64Encoded: cleaned)
    }

    static func decodeQuotedPrintable(_ data: Data, header: Bool) -> Data? {
        let bytes = [UInt8](data)
        var output = Data()
        output.reserveCapacity(bytes.count)
        var index = 0
        func hex(_ byte: UInt8) -> UInt8? {
            switch byte {
            case 0x30...0x39: return byte - 0x30
            case 0x41...0x46: return byte - 0x37
            case 0x61...0x66: return byte - 0x57
            default: return nil
            }
        }
        while index < bytes.count {
            let byte = bytes[index]
            if byte == 0x3D {
                if index + 1 < bytes.count, bytes[index + 1] == 0x0A { index += 2; continue }
                if index + 2 < bytes.count, bytes[index + 1] == 0x0D, bytes[index + 2] == 0x0A { index += 3; continue }
                if index + 2 < bytes.count, let high = hex(bytes[index + 1]), let low = hex(bytes[index + 2]) {
                    output.append(high << 4 | low); index += 3; continue
                }
            }
            output.append(byte); index += 1
        }
        return output
    }

    static func percentDecode(_ text: String) -> Data {
        var output = Data()
        let bytes = Array(text.utf8)
        var index = 0
        while index < bytes.count {
            if bytes[index] == 0x25, index + 2 < bytes.count,
               let value = UInt8(String(decoding: bytes[(index + 1)...(index + 2)], as: UTF8.self), radix: 16) {
                output.append(value); index += 3
            } else { output.append(bytes[index]); index += 1 }
        }
        return output
    }

    // MARK: Charsets

    static func encoding(forCharset raw: String) -> String.Encoding {
        var name = raw.trimmingCharacters(in: CharacterSet(charactersIn: "\"' ")).lowercased()
        // GBK and GB2312 senders routinely use characters outside their declared set.
        if ["gb2312", "gbk", "x-gbk", "cp936", "euc-cn", "gb_2312-80", "x-euc-cn"].contains(name) { name = "gb18030" }
        if name == "ks_c_5601-1987" { name = "euc-kr" }
        if name.isEmpty || name == "us-ascii" || name == "ascii" { return .utf8 }
        let cf = CFStringConvertIANACharSetNameToEncoding(name as CFString)
        guard cf != kCFStringEncodingInvalidId else { return .utf8 }
        return String.Encoding(rawValue: CFStringConvertEncodingToNSStringEncoding(cf))
    }

    static func decodeText(_ data: Data, charset: String) -> String {
        let declared = encoding(forCharset: charset)
        if let text = String(data: data, encoding: declared) { return text }
        if let text = String(data: data, encoding: .utf8) { return text }
        if let text = String(data: data, encoding: encoding(forCharset: "gb18030")) { return text }
        return String(decoding: data, as: UTF8.self)
    }

    static func sniffHTMLCharset(_ data: Data) -> String? {
        let head = String(decoding: data.prefix(2048), as: UTF8.self).lowercased()
        guard let range = head.range(of: #"charset\s*=\s*["']?([a-z0-9_\-]+)"#, options: .regularExpression) else { return nil }
        return head[range].replacingOccurrences(of: #"charset\s*=\s*["']?"#, with: "", options: .regularExpression)
    }

    // MARK: Text

    static func htmlToText(_ html: String) -> String {
        var text = html
        let replacements: [(String, String)] = [
            (#"(?is)<(script|style|head|title)\b.*?</\1\s*>"#, ""),
            (#"(?is)<!--.*?-->"#, ""),
            (#"(?i)<br\s*/?>"#, "\n"),
            (#"(?i)</(p|div|tr|h[1-6]|li|blockquote|table|section|article)\s*>"#, "\n"),
            (#"(?i)<li\b[^>]*>"#, "• "),
            (#"(?i)</t[dh]\s*>"#, "\t"),
            (#"(?s)<[^>]+>"#, ""),
        ]
        for (pattern, replacement) in replacements {
            text = text.replacingOccurrences(of: pattern, with: replacement, options: .regularExpression)
        }
        return decodeEntities(text)
    }

    static func decodeEntities(_ text: String) -> String {
        guard text.contains("&") else { return text }
        let named: [String: String] = ["nbsp": " ", "amp": "&", "lt": "<", "gt": ">", "quot": "\"", "apos": "'",
                                       "#39": "'", "mdash": "—", "ndash": "–", "hellip": "…", "copy": "©",
                                       "reg": "®", "middot": "·", "ldquo": "“", "rdquo": "”", "lsquo": "‘", "rsquo": "’",
                                       "yen": "¥", "times": "×", "zwnj": "", "zwj": ""]
        guard let regex = try? NSRegularExpression(pattern: #"&(#[0-9]{1,7}|#[xX][0-9a-fA-F]{1,6}|[a-zA-Z]{2,8});"#) else { return text }
        let ns = text as NSString
        var result = ""
        var cursor = 0
        for match in regex.matches(in: text, range: NSRange(location: 0, length: ns.length)) {
            result += ns.substring(with: NSRange(location: cursor, length: match.range.location - cursor))
            let entity = ns.substring(with: match.range(at: 1))
            var replacement: String?
            if entity.hasPrefix("#x") || entity.hasPrefix("#X") {
                replacement = UInt32(entity.dropFirst(2), radix: 16).flatMap(Unicode.Scalar.init).map { String(Character($0)) }
            } else if entity.hasPrefix("#") {
                replacement = UInt32(entity.dropFirst()).flatMap(Unicode.Scalar.init).map { String(Character($0)) }
            }
            result += replacement ?? named[entity.lowercased()] ?? ns.substring(with: match.range)
            cursor = match.range.location + match.range.length
        }
        result += ns.substring(from: cursor)
        return result
    }

    static func normalizeText(_ text: String) -> String {
        var lines = text.replacingOccurrences(of: "\r\n", with: "\n").replacingOccurrences(of: "\r", with: "\n")
            .components(separatedBy: "\n").map { line -> String in
                var trimmed = line
                while let last = trimmed.last, last == " " || last == "\t" || last == "\u{00A0}" { trimmed.removeLast() }
                return trimmed
            }
        var collapsed: [String] = []
        var blank = 0
        for line in lines {
            if line.trimmingCharacters(in: .whitespaces).isEmpty { blank += 1; if blank > 1 { continue }; collapsed.append(""); continue }
            blank = 0; collapsed.append(line)
        }
        lines = collapsed
        while lines.first?.isEmpty == true { lines.removeFirst() }
        while lines.last?.isEmpty == true { lines.removeLast() }
        return lines.joined(separator: "\n")
    }
}
