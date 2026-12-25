import AppKit
import InputMethodKit
import RimesCore

/// The checks for typing what a phone sends at the cursor of this Mac. `account-smoke` runs them.
@MainActor
let typingChecks: [(String, @MainActor () async throws -> String?)] = [
    ("typing", checkTyping), ("typing twice", checkTypingTwice), ("typing meanwhile", checkTypingMeanwhile),
    ("cursor", checkCursor), ("typing inbox", checkTypingInbox), ("typing switch", checkTypingSwitch),
]

/// A field on this Mac that can be anything a test needs.
@MainActor
final class TypingStandIn: TypingCursor {
    private var stays = FocusEpochState()
    /// What the field is like now.
    var found: Result<CursorField, TypingObstacle>
    /// What the app says about its text boxes, after something else has happened.
    var textBox: Result<CursorTextBox, TypingObstacle> = .success(.text)
    var meanwhile: @MainActor () async -> Void = {}
    var takesText = true
    private(set) var typed: [String] = []
    private(set) var timesAsked = 0

    init() {
        found = .failure(.noField)
        enter()
    }

    /// The cursor comes into a field, that long ago.
    func enter(ago age: TimeInterval = 600, isTerminal: Bool = false) {
        found = .success(CursorField(token: stays.activate(), age: age, isTerminal: isTerminal))
    }

    func field() -> Result<CursorField, TypingObstacle> { found }
    func findTextBox(in field: CursorField) async -> Result<CursorTextBox, TypingObstacle> {
        timesAsked += 1
        await meanwhile()
        return textBox
    }
    func insert(_ text: String, into field: CursorField) -> Bool {
        guard takesText else { return false }
        typed.append(text)
        return true
    }
}

/// Texts from two phones, sent any time before `now`.
@MainActor
private final class TypingTexts {
    let cursor = TypingStandIn()
    private(set) lazy var typing = DirectTyping(cursor: cursor, now: { [unowned self] in now })
    var now = Date(timeIntervalSince1970: 1_800_000_000)
    private var count = 0
    private let phones = ["a", "b"].compactMap { DeviceID(text: String(repeating: $0, count: 25) + "a") }

    func text(_ text: String, ago age: TimeInterval = 1, phone: Int = 0, mayType: Bool = true) -> ReceivedDeviceText {
        count += 1
        return ReceivedDeviceText(id: "text \(count)", text: text, title: "", device: phones[phone], deviceName: "手机", platform: .ios, sentAt: now - age, mayType: mayType)
    }
}

@MainActor
private func checkTyping() async -> String? {
    let on = TypingTexts(), cursor = on.cursor
    guard await on.typing.type(on.text("第一句。")) == nil, cursor.typed == ["第一句。"] else { return "a text is not typed" }

    // Not allowed: nothing on this Mac is even looked at.
    let asked = cursor.timesAsked
    guard await on.typing.type(on.text("不允许", mayType: false)) == .notAllowed, cursor.timesAsked == asked else { return "a phone types that may not" }

    // Late, or by a clock that is wrong.
    for (age, obstacle) in [(30, nil), (31, .late), (3600, .late), (-2, nil), (-3, .clocksDiffer), (-86_400, .clocksDiffer)] as [(TimeInterval, TypingObstacle?)] {
        let fresh = TypingTexts(), found = await fresh.typing.type(fresh.text("一句", ago: age))
        guard found == obstacle, fresh.cursor.typed.isEmpty == (obstacle != nil) else { return "sent \(age) s ago: \(String(describing: found))" }
    }

    // Whatever is wrong with the field, or with the text box in it.
    for obstacle in [TypingObstacle.screenLocked, .protectedInput, .otherInputMethod, .noField, .composing, .noTextBox, .noPermission, .unanswered] {
        let first = TypingTexts(), second = TypingTexts()
        first.cursor.found = .failure(obstacle)
        second.cursor.textBox = .failure(obstacle)
        for texts in [first, second] {
            guard await texts.typing.type(texts.text("一句")) == obstacle, texts.cursor.typed.isEmpty else { return "typed although: \(obstacle)" }
        }
    }
    cursor.takesText = false
    guard await on.typing.type(on.text("一句")) == .refused else { return "a text counts as typed that was refused" }
    cursor.takesText = true

    // The cursor has to have been there when the text was sent.
    for (stay, obstacle) in [(6.9, .newField), (7, nil)] as [(TimeInterval, TypingObstacle?)] {
        let fresh = TypingTexts()
        fresh.cursor.enter(ago: stay)
        let found = await fresh.typing.type(fresh.text("一句", ago: 5))
        guard found == obstacle else { return "a field the cursor has been in for \(stay) s: \(String(describing: found))" }
    }

    // Keys are no text. In a terminal, a line break would run what stands there.
    cursor.enter()
    for text in ["两行\n文字", "一\t二", "👩‍👩‍👧 é"] { guard await on.typing.type(on.text(text)) == nil else { return "not typed: \(text.debugDescription)" } }
    for text in ["\u{1b}[A", "退格\u{8}", "\u{0}", "\u{9b}"] { guard await on.typing.type(on.text(text)) == .unsuitable else { return "typed: \(text.debugDescription)" } }
    cursor.enter(isTerminal: true)
    guard await on.typing.type(on.text("git status")) == nil else { return "nothing can be typed in a terminal" }
    for text in ["ls\n", "ls\r", "l\t"] { guard await on.typing.type(on.text(text)) == .unsuitable else { return "typed in a terminal: \(text.debugDescription)" } }
    // One in an editor is only known once the editor has been asked.
    cursor.enter()
    cursor.textBox = .success(.terminal)
    guard await on.typing.type(on.text("git status")) == nil, await on.typing.type(on.text("ls\n")) == .unsuitable else { return "a terminal in an editor is not known" }
    cursor.textBox = .success(.text)
    return nil
}

