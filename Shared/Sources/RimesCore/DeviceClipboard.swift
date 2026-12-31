import Foundation

// A phone fetches the text on a computer's clipboard, when its user asks for it and the
// computer's user has allowed it: docs/architecture/clipboard-fetch.md.

// MARK: What both sides see

/// One text from a computer's clipboard, or from its clipboard history.
public struct DeviceClipboardItem: Equatable, Sendable, CustomStringConvertible, CustomDebugStringConvertible, CustomReflectable {
    public let text: String
    /// When it was copied, if the computer knows.
    public let copiedAt: Date?

    public init(text: String, copiedAt: Date? = nil) {
        self.text = text
        self.copiedAt = copiedAt
    }

    /// Never prints the text.
    public var description: String { "DeviceClipboardItem" }
    public var debugDescription: String { description }
    public var customMirror: Mirror { Mirror(self, children: [:]) }
}

/// Why a computer gives nothing. The numbers are those of the document.
public enum DeviceClipboardRefusal: UInt8, Equatable, Sendable {
    /// Its switch is off.
    case off = 1
    /// It does not give its clipboard to the device that asked: that is no phone, or this is no computer.
    case notPaired
    /// The same phone asked a moment ago.
    case busy
    /// The request was not made just now, or may have been here before.
    case stale
    /// The clipboard cannot be read now: the screen is locked, or a password is being typed.
    case unavailable
    /// A reason a newer version gives.
    case other = 255

    /// The name in the document, the test vectors and the log.
    public var name: String {
        switch self {
        case .off: return "off"
        case .notPaired: return "not_paired"
        case .busy: return "busy"
        case .stale: return "stale"
        case .unavailable: return "unavailable"
        case .other: return "other"
        }
    }
}

/// What a computer answers.
enum DeviceClipboardAnswer: Equatable, Sendable {
    case items([DeviceClipboardItem])
    case refused(DeviceClipboardRefusal)

    func write(to writer: inout ByteWriter) throws {
        switch self {
        case .refused(let refusal):
            writer.integer(refusal.rawValue)
            writer.integer(UInt8(0))
        case .items(let items):
            guard items.count <= DeviceClipboard.maximumItems else { throw DeviceProtocolError.badContent }
            writer.integer(UInt8(0))
            writer.integer(UInt8(items.count))
            for item in items {
                let bytes = Data(item.text.utf8)
                guard (1...DeviceMessage.maximumTextBytes).contains(bytes.count) else { throw DeviceProtocolError.badContent }
                writer.integer(DeviceClipboard.seconds(item.copiedAt))
                writer.integer(UInt32(bytes.count))
                writer.raw(bytes)
            }
        }
    }

    init(reading reader: inout ByteReader) throws {
        let status = try reader.integer(UInt8.self), count = Int(try reader.integer(UInt8.self))
        guard status == 0 else {
            guard count == 0 else { throw DeviceProtocolError.badContent }
            self = .refused(DeviceClipboardRefusal(rawValue: status) ?? .other)
            return
        }
        guard count <= DeviceClipboard.maximumItems else { throw DeviceProtocolError.badContent }
        var items: [DeviceClipboardItem] = []
        for _ in 0..<count {
            let copied = try reader.integer(UInt64.self), length = try reader.integer(UInt32.self)
            guard length >= 1, length <= UInt32(DeviceMessage.maximumTextBytes) else { throw DeviceProtocolError.badContent }
            let text = try ByteReader.text(reader.raw(Int(length)))
            // A time no date can hold is as good as none.
            items.append(DeviceClipboardItem(text: text, copiedAt: copied == 0 || copied > 1 << 40 ? nil : Date(timeIntervalSince1970: TimeInterval(copied))))
        }
        self = .items(items)
    }
}

extension DeviceClipboardAnswer: Unprintable {}

