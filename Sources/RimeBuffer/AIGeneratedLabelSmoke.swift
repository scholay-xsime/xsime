import AppKit

/// A plug-in's workspace with whatever is to be seen in it.
final class LabelSmokeWorkspace: DerivedBufferWorkspace {
    let workspacePluginKey: PluginKey
    let writesWithAI: Bool
    var railSnapshot: TranslationRailSnapshot
    let workbenchDisplayName = "测试"
    let statusText = ""

    init(_ key: PluginKey, writesWithAI: Bool, _ snapshot: TranslationRailSnapshot) {
        workspacePluginKey = key
        self.writesWithAI = writesWithAI
        railSnapshot = snapshot
    }

    func setProtected(_ protected: Bool) {}
    func requestRefresh() -> Bool { false }
    let deliveryWorkspaceID = "label-smoke"
    let deliveryGeneration: UInt64 = 1
    let hasIncompleteDeliveryBlocks = false
    var deliveryPendingBlocks: [BufferModel.Block] {
        railSnapshot.outputBlocks.map { BufferModel.Block(id: $0.id, text: $0.text, origin: .processor(id: "label-smoke", allowsRemoteMirror: false)) }
    }
    func deliveryBlock(id: UUID, generation: UInt64) -> BufferModel.Block? { deliveryPendingBlocks.first { $0.id == id } }
    func consumeDelivered(blockIDs: [UUID], generation: UInt64) {}
    func markDeliveryBlockStale(id: UUID, generation: UInt64) -> Bool { false }
}

