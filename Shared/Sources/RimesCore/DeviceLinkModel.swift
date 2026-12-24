import Combine
import Foundation

/// The device's state for the screens of both apps. Views render `state` and call `link`.
@MainActor
public final class DeviceLinkModel: ObservableObject {
    @Published public private(set) var state = DeviceLinkState()
    public let link: DeviceLink

    public init(link: DeviceLink) {
        self.link = link
        let show: @Sendable (DeviceLinkState) -> Void = { [weak self] state in
            guard let self else { return }
            Task { @MainActor in self.show(state) }
        }
        Task { await link.observe(show) }
    }

    private func show(_ next: DeviceLinkState) {
        // Each state comes in a task of its own, and those may overtake each other.
        if next.revision >= state.revision { state = next }
    }
}

/// A computer and a phone of one account, for previews and for working on the screens without
/// a server. Only the service between them is made up. Nothing is kept.
@MainActor
public final class DeviceLinkDemo {
    /// Set whether the account is a member, or whether the service can be reached, here.
    public let cloud: MemoryDeviceCloud
    public let computer: DeviceLinkModel
    public let phone: DeviceLinkModel

    public init(isMember: Bool = true, computerInbox: DeviceTextInbox? = nil, phoneInbox: DeviceTextInbox? = nil,
                computerSettings: SyncedSettingsSource? = nil, phoneSettings: SyncedSettingsSource? = nil) {
        cloud = MemoryDeviceCloud(isMember: isMember)
        computer = DeviceLinkModel(link: .inMemory(cloud, platform: .macos, name: "书房的 Mac", inbox: computerInbox, settings: computerSettings))
        phone = DeviceLinkModel(link: .inMemory(cloud, platform: .ios, name: "我的 iPhone", inbox: phoneInbox, settings: phoneSettings))
        for link in [computer.link, phone.link] { Task { await link.start() } }
    }

    /// Shows a code on the computer and scans it on the phone. The computer then asks.
    public func scan() async {
        await computer.link.showCode()
        guard case .showing(let code, _) = await computer.link.currentState.pairing else { return }
        await phone.link.scan(code)
    }

    /// The whole pairing, as if the user had allowed it.
    public func pair() async {
        await scan()
        for _ in 0..<100 {
            if case .asking = await computer.link.currentState.pairing { await computer.link.allowPairing() }
            if case .paired = await computer.link.currentState.pairing { break }
            try? await Task.sleep(nanoseconds: 50_000_000)
        }
        await computer.link.closePairing()
        await phone.link.closePairing()
    }
}

/// What the screens say. None of it promises more than docs/protocols/envelope.md does.
public enum DeviceLinkText {
    private static func pick(_ chinese: Bool, _ zh: String, _ en: String) -> String { chinese ? zh : en }

    /// For everything a membership is needed for. It says no more than this: nobody can buy one.
    public static func membersOnly(chinese: Bool) -> String { pick(chinese, "这是会员功能。", "This is for members.") }

    public static func signInFirst(chinese: Bool) -> String {
        pick(chinese, "登录后，可以在自己的手机和电脑之间传文字、同步设置。", "Sign in to send text between your own phone and computer, and to sync settings.")
    }

    // MARK: Devices

    public static func status(_ device: LinkedDevice, chinese: Bool) -> String {
        switch device.status {
        case .paired: return pick(chinese, "已配对", "Paired")
        case .waiting: return pick(chinese, "等待手机确认", "Waiting for the phone")
        case .away: return pick(chinese, "已配对，目前没有登录这个账号", "Paired, not signed in to this account now")
        case .unpaired: return pick(chinese, "未配对", "Not paired")
        }
    }

    public static func platform(_ platform: DevicePlatform) -> String {
        switch platform {
        case .macos: return "Mac"
        case .ios: return "iPhone"
        case .android: return "Android"
        case .windows: return "Windows"
        case .linux: return "Linux"
        }
    }

    /// Shown before a device is removed.
    public static func removal(of name: String, chinese: Bool) -> String {
        pick(chinese,
             "移除后，“\(name)”不能再和你的设备互传文字，也收不到以后同步的设置，它的登录会结束。它已经收到的内容还在它那里。以后想再用，需要重新登录并配对。",
             "“\(name)” can no longer exchange text with your devices or get settings synced from now on, and its sign-in ends. What it has already received stays on it. To use it again, sign in and pair once more.")
    }

    /// The switch a computer has for each paired phone.
    public static func typing(chinese: Bool) -> String { pick(chinese, "允许这台手机直接打字", "Let this phone type directly") }