enum DeviceClipboard {
    static let maximumItems = 10
    /// The longest content an envelope holds, in whole blocks.
    static let maximumContentBytes = (DeviceEnvelope.maximumLength - DeviceEnvelope.headerLength - 16 - 64) / DeviceMessage.block * DeviceMessage.block
    /// How old a request may be by the computer's clock. Later it is not what the user is waiting for.
    static let freshSeconds: UInt64 = 120
    /// How long the service keeps a request or an answer. Neither is of any use later.
    static let serviceLifetime: TimeInterval = 120
    /// How long another process of the app leaves an answer alone for the one that asked.
    static let askLifetime: UInt64 = 30
    /// Kind, the request's number, status and count.
    private static let overhead = 1 + DeviceEnvelope.idLength + 1 + 1
    /// Time and length.
    private static let itemOverhead = 8 + 4

    static func seconds(_ date: Date?) -> UInt64 {
        guard let time = date?.timeIntervalSince1970, time >= 1, time < Double(1 << 40) else { return 0 }
        return UInt64(time)
    }

    /// Nothing but white space, by the Unicode property of that name.
    static func isBlank(_ text: String) -> Bool { text.unicodeScalars.allSatisfy(\.properties.isWhitespace) }

    /// What a computer answers with, of the texts it could give, in their order. Blank texts,
    /// texts that are too long and repeated ones are left out. The list ends where the number
    /// asked for is reached, or at the first text the answer has no room for: no text is cut short.
    static func fitting(_ offered: [DeviceClipboardItem], limit: Int) -> [DeviceClipboardItem] {
        var kept: [DeviceClipboardItem] = [], seen = Set<String>(), size = overhead
        let limit = min(limit, maximumItems)
        for item in offered {
            let bytes = item.text.utf8.count
            if isBlank(item.text) || bytes > DeviceMessage.maximumTextBytes || item.text.count > DeviceLink.maximumCharacters || seen.contains(item.text) { continue }
            if kept.count >= limit || size + itemOverhead + bytes > maximumContentBytes { break }
            kept.append(item)
            seen.insert(item.text)
            size += itemOverhead + bytes
        }
        return kept
    }
}

// MARK: The computer's side

/// A phone of the account asks for the clipboard. Its name is its own claim.
public struct DeviceClipboardRequest: Equatable, Sendable {
    public let device: DeviceID
    public let deviceName: String
    public let platform: DevicePlatform
    /// How many texts it wants at most.
    public let limit: Int
}

/// How one request was answered. There is nothing of the clipboard in it: this may be logged.
public struct DeviceClipboardReport: Equatable, Sendable {
    /// The start of the request's number.
    public let id: String
    public let deviceName: String
    /// How many texts were given.
    public let count: Int
    public let refusal: DeviceClipboardRefusal?
    /// Whether the service took the answer.
    public let wasSent: Bool

    /// All that is ever written down about a request.
    public var logLine: String {
        "clipboard-fetch id=\(id) " + (refusal.map { "refused=\($0.name)" } ?? "count=\(count)") + (wasSent ? "" : " unsent")
    }
}

/// The clipboard of this computer, for the phones of its user. A device without one answers
/// that it gives nothing.
public protocol DeviceClipboardSource: Sendable {
    /// Whether the user has allowed this on this computer. Off unless they turned it on.
    func allowsClipboardFetch() async -> Bool
    /// The texts to give, read now: what is on the clipboard first, then recent texts of the
    /// clipboard history. Nothing that is marked as concealed, nothing that is not text. Nil
    /// when the clipboard cannot be read at this moment. Only called while it is allowed.
    func clipboardTexts(for request: DeviceClipboardRequest) async -> [DeviceClipboardItem]?
    /// Called once for every request that was answered, with or without texts.
    func answered(_ report: DeviceClipboardReport) async
}

// MARK: The phone's side