@MainActor
private func checkTypingTwice() async -> String? {
    let on = TypingTexts(), cursor = on.cursor
    // In the order they were written, whatever order they come in. The time is in whole seconds.
    let old = on.text("一", ago: 9), first = on.text("二", ago: 6), second = on.text("三", ago: 6), other = on.text("四", ago: 9, phone: 1)
    for text in [first, second, other] { guard await on.typing.type(text) == nil else { return "not typed: \(text.text)" } }
    guard await on.typing.type(old) == .outOfOrder, cursor.typed == ["二", "三", "四"] else { return "typed out of order: \(cursor.typed)" }
    // One that went to the Mailbox does not hold up the next.
    cursor.found = .failure(.composing)
    guard await on.typing.type(on.text("五", ago: 3)) == .composing else { return "typed into a composition" }
    cursor.enter()
    guard await on.typing.type(on.text("六", ago: 2)) == nil else { return "a text in the Mailbox stops all that follow" }

    // Handed in again: what was typed stays typed, what was filed stays filed.
    let filed = on.text("七", ago: 1)
    cursor.textBox = .failure(.noTextBox)
    guard await on.typing.type(filed) == .noTextBox else { return "typed into no text box" }
    cursor.textBox = .success(.text)
    guard await on.typing.type(filed) == .seenBefore, await on.typing.type(first) == nil, cursor.typed == ["二", "三", "四", "六"] else { return "typed twice: \(cursor.typed)" }
    // Even when both come at once.
    let twice = on.text("八")
    cursor.meanwhile = { await Task.yield() }
    let both = [Task { await on.typing.type(twice) }, Task { await on.typing.type(twice) }]
    for task in both { guard await task.value == nil else { return "a text that was typed counts as not typed" } }
    guard cursor.typed.filter({ $0 == "八" }).count == 1 else { return "typed twice at once" }

    // This Mac's clock was ahead, and has been put right.
    on.now -= 7200
    guard await on.typing.type(on.text("九")) == nil else { return "a clock that was put right stops everything" }

    // After a restart nothing is known. The cursor has not been anywhere for long, though.
    let sent = on.text("十")
    guard await on.typing.type(sent) == nil else { return "not typed before the restart" }
    let restarted = DirectTyping(cursor: cursor, now: { on.now })
    cursor.enter(ago: 1)
    guard await restarted.type(sent) == .newField, cursor.typed.filter({ $0 == "十" }).count == 1 else { return "typed once more after a restart" }
    return nil
}