    /// What the switch does, and when a text goes where it always went.
    public static func typingNote(chinese: Bool) -> String {
        pick(chinese, "这台手机发来的文字会直接打在光标处。光标不在输入框里、你正在打字，或者文字到晚了，就照常进 Mailbox。",
             "Text from this phone is typed at the cursor. When the cursor is in no text field, you are typing, or the text comes late, it goes to the Mailbox as usual.")
    }

    // MARK: Pairing

    public static func pairingSteps(chinese: Bool) -> String {
        pick(chinese, "在 iPhone 上打开犀术IME，登录同一个账号，在“我的设备”里扫描这个二维码。二维码 5 分钟内有效，只能用一次。",
             "On your iPhone, open XSIME, sign in to the same account and scan this code under My devices. The code is good for five minutes and works once.")
    }

    /// Asked on the computer once a phone has scanned the code.
    public static func pairingQuestion(name: String, platform: DevicePlatform, chinese: Bool) -> String {
        pick(chinese, "允许“\(name)”（\(Self.platform(platform))）和这台电脑配对？", "Pair “\(name)” (\(Self.platform(platform))) with this computer?")
    }

    /// What allowing means. The name above is the phone's own claim, so it proves nothing.
    public static func pairingConsequences(chinese: Bool) -> String {
        pick(chinese,
             "只在你自己正拿着手机扫这个二维码时才点“允许”。配对后，两台设备可以互相发文字；打开设置同步时，也共用同步的设置。收到的文字都要你确认后才会使用。",
             "Allow this only if you are scanning the code with your own phone right now. Paired devices can send each other text and, where settings sync is on, share those settings. Nothing received is used until you confirm it.")
    }

    public static func pairing(_ failure: DevicePairingFailure, chinese: Bool) -> String {
        switch failure {
        case .declined: return pick(chinese, "电脑上选择了不允许。", "The computer did not allow it.")
        case .expired: return pick(chinese, "二维码已过期，请重新配对。", "The code has expired. Start again.")
        case .clocksDiffer: return pick(chinese, "两台设备的时间相差超过 10 分钟，请把时间设为自动后再试。", "The clocks of the two devices are more than ten minutes apart. Set both to automatic and try again.")
        case .removedBefore: return pick(chinese, "这台手机以前被移除过，登录已经结束。请重新登录，再扫一次。", "This phone had been removed before, so its sign-in has ended. Sign in again, then scan once more.")
        case .computerRemovedBefore: return pick(chinese, "这台电脑以前被移除过。请在电脑上退出登录，重新登录后再扫一次。", "This computer had been removed before. Sign out and in again on it, then scan once more.")
        case .codeSeenElsewhere: return pick(chinese, "有另一台设备也用了这个二维码，这次配对已作废。请确认周围没有别人在拍屏幕，再重新配对。", "Another device used the same code, so this pairing was cancelled. Make sure nobody else can see the screen, then start again.")
        case .notACode: return pick(chinese, "这不是犀术IME 的配对二维码。", "This is not an XSIME pairing code.")
        case .needsUpdate: return pick(chinese, "电脑上的版本较新，请先更新这台设备上的犀术IME。", "The computer runs a newer version. Update XSIME on this device first.")
        case .otherAccount: return pick(chinese, "电脑没有登录同一个账号。两台设备要登录同一个账号才能配对。", "The computer is not signed in to the same account. Both devices need the same one.")
        case .storage: return pick(chinese, "配对信息没能保存，请重试。", "The pairing could not be saved. Try again.")
        case .service(let error): return service(error, retries: false, chinese: chinese)
        }
    }

    // MARK: Text

    public static func transfer(_ transfer: DeviceTransfer, chinese: Bool) -> String {
        let name = transfer.deviceName
        switch transfer.state {
        case .waiting: return pick(chinese, "还没发出，连上网络后自动发送", "Not sent yet. It goes out once there is a connection")
        case .sent: return pick(chinese, "已发出，等待“\(name)”接收", "Sent, waiting for “\(name)”")
        case .delivered: return pick(chinese, "“\(name)”已收到", "“\(name)” has it")
        case .tooLong: return pick(chinese, "“\(name)”没有收下：文字太长", "“\(name)” did not take it: too long")
        case .blocked: return pick(chinese, "“\(name)”没有收下：对方设置为不接收", "“\(name)” did not take it: it does not accept text")
        case .unsupported: return pick(chinese, "“\(name)”没有收下：对方的版本需要更新", "“\(name)” did not take it: it needs an update")
        case .uncertain: return pick(chinese, "“\(name)”没有收下，请过 10 分钟再发一次", "“\(name)” did not take it. Send it again in ten minutes")
        case .refused: return pick(chinese, "“\(name)”没有收下", "“\(name)” did not take it")
        case .expired: return pick(chinese, "7 天内没有送达，已过期", "Not delivered in seven days, and expired")
        case .failed(.recipientAway): return pick(chinese, "没有发出：“\(name)”目前没有登录这个账号", "Not sent: “\(name)” is not signed in to this account")
        case .failed(.recipientFull): return pick(chinese, "没有发出：“\(name)”还有太多内容没有接收", "Not sent: too much is waiting for “\(name)” already")
        case .failed(.tooLarge): return pick(chinese, "没有发出：文字太长", "Not sent: too long")
        case .failed(.membership): return pick(chinese, "没有发出：这是会员功能", "Not sent: this is for members")
        case .failed(.clockBehind):
            return pick(chinese, "没有发出：这台设备的时间不对，请设为自动后再发一次", "Not sent: the time on this device is wrong. Set it to automatic, then send again")
        }
    }

