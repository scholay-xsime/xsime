import RimesCore
import SwiftUI
import UIKit

/// 信箱: what the user's own computers sent to this iPhone, the latest first. Nothing here is used
/// until the user takes it.
struct InboxHostPage: View {
    @EnvironmentObject private var devices: DeviceLinkModel
    @EnvironmentObject private var inbox: DeviceInboxModel
    @Environment(\.scenePhase) private var phase
    /// New when this page showed them. Showing them makes them seen, and the dots stay until the
    /// user leaves.
    @State private var fresh: Set<String> = []
    @State private var isShown = false
    /// The texts the user is asked about deleting. One that arrives while the question is open stays.
    @State private var clearing: [DeviceInboxStore.Item]?
    private var state: DeviceLinkState { devices.state }

    var body: some View {
        List {
            // Why a text the user waits for is not here.
            if state.isSignedIn { DeviceProblemSection(problem: state.problem) }
            if inbox.isFull {
                Section {
                    Label(L("信箱满了。删掉一些才能继续收。没收下的文字在服务器上最多等 7 天。", "The inbox is full. Delete some to receive more. Text not taken in waits on the server for up to seven days."),
                          systemImage: "tray.full").foregroundStyle(.orange).accessibilityIdentifier("inbox.full")
                }
            }
            if !inbox.items.isEmpty {
                Section { ForEach(inbox.items) { InboxRow(item: $0, isFresh: fresh.contains($0.id)) } }
            } else if state.isSignedIn, state.computers.isEmpty {
                Section {
                    Text(L("配对以后，电脑发来的文字会出现在这里，键盘上也能取用。", "Once paired, text your computer sends appears here and in the keyboard."))
                    NavigationLink { DevicesView() } label: { Label(L("配对电脑", "Pair a computer"), systemImage: "laptopcomputer.and.iphone") }.accessibilityIdentifier("inbox.pair")
                }
            } else if state.isSignedIn {
                Section { Text(L("还没有收到文字。在电脑的缓冲区里点“发送到手机”，文字就会出现在这里，键盘上也能取用。", "Nothing yet. Choose Send to phone in your computer's Buffer, and the text appears here and in the keyboard.")).accessibilityIdentifier("inbox.empty") }
            }
            if state.isLoaded, !state.isSignedIn { SignInFirstSection() }
        }
        .toolbar {
            if !inbox.items.isEmpty {
                ToolbarItem(placement: .topBarTrailing) {
                    Button(L("清空", "Clear"), systemImage: "trash") { clearing = inbox.items }.labelStyle(.iconOnly).accessibilityIdentifier("inbox.clear")
                }
            }
        }
        // The page itself reads `clearing`. With a flag that only the button in the toolbar set and only the
        // question read, the page was not drawn again and the question never appeared (iOS 27.3).
        .alert(L("清空信箱？", "Clear the inbox?"), isPresented: Binding(get: { clearing != nil }, set: { if !$0 { clearing = nil } }), presenting: clearing) { asked in
            Button(L("清空", "Clear"), role: .destructive) { delete(asked) }
            Button(L("取消", "Cancel"), role: .cancel) {}
        } message: { asked in Text(L("这部 iPhone 上收到的 \(asked.count) 条文字会删除，不能恢复。", "The \(asked.count) texts received on this iPhone are deleted. This cannot be undone.")) }
        .refreshable { await devices.link.refresh(); inbox.reload() }
        .onAppear { isShown = true; see() }
        .onDisappear { isShown = false; fresh = [] }
        .onChange(of: inbox.items) { see() }
        .onChange(of: phase) { see() }
    }

    private func see() {
        guard isShown, phase == .active else { return }
        let new = inbox.items.filter(\.isNew)
        guard !new.isEmpty else { return }
        fresh.formUnion(new.map(\.id))
        inbox.store.markSeen(new)
    }

