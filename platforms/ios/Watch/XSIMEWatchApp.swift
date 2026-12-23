import SwiftUI
import RimesCore

@main
struct XSIMEWatchApp: App {
    @StateObject private var model = AskModel()
    var body: some Scene { WindowGroup { AskView().environmentObject(model) } }
}

func L(_ zh: String, _ en: String) -> String { Locale.preferredLanguages.first?.hasPrefix("zh") == true ? zh : en }

/// One question at a time: the watch shows the latest question and its answer.
struct AskView: View {
    @EnvironmentObject private var model: AskModel
    @State private var draft = ""
    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(alignment: .leading, spacing: 10) {
                    // The system's own input: dictation, Scribble or the iPhone keyboard.
                    TextField(L("问犀术AI", "Ask XSIME AI"), text: $draft)
                        .submitLabel(.send)
                        .onSubmit { send() }
                        .disabled(model.busy)
                    if !model.question.isEmpty {
                        Text(model.question).font(.footnote).foregroundStyle(.secondary)
                    }
                    if model.busy && model.answer.isEmpty {
                        ProgressView().frame(maxWidth: .infinity)
                    }
                    if !model.answer.isEmpty {
                        Text(model.answer)
                        Text(ServiceText.aiGenerated(chinese: L("zh", "en") == "zh")).font(.caption2).foregroundStyle(.secondary)
                    }
                    if let problem = model.problem {
                        Text(problem).font(.footnote).foregroundStyle(.orange)
                        if model.canAskAgain { Button(L("再问一次", "Ask again")) { model.again() } }
                    }
                    if model.busy {
                        Button(L("停止", "Stop"), role: .cancel) { model.cancel() }
                    }
                    if let notice = model.model {
                        Text(ServiceText.modelNotice(notice, chinese: L("zh", "en") == "zh")).font(.caption2).foregroundStyle(.secondary)
                        Text(ServiceText.aiKept(chinese: L("zh", "en") == "zh")).font(.caption2).foregroundStyle(.secondary)
                    }
                }
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            .navigationTitle(L("犀术AI", "XSIME AI"))
        }
    }
    private func send() {
        let text = draft.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty else { return }
        draft = ""
        model.ask(text)
    }
}