/// Why the phone has no texts to show.
public enum DeviceClipboardFailure: Error, Equatable, Sendable {
    // What the computer said.
    case off, notPaired, busy, stale, unavailable
    /// It gave nothing, for a reason this version does not know.
    case refused
    /// The computer runs a version that cannot do this.
    case needsUpdate
    /// Nothing came back in time.
    case noAnswer
    // Not sent.
    case signedOut
    case membership
    /// Not a computer this phone is paired with.
    case unknownComputer
    /// That computer is being asked already.
    case pending
    case storage
    /// The service did not take the request.
    case service(DeviceCloudError)

    init(_ refusal: DeviceClipboardRefusal) {
        switch refusal {
        case .off: self = .off
        case .notPaired: self = .notPaired
        case .busy: self = .busy
        case .stale: self = .stale
        case .unavailable: self = .unavailable
        case .other: self = .refused
        }
    }
}

extension DeviceLinkText {
    private static func pick(_ chinese: Bool, _ zh: String, _ en: String) -> String { chinese ? zh : en }

    /// The switch on a computer.
    public static func clipboardSwitch(chinese: Bool) -> String {
        pick(chinese, "允许我的手机取这台电脑的剪贴板", "Let my phones fetch this computer's clipboard")
    }

    /// What a computer shows, for a moment, when a phone has fetched its clipboard.
    public static func clipboardFetched(by name: String, chinese: Bool) -> String {
        pick(chinese, "手机「\(name)」取了剪贴板", "Phone “\(name)” fetched the clipboard")
    }

    /// The computer answered, and has no text to give.
    public static func clipboardEmpty(chinese: Bool) -> String {
        pick(chinese, "电脑的剪贴板里没有文字", "There is no text on the computer's clipboard")
    }

    public static func clipboard(_ failure: DeviceClipboardFailure, chinese: Bool) -> String {
        switch failure {
        case .off: return pick(chinese, "这台电脑没有打开“允许手机取剪贴板”", "This computer does not let phones fetch its clipboard")
        case .notPaired: return pick(chinese, "这台电脑没有和这台手机配对", "This computer is not paired with this phone")
        case .busy: return pick(chinese, "取得太频繁，请稍等再试", "Too often. Try again in a moment")
        case .stale: return pick(chinese, "请求到得太晚。请把两台设备的时间都设为自动", "The request came too late. Set both devices to automatic time")
        case .unavailable:
            return pick(chinese, "这台电脑现在取不到剪贴板，可能在锁屏或正在输入密码", "The computer's clipboard cannot be read now. It may be locked, or a password is being typed")
        case .refused: return pick(chinese, "电脑没有给出剪贴板", "The computer did not give its clipboard")
        case .needsUpdate: return pick(chinese, "这台电脑上的犀术IME 需要更新", "XSIME on this computer needs an update")
        case .noAnswer: return pick(chinese, "电脑没有回应", "The computer did not answer")
        case .signedOut: return pick(chinese, "请先登录。", "Sign in first.")
        case .membership: return membersOnly(chinese: chinese)
        case .unknownComputer: return pick(chinese, "还没有和那台电脑配对。", "That computer is not paired.")
        case .pending: return pick(chinese, "正在取，请稍等", "Already fetching")
        case .storage: return pick(chinese, "暂时读不到这台设备的配对信息。", "The pairing data of this device cannot be read right now.")
        case .service(let error): return service(error, retries: false, chinese: chinese)
        }
    }
}

// MARK: Asking and answering

/// A request that came in, and what is known about it before the clipboard is looked at.
struct ClipboardAsk: Sendable {
    let id: Data
    let sender: DeviceRecord
    let limit: Int
    /// Why it gets no texts, if that is settled already.
    let refusal: DeviceClipboardRefusal?
}

/// A request this process waits on. The answer may be here before anybody waits for it.
struct ClipboardWaiter {
    let computer: DeviceID
    var result: Result<[DeviceClipboardItem], DeviceClipboardFailure>?
    var continuation: CheckedContinuation<Result<[DeviceClipboardItem], DeviceClipboardFailure>, Never>?
}

enum ClipboardOwner {
    /// This process asked that very device.
    case here
    /// Another process of this app asked.
    case elsewhere
    case nobody
}

