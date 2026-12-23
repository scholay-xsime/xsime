import CryptoKit
import Foundation
import Security
#if os(macOS)
import IOKit
#endif

/// The device's keys as one keychain item: readable from the first unlock after a restart,
/// so that a text can arrive while the screen is locked, and never synced.
///
/// On iOS the item cannot leave the device. The Mac app has no entitlement for that keychain
/// and uses the login keychain, which backups and Migration Assistant copy: see `DeviceHost`.
public struct KeychainDeviceSecretStore: DeviceSecretStore {
    public static let defaultService = "org.scholay.rimes.devices"
    private static let account = "device-vault"

    let service: String
    let accessGroup: String?

    /// `accessGroup` shares the item between an app and its extensions (iOS). Development
    /// builds give a `service` of their own, to stay away from the keys of the installed app.
    public init(service: String = KeychainDeviceSecretStore.defaultService, accessGroup: String? = nil) {
        self.service = service
        self.accessGroup = accessGroup
    }

    private var query: [String: Any] {
        var query: [String: Any] = [kSecClass as String: kSecClassGenericPassword, kSecAttrService as String: service,
                                    kSecAttrAccount as String: Self.account, kSecAttrSynchronizable as String: false]
        if let accessGroup { query[kSecAttrAccessGroup as String] = accessGroup }
        return query
    }

    private func check(_ status: OSStatus) throws {
        guard status == errSecSuccess else { throw DeviceStorageError.unavailable }
    }

    public func read() throws -> Data? {
        var query = query
        query[kSecReturnData as String] = true
        query[kSecMatchLimit as String] = kSecMatchLimitOne
        var out: CFTypeRef?
        let status = SecItemCopyMatching(query as CFDictionary, &out)
        if status == errSecItemNotFound { return nil }
        try check(status)
        guard let data = out as? Data else { throw DeviceStorageError.unavailable }
        return data
    }

    public func write(_ data: Data) throws {
        let status = SecItemUpdate(query as CFDictionary, [kSecValueData as String: data] as CFDictionary)
        guard status == errSecItemNotFound else { return try check(status) }
        var item = query
        item[kSecValueData as String] = data
        item[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
        try check(SecItemAdd(item as CFDictionary, nil))
    }

    public func delete() throws {
        let status = SecItemDelete(query as CFDictionary)
        if status != errSecItemNotFound { try check(status) }
    }
}

public enum DeviceHost {
    /// Names this machine by a digest of its hardware number. Kept with the keys, it shows when
    /// they were carried to another Mac. Empty when the number cannot be read: then nothing that
    /// is stored may be used, or deleted. Nil on systems whose keychain rules a copy out itself.
    public static func digest() -> Data? {
        #if os(macOS)
        let service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOPlatformExpertDevice"))
        guard service != 0 else { return Data() }
        defer { IOObjectRelease(service) }
        guard let number = IORegistryEntryCreateCFProperty(service, kIOPlatformUUIDKey as CFString, kCFAllocatorDefault, 0)?.takeRetainedValue() as? String,
              !number.isEmpty
        else { return Data() }
        return Data(SHA256.hash(data: Data(("xsime-device-host-v1\0" + number).utf8)))
        #else
        return nil
        #endif
    }
}