    public static func sending(_ error: DeviceSendError, chinese: Bool) -> String {
        switch error {
        case .empty: return pick(chinese, "没有可以发送的文字。", "There is no text to send.")
        case .tooLong: return pick(chinese, "文字太长，一次最多发送 20,000 字。", "The text is too long: at most 20,000 characters at a time.")
        case .notPaired: return pick(chinese, "还没有和那台设备配对。", "That device is not paired.")
        case .notConfirmed: return pick(chinese, "手机还没有确认配对，请在手机上打开犀术IME。", "The phone has not confirmed the pairing yet. Open XSIME on it.")
        case .membership: return membersOnly(chinese: chinese)
        case .signedOut: return pick(chinese, "请先登录。", "Sign in first.")
        case .storage: return pick(chinese, "没能保存待发送的内容，请重试。", "The text could not be saved for sending. Try again.")
        }
    }

    /// How texts are protected, and what that does not cover.
    public static func protection(chinese: Bool) -> String {
        pick(chinese,
             "文字在发出前加密，只有收件的那台设备能解开，服务器读不到内容。服务器能看到是哪些设备在收发、大小、时间和 IP 地址。对方取走后，服务器就删除这份密文；没有取走的最多保留 7 天。",
             "Text is encrypted before it leaves this device, and only the receiving device can open it; the server cannot read it. The server does see which devices send and receive, the size, the time and the IP address. It deletes the encrypted text once it is fetched, and after seven days at the latest.")
    }

    // MARK: Settings sync

    /// Beside the switch while it is off. The rest is in `syncExplanation`.
    public static func syncNote(chinese: Bool) -> String {
        pick(chinese,
             "打开后，这台设备会改成和其他设备一样的设置。加密后才上传，服务器读不到。",
             "Turned on, this device takes over the settings of your other devices. They are encrypted before they are uploaded, and the server cannot read them.")
    }

    public static func syncExplanation(chinese: Bool) -> String {
        pick(chinese,
             "打开后，这台设备会改成和其他设备一样的设置；别处没有设过的，用这台设备的。只同步列出的这些，加密后才上传，服务器读不到，只能看到大小、时间和是哪台设备改的。关闭后，服务器上的那份留给其他设备用，可以另外清空。API key、词库、剪贴板和窗口位置都不同步。",
             "Turned on, this device takes over the settings of your other devices, and adds its own where nothing has been set. Only what is listed syncs. It is encrypted before it is uploaded: the server cannot read it, and sees only its size, the time and which device changed it. Turned off, the copy on the server stays for your other devices until you clear it. API keys, dictionaries, the clipboard and window positions never sync.")
    }