extension DeviceLink {
    /// How long the phone waits for the computer, in the paces of this device: eight seconds.
    private var clipboardWait: TimeInterval { pace * 4 }
    /// How long a phone has to wait before it may ask a computer again: two seconds.
    private var clipboardInterval: TimeInterval { pace }

    // MARK: The phone

    /// Asks a paired computer for the text on its clipboard, and waits for its answer for about
    /// eight seconds. Only call this when the user has just asked for it: never when a page
    /// appears, never on a timer. Throws `DeviceClipboardFailure`.
    ///
    /// What comes back is in memory only. Nothing of it is kept here, and nothing is typed.
    public func requestClipboard(from computer: DeviceID, limit: Int = 10) async throws -> [DeviceClipboardItem] {
        let limit = min(max(limit, 1), DeviceClipboard.maximumItems)
        guard !clipboardAsking.contains(computer) else { throw DeviceClipboardFailure.pending }
        clipboardAsking.insert(computer)
        defer { clipboardAsking.remove(computer) }
        guard await cloud.entitlements() != nil else { throw DeviceClipboardFailure.signedOut }

        let sealed: SealedDeviceEnvelope
        do {
            sealed = try await locked { link, stored in
                // Trust is what this device has stored, never the service's list.
                guard stored.peer(computer)?.confirmed == true, let record = stored.record(of: computer), record.platform.isComputer else {
                    throw DeviceClipboardFailure.unknownComputer
                }
                let sealed = try DeviceEnvelope.seal(.clipboardRequest(limit: limit), from: stored.identity(), to: record, now: link.now())
                // So that the app and its keyboard do not take each other's answer.
                try link.storage.setClipboardAsk(sealed.id, isOpen: true, now: link.clock)
                return sealed
            }
        } catch let failure as DeviceClipboardFailure {
            throw failure
        } catch DeviceCloudError.notRegistered {
            throw DeviceClipboardFailure.unknownComputer
        } catch {
            throw DeviceClipboardFailure.storage
        }

        // Before it is sent: the answer may be here before the service has said that it took the request.
        clipboardWaiters[sealed.id] = ClipboardWaiter(computer: computer)
        let result: Result<[DeviceClipboardItem], DeviceClipboardFailure>
        do {
            try await register()
            let cloud = cloud, expiry = now().addingTimeInterval(DeviceClipboard.serviceLifetime)
            // Once, and in a task of its own: a page that closes must not leave it half sent.
            try await Task { try await cloud.send(sealed.bytes, id: sealed.id, to: computer, expiresAt: expiry) }.value
            result = await clipboardAnswer(to: sealed.id)
        } catch DeviceCloudError.membership {
            result = .failure(.membership)
        } catch DeviceCloudError.signedOut {
            result = .failure(.signedOut)
        } catch let error as DeviceCloudError {
            result = .failure(.service(error))
        } catch {
            result = .failure(.storage)
        }
        clipboardWaiters[sealed.id] = nil
        _ = try? await locked { link, _ in try link.storage.setClipboardAsk(sealed.id, isOpen: false, now: link.clock) }
        return try result.map { Array($0.prefix(limit)) }.get()
    }

    /// Waits until the request is settled. A process with a connection hears of the answer by
    /// itself; one without, a keyboard, has to ask.
    private func clipboardAnswer(to id: Data) async -> Result<[DeviceClipboardItem], DeviceClipboardFailure> {
        if let early = clipboardWaiters[id]?.result { return early }
        let pause = pace, wait = clipboardWait
        let polling = Task { [weak self] in
            var delay = pause / 2
            while !Task.isCancelled {
                try? await Task.sleep(nanoseconds: UInt64(delay * 1_000_000_000))
                guard !Task.isCancelled else { return }
                await self?.fetch()
                delay = pause
            }
        }
        let timeout = Task { [weak self] in
            try? await Task.sleep(nanoseconds: UInt64(wait * 1_000_000_000))
            guard !Task.isCancelled else { return }
            await self?.settleClipboard(id, .failure(.noAnswer))
        }
        defer {
            polling.cancel()
            timeout.cancel()
        }
        return await withCheckedContinuation { continuation in
            if let early = clipboardWaiters[id]?.result {
                continuation.resume(returning: early)
            } else if clipboardWaiters[id] != nil {
                clipboardWaiters[id]?.continuation = continuation
            } else {
                continuation.resume(returning: .failure(.noAnswer))
            }
        }
    }

