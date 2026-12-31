// `device.cpp` with RimesCore, the library of the Apple apps: the same commands and the same
// lines. For trying the two against each other through a practice service on this machine.
import Foundation
#if canImport(FoundationNetworking)
import FoundationNetworking
#endif
import RimesCore

final class Printer: @unchecked Sendable {
    static let shared = Printer()
    private let lock = NSLock()
    private var last: [String: String] = [:]
    /// Each kind of line only when it says something new.
    func print(_ word: String, _ value: Any) {
        let data = (try? JSONSerialization.data(withJSONObject: value, options: [.fragmentsAllowed, .sortedKeys, .withoutEscapingSlashes])) ?? Data()
        let text = String(decoding: data, as: UTF8.self)
        lock.lock()
        defer { lock.unlock() }
        guard last[word] != text else { return }
        last[word] = text
        FileHandle.standardOutput.write(Data("\(word) \(text)\n".utf8))
    }
}

/// For practice alone: plain files.
final class PracticeFiles: ServiceSecretStore, DeviceSecretStore, @unchecked Sendable {
    let folder: URL
    init(_ folder: URL) throws {
        self.folder = folder
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true, attributes: [.posixPermissions: 0o700])
    }
    func read(_ key: String) throws -> Data? { try? Data(contentsOf: folder.appendingPathComponent(key)) }
    func write(_ data: Data, key: String) throws { try data.write(to: folder.appendingPathComponent(key), options: .atomic) }
    func delete(_ key: String) throws { try? FileManager.default.removeItem(at: folder.appendingPathComponent(key)) }
    func read() throws -> Data? { try read("device-keys") }
    func write(_ data: Data) throws { try write(data, key: "device-keys") }
    func delete() throws { try delete("device-keys") }
}

final class Inbox: DeviceTextInbox, @unchecked Sendable {
    private let lock = NSLock(), files: PracticeFiles
    private var texts: [[String: String]]
    init(_ files: PracticeFiles) throws {
        self.files = files
        texts = try files.read("inbox.json").flatMap { try JSONSerialization.jsonObject(with: $0) as? [[String: String]] } ?? []
        show()
    }
    func receive(_ text: ReceivedDeviceText) async -> DeviceInboxAnswer { keep(text) }
    private func keep(_ text: ReceivedDeviceText) -> DeviceInboxAnswer {
        lock.lock()
        defer { lock.unlock() }
        if texts.contains(where: { $0["id"] == text.id }) { return .accepted }
        texts.append(["id": text.id, "from": text.deviceName, "title": text.title, "text": text.text])
        guard let data = try? JSONSerialization.data(withJSONObject: texts), (try? files.write(data, key: "inbox.json")) != nil else { return .later }
        show()
        return .accepted
    }
    private func show() { Printer.shared.print("texts", texts.map { $0.filter { $0.key != "id" } }) }
}

final class Settings: SyncedSettingsSource, @unchecked Sendable {
    private let lock = NSLock(), files: PracticeFiles
    private var flags: [String: Bool]
    init(_ files: PracticeFiles) throws {
        self.files = files
        flags = try files.read("settings.json").flatMap { try JSONSerialization.jsonObject(with: $0) as? [String: Bool] } ?? [:]
        Printer.shared.print("settings", flags)
    }
    func values() async throws -> [String: SyncedSettingValue] { current() }
    func apply(_ values: [String: SyncedSettingValue]) async throws { try change(values) }
    func set(_ name: String, _ isOn: Bool) throws { try change([name: .flag(isOn)]) }
    private func current() -> [String: SyncedSettingValue] {
        lock.lock()
        defer { lock.unlock() }
        return Dictionary(uniqueKeysWithValues: SyncedSettings.names.map { ($0, SyncedSettingValue.standard) }).merging(flags.mapValues { .flag($0) }) { $1 }
    }
    private func change(_ values: [String: SyncedSettingValue]) throws {
        lock.lock()
        defer { lock.unlock() }
        for (name, value) in values {
            if case .flag(let isOn) = value { flags[name] = isOn } else { flags[name] = nil }
        }
        try files.write(JSONSerialization.data(withJSONObject: flags), key: "settings.json")
        Printer.shared.print("settings", flags)
    }
}