/// The words beside what an AI wrote: where they are, and where they are not. Says what is wrong.
@MainActor
func aiGeneratedLabelProblem(pictures: URL) -> String? {
    let label = "内容由 AI 生成"
    func snapshot(_ text: String?, thought: String? = nil) -> TranslationRailSnapshot {
        TranslationRailSnapshot(sourceText: "睡眠不足会影响记忆", outputBlocks: text.map { [TranslationOutputBlock(id: UUID(), text: $0)] } ?? [],
                                phase: text == nil ? .translating : .ready, transientThought: thought)
    }
    let answer = snapshot("睡眠不足可能损害记忆巩固。"), waiting = snapshot(nil)

    // Every plug-in of the workbench but these two hands the text to an AI. A new one gets the label.
    let withoutAI = Set([AppleTranslationWorkspace.shared.workspacePluginKey, MorseWorkspace.shared.workspacePluginKey])
    let all = DerivedBufferWorkspaceRouter.all
    guard withoutAI.count == 2, withoutAI.isSubset(of: all.map(\.workspacePluginKey)), all.count > 2 else { return "the workbench's plug-ins are not what they were" }
    for workspace in all {
        let name = workspace.workbenchDisplayName
        guard AIGeneratedLabel.isNeeded(workspace: workspace, snapshot: answer, blocks: []) == !withoutAI.contains(workspace.workspacePluginKey) else { return "\(name): the label is wrong" }
        guard !AIGeneratedLabel.isNeeded(workspace: workspace, snapshot: waiting, blocks: []) else { return "\(name): a label without a result" }
    }

    // The workbench.
    let buffer = BufferModel.shared, window = BufferWindowController.shared, wasEnabled = buffer.enabled
    defer {
        DerivedBufferWorkspaceRouter.standIn = nil
        buffer.discardForPrivacy()
        buffer.enabled = wasEnabled
        window.refresh()
    }
    buffer.enabled = true
    buffer.discardForPrivacy()
    buffer.append("睡眠不足会影响记忆", origin: .rime)
    func shown(_ workspace: LabelSmokeWorkspace?) -> [String] {
        DerivedBufferWorkspaceRouter.standIn = workspace
        window.refresh()
        return window.indicatorsForSmoke
    }
    let chat = AITextProviderKind.codexCLI.pluginKey, workspace = LabelSmokeWorkspace(chat, writesWithAI: true, waiting)
    guard shown(nil).isEmpty else { return "the user's own text has the label" }
    guard shown(workspace).isEmpty else { return "the workbench shows the label before there is a result" }
    workspace.railSnapshot = snapshot(nil, thought: "先核对原文")
    guard shown(workspace) == [label] else { return "what the AI says while it works has no label" }
    workspace.railSnapshot = answer
    guard shown(workspace) == [label], shown(workspace) == [label] else { return "a result in the workbench has no label" }
    // Of an answer that was taken back the reason is left, and no label for what is not there.
    let refused = "这段内容没有通过审核，请换个说法再试。", takenBack = TranslationOutputBlock(id: UUID(), text: AITextProviderBlock.takenBack)
    let stopped = LabelSmokeWorkspace(StreamInputWorkspace.shared.workspacePluginKey, writesWithAI: true, answer)
    guard shown(stopped) == [label], window.railForSmoke.texts.contains(answer.outputBlocks[0].text) else { return "a guess is not in the workbench" }
    stopped.railSnapshot = TranslationRailSnapshot(sourceText: "睡眠不足会影响记忆", outputBlocks: [takenBack], phase: .failed, message: refused)
    guard shown(stopped).isEmpty else { return "an answer that was taken back keeps the label" }
    guard !window.railForSmoke.texts.contains(AITextProviderBlock.takenBack), window.railForSmoke.marks == [refused] else { return "of an answer that was taken back the workbench shows \(window.railForSmoke)" }
    let rail = BufferInlineView(frame: NSRect(x: 0, y: 0, width: 760, height: 78))
    rail.refresh()
    guard rail.renderedTargetStatusDescriptions == [refused], !rail.renderedTextFragments.contains(AITextProviderBlock.takenBack) else { return "the rail alone shows \(rail.renderedTextFragments)" }
    // Typing on redraws the rail by itself.
    window.showCompositionForSmoke("ni")
    guard !window.railForSmoke.texts.contains(AITextProviderBlock.takenBack), window.railForSmoke.marks == [refused] else { return "typing on brings back an answer that was taken back" }
    // The same characters can be an answer.
    stopped.railSnapshot = TranslationRailSnapshot(sourceText: "……", outputBlocks: [takenBack], phase: .ready)
    guard shown(stopped) == [label], window.railForSmoke.texts.contains(AITextProviderBlock.takenBack) else { return "an answer of dots is not in the workbench" }
    // It can be read in full beside each plug-in's menus, and does not make the narrowest window wider.
    for (number, workspace) in all.enumerated() where workspace.writesWithAI {
        for width: CGFloat in [760, BufferWindowGeometry.standardMinimumWidth] {
            DerivedBufferWorkspaceRouter.standIn = workspace
            guard let full = window.fullToolbarForSmoke(width: width, picture: pictures.appendingPathComponent("10-ai-label-\(number)-\(Int(width)).png").path) else { return "no picture" }
            guard full.indicators == [label], abs(full.width - width) < 1 else { return "\(workspace.workbenchDisplayName) at \(Int(width)) pt: \(full)" }
        }
    }
    guard shown(LabelSmokeWorkspace(chat, writesWithAI: false, answer)).isEmpty else { return "a result without an AI has the label" }
    guard shown(nil).isEmpty else { return "the label stays when the result is gone" }

    // Text taken over from the Mailbox: an answer keeps the label, everything else has none.
    let folder = FileManager.default.temporaryDirectory.appendingPathComponent("RIMES-ai-label-\(UUID().uuidString)", isDirectory: true)
    defer { try? FileManager.default.removeItem(at: folder) }
    func views(_ view: NSView) -> [NSView] { [view] + view.subviews.flatMap(views) }
    do {
        let store = try MailboxStore(storageRoot: folder)
        let asked = try store.beginAIConversation(source: .codexCLI(), title: "问题", prompt: "睡眠和记忆有什么关系？")
        func view(_ module: MailboxModuleID, _ id: UUID) -> NSView {
            let view = MailboxMessagesWorkspace(module: module, store: store)
            _ = view.view
            view.selectThread(id)
            return withExtendedLifetime(view) { view.view }
        }
        func labels(_ view: NSView) -> Int { views(view).filter { ($0 as? NSTextField)?.stringValue == label }.count }
        _ = try store.updateGenerationPreview(asked, response: "睡眠")
        guard labels(view(.chat, asked.threadID)) == 1 else { return "an answer being written has no label in the Mailbox" }
        _ = try store.completeGeneration(asked, response: "睡眠帮助巩固记忆。")
        _ = try store.addLocalNote(threadID: asked.threadID, body: "我的备注")
        guard labels(view(.chat, asked.threadID)) == 1 else { return "the Mailbox does not label the answer, and only that" }
        let sent = try store.importTerminalResult(sessionID: UUID(), sourceName: "Shell", title: "收件", body: "终端里的文字")
        guard labels(view(.inbox, sent.id)) == 0 else { return "a text from the terminal has the label" }

        // An answer with a picture lies in the inbox, with whatever the AI wrote before it.
        let drawn = try store.beginAIConversation(source: .codexCLI(), title: "图片", prompt: "先说一句，再画一张")
        _ = try store.completeGeneration(drawn, response: "先说的一句")
        let again = try store.beginAIReply(threadID: drawn.threadID, body: "画吧")
        guard let png = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: 4, pixelsHigh: 4, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
                                         colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)?.representation(using: .png, properties: [:]) else { return "no picture to store" }
        _ = try store.completeImageGeneration(again, response: "画好了", pngData: png)
        guard labels(view(.inbox, drawn.threadID)) == 2 else { return "a picture an AI has drawn has no label" }

        for (module, id, expected) in [(MailboxModuleID.chat, asked.threadID, [label]), (.inbox, drawn.threadID, [label]), (.inbox, sent.id, [])] {
            buffer.discardForPrivacy()
            let page = MailboxMessagesWorkspace(module: module, store: store)
            _ = page.view
            page.selectThread(id)
            guard let button = views(page.view).compactMap({ $0 as? MailboxActionButton }).first(where: { $0.title == "加入 Buffer" }) else { return "the Mailbox cannot hand over a text" }
            withExtendedLifetime(page) { button.performClick(nil) }
            guard !buffer.blocks.isEmpty else { return "a text did not arrive in the Buffer" }
            guard shown(nil) == expected else { return "a text from the Mailbox (\(module.title)): the label is wrong" }
        }
    } catch { return "the Mailbox: \(error)" }
    return nil
}