    public static func sync(_ state: SettingsSyncState, hasDevices: Bool, chinese: Bool) -> String {
        switch state {
        case .off: return pick(chinese, "没有打开", "Off")
        case .working: return pick(chinese, "正在同步…", "Syncing…")
        case .upToDate: return pick(chinese, "已同步", "Up to date")
        case .waitingForKey:
            return hasDevices
                ? pick(chinese, "正在等另一台设备交来密钥。请让打开了设置同步的设备连上网络，手机上要打开犀术IME。", "Waiting for the key from another device. One where settings sync is on has to be online; on a phone, open XSIME.")
                : pick(chinese, "服务器上已有同步的设置，要先和一台打开了设置同步的设备配对才能读取。那些设备都不在了的话，可以重置同步。", "There are synced settings on the server already. Pair with a device where settings sync is on to read them. If none of those devices is left, you can reset sync.")
        case .failed(let problem):
            switch problem {
            case .rolledBack: return pick(chinese, "服务器上的设置比这台设备见过的旧，或者已经不在了，所以停止了同步。这台设备上的设置没有改动。可以重置同步。", "The settings on the server are older than what this device has seen, or gone, so sync has stopped. Nothing was changed here. You can reset sync.")
            case .needsUpdate: return pick(chinese, "同步的设置来自更新的版本，请先更新犀术IME。", "The synced settings are from a newer version. Update XSIME first.")
            case .unreadable: return pick(chinese, "服务器上的设置读不出来，这台设备上的设置没有改动。可以重置同步。", "The synced settings cannot be read. Nothing was changed here. You can reset sync.")
            case .couldNotApply: return pick(chinese, "设置没能应用，已恢复原样。", "The settings could not be applied. They are as they were.")
            case .membership: return pick(chinese, "写入同步是会员功能。已同步的设置还可以读取，会员结束 90 天后删除。", "Writing synced settings is for members. What is there can still be read, and is deleted 90 days after the membership ends.")
            case .storage: return pick(chinese, "同步状态没能保存，请稍后再试。", "The state of sync could not be saved. Try again later.")
            case .service(let error): return service(error, chinese: chinese)
            }
        }
    }

    /// Asked before sync is reset.
    public static func resetConsequences(chinese: Bool) -> String {
        pick(chinese, "服务器上现有的同步设置会被这台设备的设置取代，不能撤销。", "The synced settings on the server are replaced by this device's settings. This cannot be undone.")
    }

    /// Asked before what the service holds is deleted.
    public static func clearConsequences(chinese: Bool) -> String {
        pick(chinese,
             "服务器上同步的设置会删除，这台设备的设置同步会关闭。每台设备上现有的设置都不变。其他打开了设置同步的设备会停下来，想继续时在其中一台上重置同步。",
             "The synced settings are deleted from the server, and settings sync is turned off here. No device loses a setting. Others where it is on stop syncing; to go on, reset sync on one of them.")
    }

    // MARK: Problems

    public static func problem(_ problem: DeviceLinkProblem, chinese: Bool) -> String {
        switch problem {
        case .clock: return pick(chinese, "有内容因为时间不对还没收下。把两台设备的时间都设为自动后会再收。", "Something has not been taken in because the clocks do not match. Set both devices to automatic time, and it will be.")
        case .clockBehind: return pick(chinese, "这台设备的时间不对，请设为自动。", "The time on this device is wrong. Set it to automatic.")
        case .storage: return pick(chinese, "暂时读不到这台设备的配对信息。", "The pairing data of this device cannot be read right now.")
        case .newerData: return pick(chinese, "配对信息由更新的版本写入，请更新犀术IME。", "The pairing data was written by a newer version. Update XSIME.")
        case .service(let error): return service(error, chinese: chinese)
        }
    }

    /// `retries` is false where nothing happens unless the user tries again.
    public static func service(_ error: DeviceCloudError, retries: Bool = true, chinese: Bool) -> String {
        switch error {
        case .signedOut: return pick(chinese, "登录已失效，请重新登录。", "You have been signed out. Sign in again.")
        case .offline:
            return retries ? pick(chinese, "现在连不上服务，稍后会自动重试。", "The service cannot be reached. It is tried again by itself.")
                : pick(chinese, "现在连不上服务，请稍后再试。", "The service cannot be reached. Try again later.")
        case .busy:
            return retries ? pick(chinese, "服务正忙，稍后会自动重试。", "The service is busy. It is tried again by itself.")
                : pick(chinese, "服务正忙，请稍后再试。", "The service is busy. Try again later.")
        case .unavailable: return pick(chinese, "这个服务暂未开放。", "This service is not offered right now.")
        case .membership: return membersOnly(chinese: chinese)
        case .deviceBound: return pick(chinese, "这次登录属于另一台设备，请退出后重新登录。", "This sign-in belongs to another device. Sign out and in again.")
        case .unknownRecipient: return pick(chinese, "对方设备目前没有登录这个账号。", "The other device is not signed in to this account.")
        case .recipientFull: return pick(chinese, "对方设备还有太多内容没有接收。", "Too much is waiting for the other device already.")
        case .tooLarge: return pick(chinese, "内容太大。", "Too large.")
        case .expired: return problem(.clockBehind, chinese: chinese)
        case .notRegistered, .deviceRemoved, .staleRecord, .epochChanged: return pick(chinese, "设备登记没有完成，请重试。", "This device could not be registered. Try again.")
        case .other(let code): return pick(chinese, "操作失败（\(code)）。", "Something went wrong (\(code)).")
        }
    }
}