/// Everything counts that happens while the app is asked for its text box.
@MainActor
private func checkTypingMeanwhile() async -> String? {
    let events: [(String, TypingObstacle, @MainActor (TypingTexts) -> Void)] = [
        ("another field", .newField, { $0.cursor.enter() }), ("a composition", .composing, { $0.cursor.found = .failure(.composing) }),
        ("a password", .protectedInput, { $0.cursor.found = .failure(.protectedInput) }), ("a locked screen", .screenLocked, { $0.cursor.found = .failure(.screenLocked) }),
        ("another app", .noField, { $0.cursor.found = .failure(.noField) }), ("time", .late, { $0.now += 30 }),
    ]
    for (name, obstacle, event) in events {
        let texts = TypingTexts()
        texts.cursor.meanwhile = { event(texts) }
        guard await texts.typing.type(texts.text("一句")) == obstacle, texts.cursor.typed.isEmpty else { return "\(name) did not stop a text" }
    }
    return nil
}

/// A text field of another app, as macOS hands it to an input method.
final class TextClientStandIn: NSObject, IMKTextInput {
    private(set) var texts: [String] = []
    /// When the last text came.
    private(set) var arrivedAt = Date.distantPast

    func insertText(_ string: Any!, replacementRange: NSRange) {
        guard let text = string as? String else { return }
        texts.append(text)
        arrivedAt = Date()
    }
    func setMarkedText(_ string: Any!, selectionRange: NSRange, replacementRange: NSRange) {}
    func selectedRange() -> NSRange { NSRange(location: 0, length: 0) }
    func markedRange() -> NSRange { NSRange(location: NSNotFound, length: 0) }
    func attributedSubstring(from range: NSRange) -> NSAttributedString! { nil }
    func length() -> Int { 0 }
    func characterIndex(for point: NSPoint, tracking mappingMode: IMKLocationToOffsetMappingMode, inMarkedRange: UnsafeMutablePointer<ObjCBool>!) -> Int { NSNotFound }
    func attributes(forCharacterIndex index: Int, lineHeightRectangle lineRect: UnsafeMutablePointer<NSRect>!) -> [AnyHashable: Any]! { [:] }
    func validAttributesForMarkedText() -> [Any]! { [] }
    func overrideKeyboard(withKeyboardNamed keyboardUniqueName: String!) {}
    func selectMode(_ modeIdentifier: String!) {}
    func supportsUnicode() -> Bool { true }
    func bundleIdentifier() -> String! { "com.example.editor" }
    func windowLevel() -> CGWindowLevel { 0 }
    func supportsProperty(_ property: TSMDocumentPropertyTag) -> Bool { false }
    func uniqueClientIdentifierString() -> String! { "stand-in" }
    func string(from range: NSRange, actualRange: NSRangePointer!) -> String! { "" }
    func firstRect(forCharacterRange aRange: NSRange, actualRange: NSRangePointer!) -> NSRect { .zero }
}

/// Such a field with the cursor in it, on a Mac where nothing stands in the way.
@MainActor
final class FieldStandIn {
    let client = TextClientStandIn()
    let controller = RIMESController(server: nil, delegate: nil, client: nil)!
    private(set) var lease: FocusLease?
    var isInUse = false
    private var stays = FocusEpochState()

    init() { enter() }

    /// The cursor comes into another field, that long ago. The last key there was pressed that long ago.
    func enter(ago age: TimeInterval = 60, lastKey: TimeInterval? = nil, _ kind: FocusHostKind = .frontmostApplication, app: String = "com.example.editor") {
        let now = ProcessInfo.processInfo.systemUptime
        lease = FocusLease(token: stays.activate(), controller: controller, client: client, bundleID: app, processIdentifier: 4242, hostKind: kind,
                           foregroundAnchorBundleID: nil, foregroundAnchorProcessIdentifier: nil, isExternalTarget: true, activationEventFloor: nil,
                           lastAcceptedEventTimestamp: lastKey.map { now - $0 }, provisionalFromEvent: false, createdAtUptime: now - age,
                           lifecycleSuppressionUntilUptime: 0, clientIdentityWasReused: false, processIdentityWasVerified: true)
    }

    var system: MacCursor.System {
        MacCursor.System(isScreenLocked: { false }, isInputProtected: { false }, isInputMethodInUse: { true }, isPermitted: { true },
                         lease: { [unowned self] token in token == nil || token == lease?.token ? lease : nil }, isInUse: { [unowned self] _ in isInUse },
                         focus: { _ in .textBox }, insert: { [client] text, _ in client.insertText(text, replacementRange: NSRange(location: NSNotFound, length: 0)); return true })
    }
}