    /// The first answer stands.
    func settleClipboard(_ id: Data, _ result: Result<[DeviceClipboardItem], DeviceClipboardFailure>) {
        guard var waiter = clipboardWaiters[id], waiter.result == nil else { return }
        waiter.result = result
        let continuation = waiter.continuation
        waiter.continuation = nil
        clipboardWaiters[id] = waiter
        continuation?.resume(returning: result)
    }

    func settleClipboard(_ id: Data, with answer: DeviceClipboardAnswer) {
        switch answer {
        case .items(let items): settleClipboard(id, .success(items))
        case .refused(let refusal): settleClipboard(id, .failure(DeviceClipboardFailure(refusal)))
        }
    }

    /// A computer that does not know the request says so in a receipt.
    func settleClipboard(_ id: Data, with receipt: DeviceReceipt) {
        switch receipt {
        case .rejected(.unsupported): settleClipboard(id, .failure(.needsUpdate))
        case .rejected: settleClipboard(id, .failure(.refused))
        case .accepted, .ignored: break
        }
    }

    /// Whose request an answer, or a receipt, belongs to. Call it while locked.
    func clipboardOwner(of request: Data, from sender: DeviceID) throws -> ClipboardOwner {
        if let waiter = clipboardWaiters[request] { return waiter.computer == sender ? .here : .nobody }
        return try storage.clipboardAsks(now: clock).contains(request) ? .elsewhere : .nobody
    }

    // MARK: The computer

    /// Answers a request, once, and never with silence: the phone has to be able to say why.
    /// The clipboard is read here and now, and nothing of it is kept or written anywhere.
    func answerClipboard(_ ask: ClipboardAsk) async {
        let phone = ask.sender.id
        var refusal = ask.refusal, items: [DeviceClipboardItem] = []
        if refusal == nil {
            if let clipboard, await clipboard.allowsClipboardFetch() {
                if let last = clipboardAsked[phone], last.duration(to: .now) < .seconds(clipboardInterval) {
                    refusal = .busy
                } else {
                    clipboardAsked[phone] = .now
                    let request = DeviceClipboardRequest(device: phone, deviceName: ask.sender.shownName, platform: ask.sender.platform, limit: ask.limit)
                    if let texts = await clipboard.clipboardTexts(for: request) {
                        items = DeviceClipboard.fitting(texts, limit: ask.limit)
                    } else {
                        refusal = .unavailable
                    }
                }
            } else {
                refusal = .off
            }
        }
        var wasSent = false
        do {
            // It may have been removed while the clipboard was read.
            guard let vault, let recipient = vault.record(of: phone) else { return }
            let sealed = try DeviceEnvelope.seal(.clipboardResponse(request: ask.id, refusal.map { .refused($0) } ?? .items(items)),
                                                 from: vault.identity(), to: recipient, now: now())
            let cloud = cloud, expiry = now().addingTimeInterval(DeviceClipboard.serviceLifetime)
            try await Task { try await cloud.send(sealed.bytes, id: sealed.id, to: phone, expiresAt: expiry) }.value
            wasSent = true
        } catch {
            // The phone hears nothing, and says so.
        }
        await clipboard?.answered(DeviceClipboardReport(id: String(DeviceBase64.encode(ask.id).prefix(8)), deviceName: ask.sender.shownName,
                                                        count: items.count, refusal: refusal, wasSent: wasSent))
    }
}
