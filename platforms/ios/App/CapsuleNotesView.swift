import SwiftUI

/// 胶囊: texts kept on this iPhone to use again from the keyboard (an address, a stock reply). They are
/// the same notes the keyboard shows under 胶囊 › 笔记; writing a long one is easier here.
struct CapsuleHostPage: View {
    @Environment(\.scenePhase) private var phase
    @State private var notes: [CapsuleNoteStore.Item] = []
    @State private var editing: NoteDraft?
    @State private var failure: String?
    private let store = CapsuleNoteStore()

    var body: some View {
        List {
            if notes.isEmpty {
                Section {
                    Text(L("还没有笔记", "No notes yet")).foregroundStyle(.secondary).accessibilityIdentifier("capsule.empty")
                    Button { add() } label: { Label(L("新建笔记", "New note"), systemImage: "plus") }.accessibilityIdentifier("capsule.add.first")
                }
            } else {
                Section {
                    ForEach(notes) { item in
                        Button { open(item.id) } label: {
                            VStack(alignment: .leading, spacing: 2) {
                                Text(item.heading).font(.body).foregroundStyle(.primary).lineLimit(1)
                                if !item.preview.isEmpty { Text(item.preview).font(.footnote).foregroundStyle(.secondary).lineLimit(1) }
                            }
                        }
                        .accessibilityIdentifier("capsule.note")
                    }
                    .onDelete { offsets in delete(offsets.map { notes[$0].id }) }
                }
            }
        }
        .toolbar {
            ToolbarItem(placement: .topBarTrailing) {
                Button(L("新建笔记", "New note"), systemImage: "plus") { add() }.labelStyle(.iconOnly)
                    .disabled(notes.count >= CapsuleNoteStore.maximumNotes).accessibilityIdentifier("capsule.add")
            }
        }
        .sheet(item: $editing) { draft in
            NoteEditor(draft: draft) { saved in save(saved) }
        }
        .alert(failure ?? "", isPresented: Binding(get: { failure != nil }, set: { if !$0 { failure = nil } })) { Button(L("好", "OK"), role: .cancel) {} }
        .onAppear { _ = CapsuleNoteSignal.listen; reload() }
        .onChange(of: phase) { if phase == .active { reload() } }
        .onReceive(NotificationCenter.default.publisher(for: .capsuleNotesChanged)) { _ in reload() }
    }

    private func reload() { notes = store.items() }
    private func add() { editing = NoteDraft(note: nil, title: "", text: "") }
    private func open(_ id: UUID) {
        guard let note = store.note(id) else { reload(); failure = L("这条读不出来。", "This one cannot be read."); return }
        editing = NoteDraft(note: note.id, title: note.title, text: note.text)
    }
    private func delete(_ ids: [UUID]) {
        for id in ids { try? store.remove(id) }
        reload()
    }
    private func save(_ draft: NoteDraft) {
        do {
            if let id = draft.note {
                do { try store.update(id, text: draft.text, title: draft.title) }
                // Deleted on the keyboard meanwhile: what was written here is kept as a new one.
                catch CapsuleNoteStore.Failure.missing { try store.add(draft.text, title: draft.title) }
            } else { try store.add(draft.text, title: draft.title) }
        } catch CapsuleNoteStore.Failure.full {
            failure = L("笔记满了（\(CapsuleNoteStore.maximumNotes) 条），删掉一些再存。", "Notes are full (\(CapsuleNoteStore.maximumNotes)). Delete some first.")
        } catch { failure = L("没能存下，请重试", "Could not keep it; try again") }
        reload()
    }
}

/// What the editor holds. `note` is nil for a note that is not kept yet.
struct NoteDraft: Identifiable {
    let id = UUID()
    var note: UUID?
    var title: String, text: String
    var isNew: Bool { note == nil }
}

private struct NoteEditor: View {
    @Environment(\.dismiss) private var dismiss
    @State var draft: NoteDraft
    let onSave: (NoteDraft) -> Void
    private var tooLong: Bool { draft.text.utf8.count > CapsuleNoteStore.maximumTextBytes }

    var body: some View {
        NavigationStack {
            Form {
                Section { TextField(L("标题（可不填）", "Title (optional)"), text: $draft.title).accessibilityIdentifier("capsule.editor.title") }
                Section {
                    TextEditor(text: $draft.text).frame(minHeight: 180).accessibilityIdentifier("capsule.editor.text")
                } footer: {
                    // Only when it cannot be kept as it is.
                    if tooLong { Text(L("太长了，一条笔记最多 16 KB。", "Too long: a note holds at most 16 KB.")).foregroundStyle(.red) }
                }
            }
            .navigationTitle(draft.isNew ? L("新建笔记", "New note") : L("编辑笔记", "Edit note"))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button(L("取消", "Cancel")) { dismiss() } }
                ToolbarItem(placement: .confirmationAction) {
                    Button(L("存", "Save")) { onSave(draft); dismiss() }
                        .disabled(!CapsuleNoteStore.valid(draft.text)).accessibilityIdentifier("capsule.editor.save")
                }
            }
        }
    }
}
