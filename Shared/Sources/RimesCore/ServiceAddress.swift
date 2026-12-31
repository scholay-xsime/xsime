import Foundation

/// The address of the service a user signs in at: the official one, or a server of their own.
/// The rule is `docs/protocols/service-address.md`, and `ServiceCore`'s `service_address.cpp`
/// is the same rule for the other platforms; both are held to `vectors/service-address-v1.json`.
public enum ServiceAddress {
    /// The official service. Accounts and 犀术AI are this site's.
    public static let official = "https://xsime.com"

    /// Where plain HTTP may go. The rule allows this device and the user's own network; a
    /// platform that cannot reach those without HTTPS takes less, and says so.
    public enum PlainHTTP: Sendable {
        /// This device and the user's own network: all the rule allows.
        case ownNetwork
        /// This device only. The Apple apps: the system turns plain HTTP to other machines away.
        case thisDevice
        /// Nowhere.
        case never
    }

    /// The four characters that count as space around an address, and nothing else.
    static func isSpace(_ scalar: Unicode.Scalar) -> Bool { scalar == " " || scalar == "\t" || scalar == "\r" || scalar == "\n" }

    /// The origin to keep and to call: `scheme://host[:port]` in lower case. HTTPS, except
    /// that a server on this device or on the user's own network may be plain HTTP where
    /// `plainHTTP` has it. An address the rule takes and `plainHTTP` does not is refused as
    /// `addressNeedsHTTPS`; any other that cannot be used as `invalidAddress`.
    public static func normalize(_ address: String, plainHTTP: PlainHTTP = .ownNetwork) throws -> String {
        // By scalars: a line end of two characters is one `Character`, and would not be seen.
        var scalars = Substring(address).unicodeScalars
        while let first = scalars.first, isSpace(first) { scalars.removeFirst() }
        while let last = scalars.last, isSpace(last) || last == "/" { scalars.removeLast() }
        var text = Substring(scalars)
        var scheme = "https"
        if let mark = text.range(of: "://") {
            scheme = text[..<mark.lowerBound].lowercased()
            text = text[mark.upperBound...]
        }
        guard scheme == "https" || scheme == "http", text.unicodeScalars.allSatisfy({ $0.isASCII }) else { throw ServiceError.invalidAddress }
        let authority = Array(text.utf8)
        var host: String
        var port: [UInt8]?
        if authority.first == UInt8(ascii: "[") {
            guard let close = authority.firstIndex(of: UInt8(ascii: "]")) else { throw ServiceError.invalidAddress }
            let inside = String(decoding: authority[1..<close], as: UTF8.self).lowercased()
            guard (2...45).contains(inside.count), inside.contains(":"),
                  inside.utf8.allSatisfy({ isHex($0) || $0 == UInt8(ascii: ":") || $0 == UInt8(ascii: ".") })
            else { throw ServiceError.invalidAddress }
            host = "[" + inside + "]"
            let after = authority[(close + 1)...]
            if !after.isEmpty {
                guard after.first == UInt8(ascii: ":") else { throw ServiceError.invalidAddress }
                port = Array(after.dropFirst())
            }
        } else {
            let colon = authority.firstIndex(of: UInt8(ascii: ":"))
            host = String(decoding: authority[..<(colon ?? authority.count)], as: UTF8.self).lowercased()
            if let colon { port = Array(authority[(colon + 1)...]) }
            guard isName(host) else { throw ServiceError.invalidAddress }
        }
        var number: Int?
        if let port {
            guard (1...5).contains(port.count), port.allSatisfy(isDigit), let value = Int(String(decoding: port, as: UTF8.self)), (1...65535).contains(value)
            else { throw ServiceError.invalidAddress }
            if value != (scheme == "https" ? 443 : 80) { number = value }
        }
        guard scheme == "https" || isOnOwnNetwork(host: host) else { throw ServiceError.invalidAddress }
        if scheme != "https" {
            switch plainHTTP {
            case .ownNetwork: break
            case .thisDevice: guard isOnThisDevice(host: host) else { throw ServiceError.addressNeedsHTTPS }
            case .never: throw ServiceError.addressNeedsHTTPS
            }
        }
        return scheme + "://" + host + (number.map { ":\($0)" } ?? "")
    }

    /// Whether the address is the official service's. One that cannot be used is not.
    public static func isOfficial(_ address: String) -> Bool {
        (try? normalize(address)) == official
    }

    /// The host of an address, for telling the user where they sign in: `xsime.com`,
    /// `192.168.1.20:8080`. The text as it is for one that cannot be used.
    public static func shown(_ address: String) -> String {
        guard let origin = try? normalize(address), let mark = origin.range(of: "://") else { return address }
        return String(origin[mark.upperBound...])
    }

    /// A host, as `normalize` writes it, that plain HTTP may reach: this device, the private
    /// and link-local ranges, the shared range (100.64/10) and names under `.local`.
    static func isOnOwnNetwork(host: String) -> Bool {
        if host.hasPrefix("[") {
            let inside = host.dropFirst().dropLast()
            if inside == "::1" { return true }
            let first = inside.prefix { $0 != ":" }
            guard (1...4).contains(first.count), let value = Int(first, radix: 16) else { return false }
            return value & 0xfe00 == 0xfc00 || value & 0xffc0 == 0xfe80
        }
        if host == "localhost" || host.hasSuffix(".local") { return true }
        let parts = host.split(separator: ".", omittingEmptySubsequences: false)
        guard parts.count == 4 else { return false }
        var numbers: [Int] = []
        for part in parts {
            guard (1...3).contains(part.count), part.utf8.allSatisfy(isDigit), part == "0" || part.first != "0", let value = Int(part), value <= 255 else { return false }
            numbers.append(value)
        }
        switch (numbers[0], numbers[1]) {
        case (127, _), (10, _), (192, 168), (169, 254): return true
        case (172, 16...31), (100, 64...127): return true
        default: return false
        }
    }

    /// A host, as `normalize` writes it, that is this device: `localhost`, 127/8 and `::1`.
    static func isOnThisDevice(host: String) -> Bool {
        host == "localhost" || host == "[::1]" || (host.hasPrefix("127.") && isOnOwnNetwork(host: host))
    }

    private static func isDigit(_ c: UInt8) -> Bool { c >= UInt8(ascii: "0") && c <= UInt8(ascii: "9") }
    private static func isHex(_ c: UInt8) -> Bool { isDigit(c) || (c >= UInt8(ascii: "a") && c <= UInt8(ascii: "f")) }

    /// Labels of letters, digits and hyphens, joined by single dots; 253 characters at most.
    private static func isName(_ host: String) -> Bool {
        guard (1...253).contains(host.utf8.count) else { return false }
        for label in host.split(separator: ".", omittingEmptySubsequences: false) {
            guard (1...63).contains(label.utf8.count), label.first != "-", label.last != "-",
                  label.utf8.allSatisfy({ isDigit($0) || ($0 >= UInt8(ascii: "a") && $0 <= UInt8(ascii: "z")) || $0 == UInt8(ascii: "-") })
            else { return false }
        }
        return true
    }
}
