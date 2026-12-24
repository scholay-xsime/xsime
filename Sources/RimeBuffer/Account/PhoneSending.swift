import AppKit
import RimesCore

/// "发送到手机": what the Buffer, a Capsule entry and a text in the Mailbox offer once a phone is
/// paired with this Mac. Nothing leaves this Mac without the user choosing it here.
@MainActor
struct PhoneSending {
    typealias Report = @MainActor (_ text: String, _ isProblem: Bool) -> Void

    static let symbol = "iphone"

    let phones: [LinkedDevice]
    /// Sending is for members.
    let isAllowed: Bool
    private let link: DeviceLink

    /// Nil while no phone is paired: whoever does not use this never sees it. A text that came
    /// from a phone is not offered to that phone again.
    init?(_ source: MacAccount, except device: String? = nil) {
        let state = source.devices.state
        phones = state.phones.filter { $0.id.text != device }
        guard !phones.isEmpty else { return nil }
        isAllowed = state.canSend
        link = source.link
    }

    static var current: PhoneSending? { PhoneSending(.shared) }

    var title: String { isAllowed ? "发送到手机" : "发送到手机（会员功能）" }
    var help: String {
        guard isAllowed else { return DeviceLinkText.membersOnly(chinese: true) }
        return phones.count == 1 ? "发送到“\(phones[0].name)”" : "发送到手机"
    }

    // MARK: Offering it

    /// One phone gets the text at once. Of several, the user picks one from a submenu. Text and
    /// subject are those of the moment it is sent.
    func menuItem(subject: @autoclosure @escaping () -> String = "", report: Report? = nil, text: @escaping () -> String?) -> NSMenuItem {
        let item = CapsuleCardMenu.item(title, Self.symbol, isAllowed) { [phones] in send(text(), subject: subject(), to: phones[0], report: report) }
        if isAllowed, phones.count > 1 { item.submenu = menu(subject: subject, report: report, text: text) }
        item.toolTip = help
        return item
    }

    /// The same for a button, with the choice in a menu below it.
    func send(from button: NSView, subject: @autoclosure @escaping () -> String = "", report: Report? = nil, text: @escaping () -> String?) {
        guard isAllowed else { return }
        guard phones.count > 1 else { return send(text(), subject: subject(), to: phones[0], report: report) }
        menu(subject: subject, report: report, text: text)
            .popUp(positioning: nil, at: NSPoint(x: 0, y: button.isFlipped ? button.bounds.maxY + 4 : -4), in: button)
    }

    private func menu(subject: @escaping () -> String, report: Report?, text: @escaping () -> String?) -> NSMenu {
        CapsuleCardMenu.make(phones.map { phone in
            (phone.name, Self.symbol, true, { send(text(), subject: subject(), to: phone, report: report) })
        })
    }

    // MARK: Sending

    /// What was sent last: a double click asks for one text, not for two.
    private static var last: (hash: Int, at: Date)?

    private func send(_ text: String?, subject: String, to phone: LinkedDevice, report: Report?) {
        let report = report ?? Self.toast()
        guard let text else { return report(DeviceLinkText.sending(.empty, chinese: true), true) }
        var hasher = Hasher()
        hasher.combine(text)
        hasher.combine(phone.id)
        let hash = hasher.finalize(), now = Date()
        if let last = Self.last, last.hash == hash, now.timeIntervalSince(last.at) < 1 { return }
        Self.last = (hash, now)

        let slow = Task {
            try await Task.sleep(nanoseconds: 1_000_000_000)
            report("正在发送到“\(phone.name)”…", false)
        }
        Task {
            let result = await result(of: text, subject: subject, to: phone)
            slow.cancel()
            report(result.text, result.isProblem)
        }
    }

    /// Sends the text and says what became of it.
    func result(of text: String, subject: String, to phone: LinkedDevice) async -> (text: String, isProblem: Bool) {
        do {
            let transfer = try await link.send(text, title: subject, to: phone.id)
            let isFine = [.waiting, .sent, .delivered].contains(transfer.state)
            return (DeviceLinkText.transfer(transfer, chinese: true), !isFine)
        } catch {
            return (DeviceLinkText.sending(error as? DeviceSendError ?? .storage, chinese: true), true)
        }
    }

    /// Tells the outcome near the bottom of the screen, above a window that is there. The smoke
    /// test has a place of its own for it.
    static var showToast: (_ text: String, _ isProblem: Bool, _ above: NSRect?) -> Void = { text, isProblem, frame in
        isProblem ? ClipboardCopyToast.notice(text, above: frame) : ClipboardCopyToast.show(text, symbolName: symbol, above: frame, duration: 1.8)
    }

    static func toast(above window: NSWindow? = nil) -> Report {
        { [weak window] text, isProblem in showToast(text, isProblem, window.flatMap { $0.isVisible ? $0.frame : nil }) }
    }
}
