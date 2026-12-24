import Foundation
import RimesCore

/// The words that stay beside whatever an AI wrote for as long as it is shown (GB 45438-2025),
/// whichever connector it came through. One place decides where they are needed.
enum AIGeneratedLabel {
    static let text = ServiceText.aiGenerated(chinese: true)
    /// For a title, where the text goes to another device or waits in the Mailbox. The iPhone's
    /// keyboard uses the same words.
    static let title = "AI 生成"

    static let indicator = WorkbenchStatusIndicator(identifier: "ai-generated", text: text, detail: text, tone: .plain)

    static func titled(_ subject: String) -> String { subject.isEmpty ? title : "\(title) · \(subject)" }

    /// Whether the Buffer shows anything an AI wrote: what the plug-in in use has so far, or text
    /// staged from elsewhere.
    static func isNeeded(workspace: (any DerivedBufferWorkspace)?, snapshot: TranslationRailSnapshot?,
                         blocks: [BufferModel.Block], host: ActionPluginHost = .shared) -> Bool {
        if let workspace, let snapshot, workspace.writesWithAI,
           !snapshot.outputBlocks.isEmpty || snapshot.transientThought?.isEmpty == false { return true }
        return isNeeded(blocks: blocks, host: host)
    }

    /// Of text staged in the Buffer.
    static func isNeeded(blocks: [BufferModel.Block], host: ActionPluginHost = .shared) -> Bool {
        blocks.contains { block in
            // An answer the user took over from a conversation in the Mailbox.
            if case .plugin(let id) = block.origin, id == MailboxModuleID.chat.pluginKey.rawID { return true }
            return host.isWrittenByAI(block)
        }
    }

    static func isNeeded(for message: MailboxMessage, in thread: MailboxThread) -> Bool {
        message.role == .inbound && message.kind == .content && thread.source.kind.isAIConnector
    }
}