    private func delete(_ items: [DeviceInboxStore.Item]) { inbox.delete(items, link: devices.link) }
}

private struct InboxRow: View {
    @EnvironmentObject private var devices: DeviceLinkModel
    @EnvironmentObject private var inbox: DeviceInboxModel
    @Environment(\.dynamicTypeSize) private var size
    let item: DeviceInboxStore.Item, isFresh: Bool

    var body: some View {
        // Only the rows on the screen are read, and only the beginning of each.
        let preview = inbox.preview(item)
        NavigationLink { InboxTextView(item: item, preview: preview) } label: {
            HStack(alignment: .firstTextBaseline, spacing: 10) {
                Circle().fill(isFresh ? Color.teal : .clear).frame(width: 8, height: 8).accessibilityLabel(isFresh ? L("新", "New") : "").accessibilityHidden(!isFresh)
                VStack(alignment: .leading, spacing: 4) {
                    if let preview {
                        if !preview.title.isEmpty { Text(preview.title).font(.subheadline.weight(.semibold)).lineLimit(1) }
                        Text(preview.excerpt.isEmpty ? L("（空白文字）", "(blank text)") : preview.excerpt).lineLimit(3)
                        Ago(before: preview.deviceName + " · ", date: item.receivedAt).font(.footnote).foregroundStyle(.secondary).lineLimit(size.isAccessibilitySize ? 4 : 1)
                    } else {
                        Text(L("这条读不出来。", "This one cannot be read.")).foregroundStyle(.secondary)
                    }
                }
            }
        }
        .contextMenu {
            Button(L("复制", "Copy"), systemImage: "doc.on.doc") { if let text = inbox.store.text(item) { UIPasteboard.general.string = text } }
            Button(L("删除", "Delete"), systemImage: "trash", role: .destructive) { inbox.delete([item], link: devices.link) }
        }
        .accessibilityIdentifier("inbox.item")
    }
}

/// One received text in full.
private struct InboxTextView: View {
    @EnvironmentObject private var devices: DeviceLinkModel
    @EnvironmentObject private var inbox: DeviceInboxModel
    @Environment(\.dismiss) private var dismiss
    let item: DeviceInboxStore.Item, preview: DeviceInboxStore.Preview?
    @State private var text: String?
    @State private var isCopied = false

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                if let preview {
                    VStack(alignment: .leading, spacing: 3) {
                        if !preview.title.isEmpty { Text(preview.title).font(.headline) }
                        Text(L("来自“\(preview.deviceName)”", "From “\(preview.deviceName)”"))
                        Text(verbatim: item.receivedAt.formatted(date: .abbreviated, time: .shortened) + L(" · \(preview.characters) 字", " · \(preview.characters) characters"))
                    }.font(.footnote).foregroundStyle(.secondary)
                }
                Text(text ?? L("这条读不出来。", "This one cannot be read.")).textSelection(.enabled).accessibilityIdentifier("inbox.text")
            }.frame(maxWidth: .infinity, alignment: .leading).padding()
        }
        .navigationTitle(L("收到的文字", "Received text"))
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            ToolbarItemGroup(placement: .bottomBar) {
                Button(L("删除", "Delete"), systemImage: "trash", role: .destructive) { inbox.delete([item], link: devices.link); dismiss() }.accessibilityIdentifier("inbox.text.delete")
                Spacer()
                if let text {
                    ShareLink(item: text) { Label(L("分享", "Share"), systemImage: "square.and.arrow.up") }
                    Spacer()
                    Button(isCopied ? L("已复制", "Copied") : L("复制", "Copy"), systemImage: isCopied ? "checkmark" : "doc.on.doc") { UIPasteboard.general.string = text; isCopied = true }
                        .accessibilityIdentifier("inbox.text.copy")
                }
            }
        }
        .toolbar(.hidden, for: .tabBar)
        .onAppear { if text == nil { text = inbox.store.text(item) } }
    }
}