/// What macOS and the app in front say, and what comes of it.
@MainActor
private func checkCursor() async -> String? {
    let here = FieldStandIn()
    // Patient enough for a slow machine, wherever a check is not about the time.
    func cursor(patience: TimeInterval = 60, _ change: (inout MacCursor.System) -> Void = { _ in }) -> MacCursor {
        var system = here.system
        change(&system)
        return MacCursor(system: system, patience: patience)
    }
    func obstacle(_ change: (inout MacCursor.System) -> Void) -> TypingObstacle? {
        if case .failure(let obstacle) = cursor(change).field() { return obstacle }
        return nil
    }
    let found = [obstacle { _ in }, obstacle { $0.isScreenLocked = { true } }, obstacle { $0.isInputProtected = { true } }, obstacle { $0.isInputMethodInUse = { false } },
                 obstacle { $0.lease = { _ in nil } }, obstacle { $0.isInUse = { _ in true } }]
    guard found == [nil, .screenLocked, .protectedInput, .otherInputMethod, .noField, .composing] else { return "the field: \(found)" }
    guard case .success(let first) = cursor().field(), first.token == here.lease?.token, (60..<600).contains(first.age), !first.isTerminal else { return "the field is not told as it is" }

    // Between two letters of a word there is no composition. The last key was just now, however slow this machine is.
    here.enter(lastKey: -60)
    guard case .failure(.composing) = cursor().field() else { return "a text can get into the middle of a word" }
    here.enter(lastKey: 2)
    guard case .success(let field) = cursor().field() else { return "nothing can be typed after a key" }

    // The app is asked where its cursor is.
    let app = Answers()
    func box(_ answers: MacCursor.Focus..., patience: TimeInterval = 60, isPermitted: Bool = true) async -> Result<CursorTextBox, TypingObstacle> {
        app.start(answers)
        return await cursor(patience: patience) { $0.isPermitted = { isPermitted }; $0.focus = app.answer }.findTextBox(in: field)
    }
    guard await box(.textBox) == .success(.text), app.asked == [4242] else { return "a text box is not found" }
    guard await box(.terminal) == .success(.terminal) else { return "a terminal in an editor is taken for any text box" }
    guard await box(.password) == .failure(.protectedInput), await box(.elsewhere) == .failure(.noTextBox) else { return "text can go where there is no text box" }
    guard await box(.textBox, isPermitted: false) == .failure(.noPermission), app.asked.isEmpty else { return "an app is asked without permission" }
    guard await box(.unanswered, .unanswered, .textBox) == .success(.text), app.asked.count == 3 else { return "an app that is not ready is not asked again" }
    guard await box(.unanswered, patience: 0.3) == .failure(.unanswered) else { return "an app that never answers holds a text up" }
    guard cursor().insert("一句", into: field), here.client.texts == ["一句"] else { return "the text does not get there" }

    // The user has gone to another field.
    here.enter(app: "com.apple.Terminal")
    guard await box(.textBox) == .failure(.noField), !cursor().insert("一句", into: field), here.client.texts.count == 1 else { return "a text goes into another field" }
    guard case .success(let terminal) = cursor().field(), terminal.isTerminal else { return "a terminal is not known" }
    for (app, isTerminal) in [("com.jetbrains.intellij", true), ("dev.zed.Zed", true), ("com.microsoft.VSCode", false), ("com.apple.TextEdit", false)] {
        here.enter(app: app)
        guard case .success(let field) = cursor().field(), field.isTerminal == isTerminal else { return "\(app) is taken for something else" }
    }
    // Spotlight and its like are drawn by a process that is not known, so macOS is asked instead.
    here.enter(.nonactivatingSystemOverlay)
    app.start([.textBox])
    guard case .success(let overlay) = cursor().field(), await cursor({ $0.focus = app.answer }).findTextBox(in: overlay) == .success(.text), app.asked == [nil] else { return "the wrong app is asked about a system surface" }

    // As it really is: this process has no field, and one that it does not know counts as in use.
    guard let lease = here.lease, here.controller.isInUse(lease), !here.controller.insertReceivedText("一句", target: lease), !MacCursor().insert("一句", into: overlay),
          here.client.texts.count == 1 else { return "a text was typed without a field" }
    return nil
}

