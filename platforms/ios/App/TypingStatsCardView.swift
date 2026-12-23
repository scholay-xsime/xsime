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
/// A stats card's five figures for the home page, as a mosaic of five tiles in the app's own colours, two over
/// three. The card's poster stays on the card page. Without figures every value is a dash, so the block shows
/// what will be there.
struct TypingStatsSummaryView: View {
    let figures: TypingCardSnapshot?
    @Environment(\.dynamicTypeSize) private var typeSize
    @Environment(\.colorScheme) private var scheme
    @ScaledMetric(relativeTo: .largeTitle) private var large: CGFloat = 40
    @ScaledMetric(relativeTo: .title) private var medium: CGFloat = 28
    private static let gap: CGFloat = 6
    /// Text on the two bright tiles, the same in light and dark.
    private static let ink = Color(red: 0.04, green: 0.15, blue: 0.19)
    /// The one warm tile: the orange of the mascot's cap.
    private static let warm = Color(red: 1.0, green: 0.66, blue: 0.30)
    /// The dark tile. It is lighter in dark mode, where the page behind it is black.
    private var deep: Color { scheme == .dark ? Color(red: 0.07, green: 0.25, blue: 0.31) : Color(red: 0.05, green: 0.17, blue: 0.21) }
    private var pale: Color { Color.teal.opacity(scheme == .dark ? 0.26 : 0.18) }
    var body: some View {
        if typeSize.isAccessibilitySize {
            // One tile under another at the largest text sizes.
            VStack(spacing: Self.gap) { total; average; peak; codeLength; keyRate }
        } else {
            VStack(spacing: Self.gap) {
                TypingStatsColumns(weights: [1, 1], spacing: Self.gap) { total; average }
                TypingStatsColumns(weights: [3, 3, 2], spacing: Self.gap) { peak; codeLength; keyRate }
            }
        }
    }
    private var total: some View {
        let count = figures?.characters
        let value = count.map { $0 < 1_000_000_000 ? $0.formatted() : TypingCardSnapshot.number(Double($0), decimals: 0) } ?? "—"
        return tile(L("总字数", "Characters"), value, L("字", "characters"), spoken: L("字", "characters"),
                    size: large, fill: .teal, text: Self.ink, bright: true)
    }
    private var average: some View {
        tile(L("平均速度", "Average"), TypingCardSnapshot.number(figures?.average, decimals: 0), L("字 / 分钟", "characters / min"),
             spoken: L("字每分钟", "characters per minute"), size: large, fill: deep, text: .white, bright: false)
    }
    private var peak: some View {
        tile(L("峰值速度", "Peak"), TypingCardSnapshot.number(figures?.peak, decimals: 0), L("字 / 分钟", "characters / min"),
             spoken: L("字每分钟", "characters per minute"), size: medium, fill: pale, text: .primary, bright: false)
    }
    private var codeLength: some View {
        tile(L("平均码长", "Keys / char"), TypingCardSnapshot.number(figures?.codeLength, decimals: 2), L("键 / 字", "keys / character"),
             spoken: L("键每字", "keys per character"), size: medium, fill: Color(.secondarySystemGroupedBackground), text: .primary, bright: false)
    }
    private var keyRate: some View {
        tile(L("击键频率", "Key rate"), TypingCardSnapshot.number(figures?.keysPerSecond, decimals: 1), L("键 / 秒", "keys / sec"),
             spoken: L("键每秒", "keys per second"), size: medium, fill: Self.warm, text: Self.ink, bright: true)
    }
    /// One figure on its tile: what it is, the figure, and its unit along the bottom. `spoken` is the unit as
    /// VoiceOver says it. On a `bright` tile the label and the unit stay closer to the full ink, which the small
    /// text needs against a saturated colour.
    private func tile(_ label: String, _ value: String, _ unit: String, spoken: String, size: CGFloat, fill: Color, text: Color, bright: Bool) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(label).font(.caption.weight(.semibold)).lineLimit(1).minimumScaleFactor(0.7).opacity(bright ? 0.9 : 0.78)
            Text(value).font(.system(size: size, weight: .heavy, design: .rounded)).monospacedDigit().lineLimit(1).minimumScaleFactor(0.4)
                .opacity(value == "—" ? 0.3 : 1)
            Text(unit).font(.caption2.weight(.medium)).lineLimit(1).minimumScaleFactor(0.7).opacity(bright ? 0.85 : 0.62)
        }.foregroundStyle(text)
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .leading)
            .padding(.horizontal, 12).padding(.vertical, 9)
            .background(fill, in: RoundedRectangle(cornerRadius: 18, style: .continuous))
            .accessibilityElement(children: .ignore)
            .accessibilityLabel(label)
            .accessibilityValue(value == "—" ? L("暂无", "None yet") : value + " " + spoken)
    }
}
/// Lays blocks side by side, their widths in the ratio of `weights`, each as tall as the tallest.
private struct TypingStatsColumns: Layout {
    var weights: [CGFloat]
    var spacing: CGFloat
    private func widths(_ total: CGFloat) -> [CGFloat] {
        let free = max(0, total - spacing * CGFloat(max(0, weights.count - 1))), sum = max(weights.reduce(0, +), 1)
        return weights.map { free * $0 / sum }
    }
    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize {
        let width = proposal.width ?? 0
        let heights = zip(subviews, widths(width)).map { $0.sizeThatFits(ProposedViewSize(width: $1, height: nil)).height }
        return CGSize(width: width, height: heights.max() ?? 0)
    }
    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
        var x = bounds.minX
        for (subview, width) in zip(subviews, widths(bounds.width)) {
            subview.place(at: CGPoint(x: x, y: bounds.minY), proposal: ProposedViewSize(width: width, height: bounds.height))
            x += width + spacing
        }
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
