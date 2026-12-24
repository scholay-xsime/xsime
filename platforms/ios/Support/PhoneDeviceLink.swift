import RimesCore
import UIKit

extension DevicePlatform {
    var symbol: String { isComputer ? "laptopcomputer" : "iphone" }
}

extension DeviceLink {
    /// This iPhone as one of the account's devices. The app and the keyboard each make one, over
    /// the same keys and files. Only the app has a part in settings sync, and only the app keeps
    /// a connection (`start()`): the keyboard asks once when it opens (`refresh()`). The link asks
    /// for `backgroundTime` whenever it holds the lock on those files: iOS ends a process that it
    /// suspends with a lock in its hands.
    @MainActor static func onThisPhone(inbox: DeviceTextInbox, settings: SyncedSettingsSource? = nil, backgroundTime: BackgroundTime) -> DeviceLink {
        let group = (Bundle.main.object(forInfoDictionaryKey: "RIMESKeychainGroup") as? String).flatMap { $0.contains("$(") ? nil : $0 }
        let root = FileManager.default.containerURL(forSecurityApplicationGroupIdentifier: ConfigurationStore.groupID)
            ?? FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
        #if DEBUG
        // A development build takes the place of the installed app and must not use up its keys.
        let service = KeychainDeviceSecretStore.defaultService + ".development", folder = "devices-development"
        #else
        let service = KeychainDeviceSecretStore.defaultService, folder = "devices"
        #endif
        let storage = DeviceLinkStorage(secrets: KeychainDeviceSecretStore(service: service, accessGroup: group),
                                        directory: root.appendingPathComponent(folder, isDirectory: true))
        return DeviceLink(account: .sharedOnDevice(backgroundTime: backgroundTime), storage: storage, platform: .ios, name: UIDevice.current.name,
                          inbox: inbox, settings: settings, backgroundTime: backgroundTime)
    }
}
