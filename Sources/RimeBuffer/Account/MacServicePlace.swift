import CryptoKit
import Foundation
import SystemConfiguration

/// Where this process keeps the account's sign-in and this Mac's keys as one of its devices.
///
/// The installed input method uses ~/Library/RIMES and two items of the login keychain. A
/// process whose data was sent elsewhere (a preview, a render, a smoke test) gets items named
/// after its own folders: it must never read, renew or end the sign-in the user really has.
struct MacServicePlace: Equatable {
    static let usualAccountItem = "org.scholay.rimes.service"
    static let usualDevicesItem = "org.scholay.rimes.devices"

    static let current = MacServicePlace()

    let directory: URL
    /// The keychain service names of the sign-in and of the device keys.
    let accountItem: String
    let devicesItem: String

    var refreshLock: URL { directory.appendingPathComponent("service-refresh.lock") }
    /// Exists once this Mac has been used as one of the account's devices.
    var devices: URL { directory.appendingPathComponent("devices", isDirectory: true) }

    init(environment: [String: String] = ProcessInfo.processInfo.environment) {
        func path(_ url: URL) -> String { url.standardizedFileURL.resolvingSymlinksInPath().path }
        directory = RimesPaths.localDataRoot(environment: environment)
        let used = [path(RimesPaths.userDirectory(environment: environment)), path(directory)]
        guard used.contains(where: { $0 != path(RimesPaths.userDirectory(environment: [:])) }) else {
            accountItem = Self.usualAccountItem
            devicesItem = Self.usualDevicesItem
            return
        }
        let mark = SHA256.hash(data: Data(used.joined(separator: "\n").utf8)).prefix(6).map { String(format: "%02x", $0) }.joined()
        accountItem = "\(Self.usualAccountItem).\(mark)"
        devicesItem = "\(Self.usualDevicesItem).\(mark)"
    }

    /// This Mac's name as its owner set it: what the account's list of devices shows.
    static var computerName: String {
        let name = (SCDynamicStoreCopyComputerName(nil, nil) as String?) ?? ""
        return name.isEmpty ? "Mac" : name
    }
}