func show(_ state: DeviceLinkState) {
    guard state.isLoaded else { return }
    let out = Printer.shared
    func word(_ status: LinkedDevice.Status) -> String { "\(status)" }
    out.print("signed-in", state.isSignedIn)
    out.print("may", ["send": state.canSend, "sync": state.canSync])
    out.print("devices", (state.devices + state.unpaired).map { ["name": $0.name, "platform": $0.platform.rawValue, "status": word($0.status)] })
    out.print("transfers", state.transfers.map { transfer -> String in
        switch transfer.state {
        case .failed: return "failed"
        case .tooLong: return "too-long"
        default: return "\(transfer.state)"
        }
    })
    var pairing = ["state": "idle", "code": "", "name": "", "error": ""]
    switch state.pairing {
    case .idle: break
    case .showing(let code, _): pairing["state"] = "showing"; pairing["code"] = code
    case .asking(let name, _): pairing["state"] = "asking"; pairing["name"] = name
    case .confirming(let name): pairing["state"] = "confirming"; pairing["name"] = name
    case .waiting: pairing["state"] = "waiting"
    case .paired(let name): pairing["state"] = "paired"; pairing["name"] = name
    case .failed(let failure): pairing["state"] = "failed"; pairing["error"] = "\(failure)"
    }
    out.print("pairing", pairing)
    var sync = ["state": "off", "error": ""]
    switch state.sync {
    case .off: break
    case .working: sync["state"] = "working"
    case .upToDate: sync["state"] = "up-to-date"
    case .waitingForKey: sync["state"] = "waiting-for-key"
    case .failed(let problem): sync["state"] = "failed"; sync["error"] = "\(problem)"
    }
    out.print("sync", sync)
    out.print("problem", state.problem.map { "\($0)" } ?? "")
}

@main struct SwiftDevice {
    static func main() async throws {
        let arguments = CommandLine.arguments
        guard arguments.count == 5, arguments[1].hasPrefix("http://127.0.0.1:"), let platform = DevicePlatform(rawValue: arguments[3]) else {
            FileHandle.standardError.write(Data("swift-device <http://127.0.0.1:port> <folder> <macos|ios> <name>\n".utf8))
            exit(2)
        }
        let address = arguments[1], name = arguments[4], folder = URL(fileURLWithPath: arguments[2], isDirectory: true)
        let files = try PracticeFiles(folder), settings = try Settings(files), inbox = try Inbox(files)
        let account = ServiceAccount(store: files, refreshLock: folder.appendingPathComponent("account.lock"))
        let link = DeviceLink(account: account, storage: DeviceLinkStorage(secrets: files, directory: folder.appendingPathComponent("devices")),
                              platform: platform, name: name, inbox: inbox, settings: settings)
        await link.observe { show($0) }
        await link.start()
        let out = Printer.shared
        @Sendable func showAccount() async {
            let known = await account.credentials()
            out.print("account", ["signedIn": known != nil, "name": known?.email ?? "", "member": known?.membership != nil, "error": ""] as [String: Any])
        }
        await showAccount()
        out.print("ready", true)
        var request: ServiceSignInRequest?
        var count = 0
        while let line = readLine() {
            let parts = line.split(separator: " ", maxSplits: 1).map(String.init), rest = parts.count > 1 ? parts[1] : ""
            do {
                switch parts.first ?? "" {
                case "quit":
                    await link.stop()
                    exit(0)
                case "signin":
                    let next = try await account.beginSignIn(address: address)
                    request = next
                    out.print("page", next.url.absoluteString)
                case "answer":
                    guard let request, let url = URL(string: rest) else { break }
                    _ = try await account.completeSignIn(request, callback: url, deviceName: name)
                    await showAccount()
                    await link.accountChanged()
                    await link.loadDevices()
                    await link.start()
                case "signout":
                    await account.signOut()
                    await link.signedOut()
                    await showAccount()
                case "account":
                    _ = try await account.refreshAccount()
                    await showAccount()
                    await link.refresh()
                case "devices": await link.loadDevices()
                case "refresh": await link.refresh()
                case "wake": await link.start()
                case "rest": await link.stop()
                case "show": await link.showCode()
                case "scan": await link.scan(rest)
                case "allow": await link.allowPairing()
                case "decline": await link.declinePairing()
                case "close": await link.closePairing()
                case "send": for device in await link.currentState.recipients { try await link.send(rest, title: "试一试", to: device.id) }
                case "remove": for device in await link.currentState.devices where device.name == rest { await link.remove(device.id) }
                case "rename": await link.rename(rest)
                case "set":
                    let words = rest.split(separator: " ").map(String.init)
                    try settings.set(words[0], words.last == "on")
                    await link.settingsChanged()
                case "sync":
                    switch rest {
                    case "on", "off": await link.setSync(rest == "on")
                    case "now": await link.refresh()
                    case "reset": await link.resetSync()
                    case "clear": try await link.clearSync()
                    default: break
                    }
                default: break
                }
            } catch { out.print("failed", "\(error)") }
            count += 1
            out.print("done", count)
        }
        await link.stop()
    }
}
