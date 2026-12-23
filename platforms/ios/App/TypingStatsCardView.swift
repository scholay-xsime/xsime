import SwiftUI
import UniformTypeIdentifiers

struct TypingStatsCardView: View {
    @Environment(\.scenePhase) private var phase
    @State private var png: Data?
    @State private var message = ""
    @State private var sharing = false
    @State private var exporting = false
    @State private var savingPhoto = false
    private let store = TypingCardStore()
    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 20) {
                if let png, let image = UIImage(data: png) {
                    Image(uiImage: image).resizable().scaledToFit().accessibilityLabel(L("最新打字统计卡片", "Latest typing stats card"))
                    Button {
                        guard !savingPhoto else { return }; savingPhoto = true
                        Task { defer { savingPhoto = false }
                            do { try await TypingCardPhotos().save(png); message = L("已保存到相册，可在聊天中选择这张照片。", "Saved to Photos. Select this image in your chat.") }
                            catch { message = error.localizedDescription }
                        }
                    } label: { Label(savingPhoto ? L("正在保存…", "Saving…") : L("保存到相册", "Save to Photos"), systemImage: "photo.badge.arrow.down") }
                        .buttonStyle(.borderedProminent).disabled(savingPhoto).accessibilityIdentifier("typingCard.photos")
                    HStack {
                        Button { sharing = true } label: { Label(L("分享图片", "Share image"), systemImage: "square.and.arrow.up") }.accessibilityIdentifier("typingCard.share")
                        Button { exporting = true } label: { Label(L("保存到文件", "Save to Files"), systemImage: "folder") }.accessibilityIdentifier("typingCard.export")
                    }.buttonStyle(.bordered)
                    Button { do { try TypingStatsCard.copy(png); message = L("图片已复制，可到聊天输入框粘贴。", "Image copied. Paste it into a chat field.") } catch { message = error.localizedDescription } } label: {
                        Label(L("复制图片", "Copy image"), systemImage: "doc.on.doc")
                    }.accessibilityIdentifier("typingCard.copy")
                    Button { UIPasteboard.general.setItems([[UTType.utf8PlainText.identifier: TypingStatsCard.github]], options: [.localOnly: true]); message = L("GitHub 地址已复制。", "GitHub link copied.") } label: {
                        Label(L("单独复制 GitHub 地址", "Copy GitHub link separately"), systemImage: "link")
                    }
                    Text(L("图片内的地址用于展示；需要可点击的链接时，请单独复制地址。", "The address in the image is visual. Copy the link separately for a clickable URL.")).font(.footnote).foregroundStyle(.secondary)
                    Button(role: .destructive) { do { try store.remove(); self.png = nil; message = "" } catch { message = error.localizedDescription } } label: { Label(L("删除这张卡片", "Delete this card"), systemImage: "trash") }
                } else {
                    ContentUnavailableView(L("还没有统计卡片", "No stats card yet"), systemImage: "square.grid.3x3", description: Text(L("在默认 Buffer 中打几个字，点击统计状态框，切换到“图片”，再选“保存到 App”。", "Type a little in Default Buffer, tap the stats readout, select Image, then choose Save to app.")))
                }
                if !message.isEmpty { Text(message).font(.callout).accessibilityIdentifier("typingCard.message") }
                Text(L("图片是可选的分享方式。只保存你主动导出的最新一张统计图片和它上面的数字，不含输入正文。", "Images are an optional sharing format. Only the latest card you explicitly save is kept, with the figures on it and without typed text.")).font(.footnote).foregroundStyle(.secondary)
            }.padding()
        }.navigationTitle(L("打字统计卡片", "Typing stats card"))
        .task { reload() }.onChange(of: phase) { _, value in if value == .active { reload() } }
        .sheet(isPresented: $sharing) { if let png, let image = UIImage(data: png) { TypingCardShareSheet(image: image) } }
        .fileExporter(isPresented: $exporting, document: TypingCardDocument(png: png ?? Data()), contentType: .png, defaultFilename: "XSIME-typing-card") { result in
            switch result { case .success: message = L("图片已保存。", "Image saved."); case .failure(let error): message = error.localizedDescription }
        }
    }
    private func reload() { do { png = try store.load() } catch { png = nil; message = error.localizedDescription } }
}
/// A stats card's five figures as text, for the home page. Without figures every value is a dash, so the block
/// shows what will be there.
struct TypingStatsSummaryView: View {
    let figures: TypingCardSnapshot?
    @Environment(\.dynamicTypeSize) private var typeSize
    var body: some View {
        // Side by side, and one under another at the largest text sizes.
        let row = typeSize.isAccessibilitySize ? AnyLayout(VStackLayout(alignment: .leading, spacing: 10)) : AnyLayout(HStackLayout(alignment: .top, spacing: 12))
        VStack(alignment: .leading, spacing: 14) {
            row {
                figure(L("总字数", "Characters"), characters, L("字", ""), style: .title)
                figure(L("平均速度", "Average"), TypingCardSnapshot.number(figures?.average, decimals: 0), L("字/分", "cpm"), style: .title)
            }
            row {
                figure(L("峰值速度", "Peak"), TypingCardSnapshot.number(figures?.peak, decimals: 0), L("字/分", "cpm"), style: .title3)
                figure(L("平均码长", "Keys / char"), TypingCardSnapshot.number(figures?.codeLength, decimals: 2), L("键/字", ""), style: .title3)
                figure(L("击键频率", "Key rate"), TypingCardSnapshot.number(figures?.keysPerSecond, decimals: 1), L("键/秒", "keys/sec"), style: .title3)
            }
        }.padding(.vertical, 6)
    }
    private var characters: String {
        guard let count = figures?.characters else { return "—" }
        return count < 1_000_000_000 ? count.formatted() : TypingCardSnapshot.number(Double(count), decimals: 0)
    }
    private func figure(_ label: String, _ value: String, _ unit: String, style: Font.TextStyle) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(label).font(.caption).foregroundStyle(.secondary).lineLimit(1).minimumScaleFactor(0.8)
            HStack(alignment: .firstTextBaseline, spacing: 3) {
                Text(value).font(.system(style, design: .rounded).weight(.semibold)).monospacedDigit().lineLimit(1).minimumScaleFactor(0.5)
                    .foregroundStyle(value == "—" ? HierarchicalShapeStyle.tertiary : .primary)
                if !unit.isEmpty && value != "—" { Text(unit).font(.caption).foregroundStyle(.secondary).lineLimit(1) }
            }
        }.frame(maxWidth: .infinity, alignment: .leading)
            .accessibilityElement(children: .ignore)
            .accessibilityLabel(label)
            .accessibilityValue(value == "—" ? L("暂无", "None yet") : unit.isEmpty ? value : value + " " + unit)
    }
}
private struct TypingCardDocument: FileDocument {
    static var readableContentTypes: [UTType] { [.png] }
    let png: Data
    init(png: Data) { self.png = png }
    init(configuration: ReadConfiguration) throws { png = configuration.file.regularFileContents ?? Data(); try TypingCardStore.validate(png) }
    func fileWrapper(configuration: WriteConfiguration) throws -> FileWrapper { try TypingCardStore.validate(png); return FileWrapper(regularFileWithContents: png) }
}
private struct TypingCardShareSheet: UIViewControllerRepresentable {
    let image: UIImage
    func makeUIViewController(context: Context) -> UIActivityViewController { UIActivityViewController(activityItems: [image], applicationActivities: nil) }
    func updateUIViewController(_ controller: UIActivityViewController, context: Context) {}
}