/// Answers for an app, one after the other. The last one stays.
private final class Answers: @unchecked Sendable {
    private let lock = NSLock()
    private var answers: [MacCursor.Focus] = [], processes: [pid_t?] = []
    var asked: [pid_t?] { lock.withLock { processes } }
    func start(_ list: [MacCursor.Focus]) { lock.withLock { answers = list; processes = [] } }
    var answer: @Sendable (pid_t?) -> MacCursor.Focus {
        { [self] app in
            lock.withLock {
                processes.append(app)
                return answers.count > 1 ? answers.removeFirst() : answers.first ?? .unanswered
            }
        }
    }
}

/// From the phone to the cursor or to the Mailbox, and never to both or to neither.
@MainActor
private func checkTypingInbox() async throws -> String? {
    let folder = FileManager.default.temporaryDirectory.appendingPathComponent("RIMES-typing-inbox-\(UUID().uuidString)", isDirectory: true)
    defer { try? FileManager.default.removeItem(at: folder) }
    let mailbox = try MailboxStore(storageRoot: folder), bus = InboundBus(mailboxStore: mailbox), cursor = TypingStandIn()
    var late: TimeInterval = 0
    let inbox = MacDeviceInbox(bus: { bus }, typing: DirectTyping(cursor: cursor, now: { Date() + late }))
    let preview = AccountPreview(isMember: true, inbox: inbox)
    defer { preview.remove() }
    try preview.site.signIn()
    await preview.source.account.load()
    await preview.demo.pair()
    let phone = preview.demo.phone, source = preview.source, no = { (_: AccountQuestion) async -> String? in nil }
    guard await AccountPreview.wait(until: { !phone.state.computers.isEmpty }), let mac = phone.state.computers.first, let id = source.devices.state.phones.first?.id
    else { return "the devices are not paired" }
    var filed: [String] { mailbox.snapshot.threads.sorted { $0.createdAt < $1.createdAt }.compactMap { $0.messages.first?.body } }
    func arrives(_ text: String) async throws -> Bool {
        let sent = try await phone.link.send(text, to: mac.id)
        return await AccountPreview.wait(until: { phone.state.transfers.first { $0.id == sent.id }?.state == .delivered })
    }

    // Off, as it starts: the notice and the Mailbox, as always.
    guard try await arrives("关着"), cursor.typed.isEmpty, filed == ["关着"], bus.pendingCount == 1, mailbox.snapshot.unreadCount == 1 else { return "typed without being allowed to" }

    // On: the cursor, and nothing in the Mailbox.
    await source.perform(.setTyping(id, true), ask: no)
    let sentences = (1...5).map { "第 \($0) 句。" }
    for sentence in sentences { _ = try await phone.link.send(sentence, title: "标题", to: mac.id) }
    guard await AccountPreview.wait(until: { cursor.typed.count == 5 }), cursor.typed == sentences else { return "typed: \(cursor.typed)" }
    guard await AccountPreview.wait(until: { phone.state.transfers.prefix(5).allSatisfy { $0.state == .delivered } }), filed == ["关着"], bus.pendingCount == 1
    else { return "a typed text is in the Mailbox as well, or the phone does not hear of it" }

    // What cannot be typed is in the Mailbox, with the notice.
    cursor.found = .failure(.composing)
    guard try await arrives("正在打字"), filed.last == "正在打字", bus.pendingCount == 2, mailbox.snapshot.unreadCount == 2 else { return "a text is lost while the user types" }
    guard let thread = mailbox.snapshot.threads.max(by: { $0.createdAt < $1.createdAt }), thread.source.deviceID == id.text,
          MailboxToastStateRules.action(for: .completedMessage(threadID: thread.id), targetThreadID: nil, snapshot: mailbox.snapshot) == .present(threadID: thread.id)
    else { return "there is no notice of it" }
    cursor.enter()

    // While this Mac is away, texts wait. Too long, and they are not typed any more.
    await source.link.stop()
    for number in 1...3 { _ = try await phone.link.send("离开时第 \(number) 句", to: mac.id) }
    late = 40
    await source.link.start()
    guard await AccountPreview.wait(until: { bus.pendingCount == 5 }), filed.suffix(3) == (1...3).map({ "离开时第 \($0) 句" }), cursor.typed.count == 5 else { return "late texts: \(filed), typed: \(cursor.typed)" }
    late = 0

    // Off again.
    await source.perform(.setTyping(id, false), ask: no)
    guard try await arrives("又关了"), cursor.typed.count == 5, filed.last == "又关了" else { return "typed after it was turned off" }

    // The right goes with the phone. Paired again, it starts from nothing.
    await source.perform(.setTyping(id, true), ask: no)
    guard try await arrives("又开了"), cursor.typed.last == "又开了" else { return "not typed after it was turned on again" }
    await source.link.remove(id)
    guard await AccountPreview.wait(until: { source.devices.state.phones.isEmpty }) else { return "the phone was not removed" }
    guard await inbox.receive(ReceivedDeviceText(id: "x", text: "晚到", title: "", device: id, deviceName: "手机", platform: .ios, sentAt: Date())) == .accepted,
          cursor.typed.last == "又开了", filed.last == "晚到" else { return "a phone that was removed can type" }
    guard let other = await preview.pairAnotherPhone(), !other.mayType else { return "another phone may type at once" }
    // Other checks use the Buffer at the same time, with texts of their own.
    return BufferModel.shared.blocks.contains { (cursor.typed + filed).contains($0.text) } ? "a text went into the Buffer by itself" : nil
}

