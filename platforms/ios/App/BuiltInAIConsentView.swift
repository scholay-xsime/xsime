import RimesCore
import SwiftUI

/// Asked once before 犀术AI is used: what is sent, who receives it, and how to take the
/// permission back. Nothing is sent before the user agrees here or in the keyboard's own panel.
struct BuiltInAIConsentView: View {
    @EnvironmentObject private var settings: SettingsModel
    @Environment(\.dismiss) private var dismiss
    private var zh: Bool { Locale.preferredLanguages.first?.hasPrefix("zh") == true }
    private var host: String { settings.value.builtInAI.flatMap { URL(string: $0.baseURL)?.host } ?? "xsime.com" }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 28) {
                VStack(alignment: .leading, spacing: 10) {
                    Image(systemName: "sparkles").font(.system(size: 30, weight: .semibold)).foregroundStyle(.tint)
                        .accessibilityHidden(true)
                    Text(L("使用犀术AI 之前", "Before you use XSIME AI")).font(.title.bold())
                }
                point("paperplane", L("文字发给谁", "Who receives the text"),
                      ServiceText.aiRecipients(host: host, model: settings.value.serviceNote.shownModel, chinese: zh))
                point("clock", L("保存多久", "How long it is kept"), ServiceText.aiKept(chinese: zh))
                point("hand.raised", L("发送什么", "What is sent"), ServiceText.aiNeverSent(chinese: zh))
                point("arrow.uturn.backward", L("随时可以收回", "You can take it back"),
                      L("在“我的 → 服务与账号”里关闭发送许可，关闭后不再发送。已经保存的对话可以在同一页删除。",
                        "Turn the permission off under Me → Service & account. Nothing more is sent after that, and conversations already kept can be deleted on the same page."))
            }.padding(.horizontal, 24).padding(.top, 40).padding(.bottom, 24).frame(maxWidth: .infinity, alignment: .leading)
        }
        .safeAreaInset(edge: .bottom) {
            VStack(spacing: 4) {
                Button { agree() } label: { Text(L("同意并启用", "Agree and turn on")).frame(maxWidth: .infinity) }
                    .buttonStyle(.borderedProminent).controlSize(.large)
                    .accessibilityIdentifier("ai.consent.agree")
                Button(L("暂不", "Not now")) { dismiss() }
                    .frame(minHeight: 44)
                    .accessibilityIdentifier("ai.consent.later")
            }.padding(.horizontal, 24).padding(.top, 12).background(Color(.systemBackground))
        }
        .presentationDetents([.large])
        .presentationDragIndicator(.visible)
    }

    private func point(_ symbol: String, _ title: String, _ text: String) -> some View {
        HStack(alignment: .top, spacing: 14) {
            Image(systemName: symbol).font(.system(size: 20)).foregroundStyle(.tint).frame(width: 28).accessibilityHidden(true)
            VStack(alignment: .leading, spacing: 4) {
                Text(title).font(.headline)
                Text(text).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
        }.accessibilityElement(children: .combine)
    }

    private func agree() {
        settings.value.allowsBuiltInAI = true
        settings.save()
        dismiss()
    }
}
