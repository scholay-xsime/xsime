import Foundation
import dnssd

/// Hosted mail on a custom domain (e.g. pm@example.com on Aliyun enterprise mail)
/// cannot be recognized from the address. Its MX records name the provider.
enum MailDomainDetector {
    static func preset(for address: String, timeout: TimeInterval = 4) async -> MailProviderPreset? {
        if let direct = MailProviderPreset.match(address: address) { return direct }
        guard let domain = address.split(separator: "@").last.map(String.init), domain.contains(".") else { return nil }
        let hosts = await mxHosts(domain: domain, timeout: timeout)
        return MailProviderPreset.match(mxHosts: hosts)
    }

    private final class Lookup {
        var hosts: [String] = []
        var continuation: CheckedContinuation<[String], Never>?
        var reference: DNSServiceRef?
        func finish() {
            guard let continuation else { return }
            self.continuation = nil
            if let reference { DNSServiceRefDeallocate(reference); self.reference = nil }
            continuation.resume(returning: hosts)
        }
    }

    static func mxHosts(domain: String, timeout: TimeInterval) async -> [String] {
        let queue = DispatchQueue(label: "org.scholay.rimes.mail.mx")
        return await withCheckedContinuation { continuation in
            queue.async {
                let lookup = Lookup()
                lookup.continuation = continuation
                let context = Unmanaged.passRetained(lookup).toOpaque()
                let callback: DNSServiceQueryRecordReply = { _, flags, _, error, _, _, _, length, data, _, context in
                    guard let context else { return }
                    let lookup = Unmanaged<Lookup>.fromOpaque(context).takeUnretainedValue()
                    if error == kDNSServiceErr_NoError, let data, length > 2 {
                        let bytes = Array(UnsafeBufferPointer(start: data.assumingMemoryBound(to: UInt8.self), count: Int(length)))
                        if let name = MailDomainDetector.decodeName(Array(bytes.dropFirst(2))) { lookup.hosts.append(name) }
                    }
                    if error != kDNSServiceErr_NoError || flags & DNSServiceFlags(kDNSServiceFlagsMoreComing) == 0 { lookup.finish() }
                }
                var reference: DNSServiceRef?
                let status = DNSServiceQueryRecord(&reference, 0, 0, domain, UInt16(kDNSServiceType_MX), UInt16(kDNSServiceClass_IN), callback, context)
                guard status == kDNSServiceErr_NoError, let reference else {
                    lookup.finish(); Unmanaged<Lookup>.fromOpaque(context).release(); return
                }
                lookup.reference = reference
                DNSServiceSetDispatchQueue(reference, queue)
                queue.asyncAfter(deadline: .now() + timeout) {
                    lookup.finish()
                    Unmanaged<Lookup>.fromOpaque(context).release()
                }
            }
        }
    }

    /// Decodes an uncompressed DNS wire-format name (length-prefixed labels).
    static func decodeName(_ bytes: [UInt8]) -> String? {
        var labels: [String] = []
        var index = 0
        while index < bytes.count {
            let length = Int(bytes[index])
            if length == 0 { break }
            guard length < 64, index + 1 + length <= bytes.count else { return nil }
            labels.append(String(decoding: bytes[(index + 1)...(index + length)], as: UTF8.self))
            index += 1 + length
        }
        return labels.isEmpty ? nil : labels.joined(separator: ".").lowercased()
    }
}
