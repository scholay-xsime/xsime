#include "device_link_text.hpp"

namespace xsime::service::device_link_text {
namespace {
std::string Pick(bool chinese, std::string zh, std::string en) { return chinese ? zh : en; }
} // namespace

std::string MembersOnly(bool chinese) { return Pick(chinese, "这是会员功能。", "This is for members."); }
std::string SignInFirst(bool chinese) { return Pick(chinese, "登录后，可以在自己的手机和电脑之间传文字、同步设置。", "Sign in to send text between your own phone and computer, and to sync settings."); }

std::string Status(const LinkedDevice& device, bool chinese) {
    switch (device.status) {
    case LinkedDevice::Status::Paired: return Pick(chinese, "已配对", "Paired");
    case LinkedDevice::Status::Waiting: return Pick(chinese, "等待手机确认", "Waiting for the phone");
    case LinkedDevice::Status::Away: return Pick(chinese, "已配对，目前没有登录这个账号", "Paired, not signed in to this account now");
    case LinkedDevice::Status::Unpaired: break;
    }
    return Pick(chinese, "未配对", "Not paired");
}

std::string PlatformName(Platform platform) {
    switch (platform) {
    case Platform::MacOs: return "Mac";
    case Platform::Ios: return "iPhone";
    case Platform::Android: return "Android";
    case Platform::Windows: return "Windows";
    case Platform::Linux: break;
    }
    return "Linux";
}

std::string Removal(const std::string& name, bool chinese) { return Pick(chinese,
                "移除后，“" + name + "”不能再和你的设备互传文字，也收不到以后同步的设置，它的登录会结束。它已经收到的内容还在它那里。以后想再用，需要重新登录并配对。",
                "“" + name + "” can no longer exchange text with your devices or get settings synced from now on, and its sign-in ends. What it has already received stays on it. To use it again, sign in and pair once more."); }

std::string PairingSteps(bool chinese) { return Pick(chinese,
                "在手机上打开犀术IME，登录同一个账号，在“我的设备”里扫描这个二维码。二维码 5 分钟内有效，只能用一次。",
                "On your phone, open XSIME, sign in to the same account and scan this code under My devices. The code is good for five minutes and works once."); }
std::string PairingQuestion(const std::string& name, Platform platform, bool chinese) { return Pick(chinese, "允许“" + name + "”（" + PlatformName(platform) + "）和这台电脑配对？", "Pair “" + name + "” (" + PlatformName(platform) + ") with this computer?"); }
std::string PairingConsequences(bool chinese) { return Pick(chinese,
                "只在你自己正拿着手机扫这个二维码时才点“允许”。配对后，两台设备可以互相发文字；打开设置同步时，也共用同步的设置。收到的文字都要你确认后才会使用。",
                "Allow this only if you are scanning the code with your own phone right now. Paired devices can send each other text and, where settings sync is on, share those settings. Nothing received is used until you confirm it."); }

std::string Pairing(const DevicePairingFailure& failure, bool chinese) {
    using Kind = DevicePairingFailure::Kind;
    switch (failure.kind) {
    case Kind::Declined: return Pick(chinese, "电脑上选择了不允许。", "The computer did not allow it.");
    case Kind::Expired: return Pick(chinese, "二维码已过期，请重新配对。", "The code has expired. Start again.");
    case Kind::ClocksDiffer: return Pick(chinese, "两台设备的时间相差超过 10 分钟，请把时间设为自动后再试。", "The clocks of the two devices are more than ten minutes apart. Set both to automatic and try again.");
    case Kind::RemovedBefore: return Pick(chinese, "这台手机以前被移除过，登录已经结束。请重新登录，再扫一次。", "This phone had been removed before, so its sign-in has ended. Sign in again, then scan once more.");
    case Kind::ComputerRemovedBefore: return Pick(chinese, "这台电脑以前被移除过。请在电脑上退出登录，重新登录后再扫一次。", "This computer had been removed before. Sign out and in again on it, then scan once more.");
    case Kind::CodeSeenElsewhere: return Pick(chinese,
                "有另一台设备也用了这个二维码，这次配对已作废。请确认周围没有别人在拍屏幕，再重新配对。",
                "Another device used the same code, so this pairing was cancelled. Make sure nobody else can see the screen, then start again.");
    case Kind::NotACode: return Pick(chinese, "这不是犀术IME 的配对二维码。", "This is not an XSIME pairing code.");
    case Kind::NeedsUpdate: return Pick(chinese, "电脑上的版本较新，请先更新这台设备上的犀术IME。", "The computer runs a newer version. Update XSIME on this device first.");
    case Kind::OtherAccount: return Pick(chinese, "电脑没有登录同一个账号。两台设备要登录同一个账号才能配对。", "The computer is not signed in to the same account. Both devices need the same one.");
    case Kind::Service:
        if (failure.error) return Service(*failure.error, chinese, false);
        break;
    case Kind::Storage: break;
    }
    return Pick(chinese, "配对信息没能保存，请重试。", "The pairing could not be saved. Try again.");
}

std::string Transfer(const DeviceTransfer& transfer, bool chinese) {
    using State = DeviceTransfer::State;
    const std::string& name = transfer.device_name;
    switch (transfer.state) {
    case State::Waiting: return Pick(chinese, "还没发出，连上网络后自动发送", "Not sent yet. It goes out once there is a connection");
    case State::Sent: return Pick(chinese, "已发出，等待“" + name + "”接收", "Sent, waiting for “" + name + "”");
    case State::Delivered: return Pick(chinese, "“" + name + "”已收到", "“" + name + "” has it");
    case State::TooLong: return Pick(chinese, "“" + name + "”没有收下：文字太长", "“" + name + "” did not take it: too long");
    case State::Blocked: return Pick(chinese, "“" + name + "”没有收下：对方设置为不接收", "“" + name + "” did not take it: it does not accept text");
    case State::Unsupported: return Pick(chinese, "“" + name + "”没有收下：对方的版本需要更新", "“" + name + "” did not take it: it needs an update");
    case State::Uncertain: return Pick(chinese, "“" + name + "”没有收下，请过 10 分钟再发一次", "“" + name + "” did not take it. Send it again in ten minutes");
    case State::Refused: return Pick(chinese, "“" + name + "”没有收下", "“" + name + "” did not take it");
    case State::Expired: return Pick(chinese, "7 天内没有送达，已过期", "Not delivered in seven days, and expired");
    case State::Failed: break;
    }
    switch (transfer.failure.value_or(TransferFailure::RecipientAway)) {
    case TransferFailure::RecipientFull: return Pick(chinese, "没有发出：“" + name + "”还有太多内容没有接收", "Not sent: too much is waiting for “" + name + "” already");
    case TransferFailure::TooLarge: return Pick(chinese, "没有发出：文字太长", "Not sent: too long");
    case TransferFailure::Membership: return Pick(chinese, "没有发出：这是会员功能", "Not sent: this is for members");
    case TransferFailure::ClockBehind: return Pick(chinese, "没有发出：这台设备的时间不对，请设为自动后再发一次", "Not sent: the time on this device is wrong. Set it to automatic, then send again");
    case TransferFailure::RecipientAway: break;
    }
    return Pick(chinese, "没有发出：“" + name + "”目前没有登录这个账号", "Not sent: “" + name + "” is not signed in to this account");
}

std::string Sending(DeviceSendError::Kind error, bool chinese) {
    using Kind = DeviceSendError::Kind;
    switch (error) {
    case Kind::Empty: return Pick(chinese, "没有可以发送的文字。", "There is no text to send.");
    case Kind::TooLong: return Pick(chinese, "文字太长，一次最多发送 20,000 字。", "The text is too long: at most 20,000 characters at a time.");
    case Kind::NotPaired: return Pick(chinese, "还没有和那台设备配对。", "That device is not paired.");
    case Kind::NotConfirmed: return Pick(chinese, "手机还没有确认配对，请在手机上打开犀术IME。", "The phone has not confirmed the pairing yet. Open XSIME on it.");
    case Kind::Membership: return MembersOnly(chinese);
    case Kind::SignedOut: return Pick(chinese, "请先登录。", "Sign in first.");
    case Kind::Storage: break;
    }
    return Pick(chinese, "没能保存待发送的内容，请重试。", "The text could not be saved for sending. Try again.");
}

std::string Protection(bool chinese) { return Pick(chinese,
                "文字在发出前加密，只有收件的那台设备能解开，服务器读不到内容。服务器能看到是哪些设备在收发、大小、时间和 IP 地址。对方取走后，服务器就删除这份密文；没有取走的最多保留 7 天。",
                "Text is encrypted before it leaves this device, and only the receiving device can open it; the server cannot read it. The server does see which devices send and receive, the size, the time and the IP address. It deletes the encrypted text once it is fetched, and after seven days at the latest."); }

std::string ClipboardSwitch(bool chinese) { return Pick(chinese, "允许我的手机取这台电脑的剪贴板", "Let my phones fetch this computer's clipboard"); }
std::string ClipboardTaken(const std::string& phone_name, bool chinese) {
    return Pick(chinese, "手机「" + phone_name + "」取了剪贴板", "Phone “" + phone_name + "” fetched the clipboard");
}
std::string ClipboardEmpty(bool chinese) { return Pick(chinese, "电脑的剪贴板里没有文字", "There is no text on the computer's clipboard"); }
std::string Clipboard(const DeviceClipboardError& failure, bool chinese) {
    using Kind = DeviceClipboardError::Kind;
    switch (failure.kind) {
    case Kind::Off: return Pick(chinese, "这台电脑没有打开“允许手机取剪贴板”", "This computer does not let phones fetch its clipboard");
    case Kind::NotPaired: return Pick(chinese, "这台电脑没有和这台手机配对", "This computer is not paired with this phone");
    case Kind::Busy: return Pick(chinese, "取得太频繁，请稍等再试", "Too often. Try again in a moment");
    case Kind::Stale: return Pick(chinese, "请求到得太晚。请把两台设备的时间都设为自动", "The request came too late. Set both devices to automatic time");
    case Kind::Unavailable:
        return Pick(chinese, "这台电脑现在取不到剪贴板，可能在锁屏或正在输入密码", "The computer's clipboard cannot be read now. It may be locked, or a password is being typed");
    case Kind::Refused: return Pick(chinese, "电脑没有给出剪贴板", "The computer did not give its clipboard");
    case Kind::NeedsUpdate: return Pick(chinese, "这台电脑上的犀术IME 需要更新", "XSIME on this computer needs an update");
    case Kind::NoAnswer: return Pick(chinese, "电脑没有回应", "The computer did not answer");
    case Kind::SignedOut: return Sending(DeviceSendError::Kind::SignedOut, chinese);
    case Kind::Membership: return MembersOnly(chinese);
    case Kind::UnknownComputer: return Pick(chinese, "还没有和那台电脑配对。", "That computer is not paired.");
    case Kind::Pending: return Pick(chinese, "正在取，请稍等", "Already fetching");
    case Kind::Storage: return Problem({DeviceLinkProblem::Kind::Storage}, chinese);
    case Kind::Service: break;
    }
    return failure.error ? Service(*failure.error, chinese, false) : Pick(chinese, "电脑没有给出剪贴板", "The computer did not give its clipboard");
}

std::string SyncNote(bool chinese) { return Pick(chinese,
                "打开后，这台设备会改成和其他设备一样的设置。加密后才上传，服务器读不到。",
                "Turned on, this device takes over the settings of your other devices. They are encrypted before they are uploaded, and the server cannot read them."); }
std::string SyncExplanation(bool chinese) { return Pick(chinese,
                "打开后，这台设备会改成和其他设备一样的设置；别处没有设过的，用这台设备的。只同步列出的这些，加密后才上传，服务器读不到，只能看到大小、时间和是哪台设备改的。关闭后，服务器上的那份留给其他设备用，可以另外清空。API key、词库、剪贴板和窗口位置都不同步。",
                "Turned on, this device takes over the settings of your other devices, and adds its own where nothing has been set. Only what is listed syncs. It is encrypted before it is uploaded: the server cannot read it, and sees only its size, the time and which device changed it. Turned off, the copy on the server stays for your other devices until you clear it. API keys, dictionaries, the clipboard and window positions never sync."); }

std::string Sync(const SettingsSyncState& state, bool has_devices, bool chinese) {
    switch (state.kind) {
    case SettingsSyncState::Kind::Off: return Pick(chinese, "没有打开", "Off");
    case SettingsSyncState::Kind::Working: return Pick(chinese, "正在同步…", "Syncing…");
    case SettingsSyncState::Kind::UpToDate: return Pick(chinese, "已同步", "Up to date");
    case SettingsSyncState::Kind::WaitingForKey:
        if (has_devices) return Pick(chinese,
                "正在等另一台设备交来密钥。请让打开了设置同步的设备连上网络，手机上要打开犀术IME。",
                "Waiting for the key from another device. One where settings sync is on has to be online; on a phone, open XSIME.");
        return Pick(chinese,
                "服务器上已有同步的设置，要先和一台打开了设置同步的设备配对才能读取。那些设备都不在了的话，可以重置同步。",
                "There are synced settings on the server already. Pair with a device where settings sync is on to read them. If none of those devices is left, you can reset sync.");
    case SettingsSyncState::Kind::Failed: break;
    }
    using Kind = SettingsSyncProblem::Kind;
    switch (state.problem ? state.problem->kind : Kind::Storage) {
    case Kind::RolledBack: return Pick(chinese,
                "服务器上的设置比这台设备见过的旧，或者已经不在了，所以停止了同步。这台设备上的设置没有改动。可以重置同步。",
                "The settings on the server are older than what this device has seen, or gone, so sync has stopped. Nothing was changed here. You can reset sync.");
    case Kind::NeedsUpdate: return Pick(chinese, "同步的设置来自更新的版本，请先更新犀术IME。", "The synced settings are from a newer version. Update XSIME first.");
    case Kind::Unreadable: return Pick(chinese, "服务器上的设置读不出来，这台设备上的设置没有改动。可以重置同步。", "The synced settings cannot be read. Nothing was changed here. You can reset sync.");
    case Kind::CouldNotApply: return Pick(chinese, "设置没能应用，已恢复原样。", "The settings could not be applied. They are as they were.");
    case Kind::Membership: return Pick(chinese,
                "写入同步是会员功能。已同步的设置还可以读取，会员结束 90 天后删除。",
                "Writing synced settings is for members. What is there can still be read, and is deleted 90 days after the membership ends.");
    case Kind::Service:
        if (state.problem->error) return Service(*state.problem->error, chinese);
        break;
    case Kind::Storage: break;
    }
    return Pick(chinese, "同步状态没能保存，请稍后再试。", "The state of sync could not be saved. Try again later.");
}

std::string ResetConsequences(bool chinese) { return Pick(chinese, "服务器上现有的同步设置会被这台设备的设置取代，不能撤销。", "The synced settings on the server are replaced by this device's settings. This cannot be undone."); }
std::string ClearConsequences(bool chinese) { return Pick(chinese,
                "服务器上同步的设置会删除，这台设备的设置同步会关闭。每台设备上现有的设置都不变。其他打开了设置同步的设备会停下来，想继续时在其中一台上重置同步。",
                "The synced settings are deleted from the server, and settings sync is turned off here. No device loses a setting. Others where it is on stop syncing; to go on, reset sync on one of them."); }

std::string Problem(const DeviceLinkProblem& problem, bool chinese) {
    using Kind = DeviceLinkProblem::Kind;
    switch (problem.kind) {
    case Kind::Clock: return Pick(chinese,
                "有内容因为时间不对还没收下。把两台设备的时间都设为自动后会再收。",
                "Something has not been taken in because the clocks do not match. Set both devices to automatic time, and it will be.");
    case Kind::ClockBehind: return Pick(chinese, "这台设备的时间不对，请设为自动。", "The time on this device is wrong. Set it to automatic.");
    case Kind::NewerData: return Pick(chinese, "配对信息由更新的版本写入，请更新犀术IME。", "The pairing data was written by a newer version. Update XSIME.");
    case Kind::Service:
        if (problem.error) return Service(*problem.error, chinese);
        break;
    case Kind::Storage: break;
    }
    return Pick(chinese, "暂时读不到这台设备的配对信息。", "The pairing data of this device cannot be read right now.");
}

std::string Service(const CloudError& error, bool chinese, bool retries) {
    using Kind = CloudError::Kind;
    switch (error.kind) {
    case Kind::SignedOut: return Pick(chinese, "登录已失效，请重新登录。", "You have been signed out. Sign in again.");
    case Kind::Offline:
        if (retries) return Pick(chinese, "现在连不上服务，稍后会自动重试。", "The service cannot be reached. It is tried again by itself.");
        return Pick(chinese, "现在连不上服务，请稍后再试。", "The service cannot be reached. Try again later.");
    case Kind::Busy:
        if (retries) return Pick(chinese, "服务正忙，稍后会自动重试。", "The service is busy. It is tried again by itself.");
        return Pick(chinese, "服务正忙，请稍后再试。", "The service is busy. Try again later.");
    case Kind::Unavailable: return Pick(chinese, "这个服务暂未开放。", "This service is not offered right now.");
    case Kind::Membership: return MembersOnly(chinese);
    case Kind::DeviceBound: return Pick(chinese, "这次登录属于另一台设备，请退出后重新登录。", "This sign-in belongs to another device. Sign out and in again.");
    case Kind::UnknownRecipient: return Pick(chinese, "对方设备目前没有登录这个账号。", "The other device is not signed in to this account.");
    case Kind::RecipientFull: return Pick(chinese, "对方设备还有太多内容没有接收。", "Too much is waiting for the other device already.");
    case Kind::TooLarge: return Pick(chinese, "内容太大。", "Too large.");
    case Kind::Expired: return Problem({DeviceLinkProblem::Kind::ClockBehind}, chinese);
    case Kind::NotRegistered:
    case Kind::DeviceRemoved:
    case Kind::StaleRecord:
    case Kind::EpochChanged: return Pick(chinese, "设备登记没有完成，请重试。", "This device could not be registered. Try again.");
    case Kind::Other: break;
    }
    return Pick(chinese, "操作失败（" + error.code + "）。", "Something went wrong (" + error.code + ").");
}

} // namespace xsime::service::device_link_text