/// The switch under each paired phone.
@MainActor
private func checkTypingSwitch() async throws -> String? {
    let preview = AccountPreview(isMember: true)
    defer { preview.remove() }
    let source = preview.source, no = { (_: AccountQuestion) async -> String? in nil }, name = "允许这台手机直接打字"
    try preview.site.signIn()
    await source.account.load()
    func rows(during action: AccountAction? = nil) -> [AccountRow] {
        AccountPage.devices.items(source, during: action).compactMap { if case .row(let row) = $0 { return row } else { return nil } }
    }
    func isOn(_ row: AccountRow?) -> Bool? { if case .toggle(let isOn, _, _)? = row?.control { return isOn } else { return nil } }
    guard await AccountPreview.wait(until: { source.devices.state.canSend }), !rows().contains(where: { $0.title == name }) else { return "there is a switch without a phone" }

    await preview.demo.pair()
    guard let first = source.devices.state.phones.first, let second = await preview.pairAnotherPhone() else { return "the phones are not paired" }
    for phone in [first, second] {
        guard let place = rows().firstIndex(where: { $0.title == phone.name }), rows()[place + 1].title == name, isOn(rows()[place + 1]) == false else { return "\(phone.name) has no switch, or it is on" }
    }
    func row(_ phone: LinkedDevice, during action: AccountAction? = nil) -> AccountRow? {
        let rows = rows(during: action)
        return rows.firstIndex { $0.title == phone.name }.map { rows[$0 + 1] }
    }

    // Each for itself. It stays where it was put while this is being written down.
    guard isOn(row(first, during: .setTyping(first.id, true))) == true, isOn(row(second, during: .setTyping(first.id, true))) == false else { return "a switch jumps back, or takes another along" }
    await source.perform(.setTyping(first.id, true), ask: no)
    guard isOn(row(first)) == true, isOn(row(second)) == false, preview.surroundings.timesAskedForCursor == 0, row(first)?.value == "", row(first)?.link == nil else { return "the switch does not turn on" }

    // Without the permission nothing can be typed. The user is asked for it, and the row says so.
    preview.surroundings.maySeeCursor = false
    guard row(first)?.value.contains("辅助功能") == true, row(first)?.link?.action == .allowTyping, row(second)?.value == "" else { return "a missing permission is not told" }
    await source.perform(.allowTyping, ask: no)
    await source.perform(.setTyping(second.id, true), ask: no)
    guard preview.surroundings.timesAskedForCursor == 2 else { return "the user is not asked for the permission" }
    await source.perform(.setTyping(second.id, false), ask: no)
    guard preview.surroundings.timesAskedForCursor == 2, isOn(row(second)) == false else { return "the user is asked for a permission to turn it off" }
    return nil
}
