import SwiftUI
import StoreKit
import UniformTypeIdentifiers
import RimesCore

@main
struct RimesApp: App {
    @StateObject private var model = SettingsModel()
    /// One session for the whole app: every page shows the same account.
    @StateObject private var account = ServiceAccountModel.makeForApp()
    /// This iPhone as one of the user's devices, and what the others sent to it.
    @StateObject private var devices = DeviceLinkModel.makeForApp()
    @StateObject private var inbox = DeviceInboxModel()
    /// The watch app may wake this app in the background to borrow 犀术AI (WatchBridge).
    init() { WatchBridge.shared.start() }
    var body: some Scene { WindowGroup { HomeView().modifier(ServiceAccountLink()).modifier(DeviceLinkLife()).environmentObject(model).environmentObject(account).environmentObject(devices).environmentObject(inbox).tint(.teal).task {
        #if DEBUG
        await DevelopmentSmoke.runIfRequested()
        #endif
    } } }
}
@MainActor final class SettingsModel: ObservableObject {
    @Published var value = AppConfiguration()
    @Published var error: String?
    /// False until the saved settings have been read. The watch can start this app while the
    /// phone is locked, when their file is closed.
    private(set) var loaded = false
    init() {
        loadIfNeeded()
        do { try MobileOfficialPlugins.prepare() }
        catch { self.error = error.localizedDescription }
    }
    /// Reads the saved settings unless that has been done. Called again when the app comes to the front.
    func loadIfNeeded() {
        let store = ConfigurationStore()
        guard !loaded, store.isReadable else { return }
        value = store.load(); loaded = true
    }
    func save() {
        // Never put the defaults in the place of settings that were not read.
        guard loaded else { error = L("设置还没有读出来，这次的更改没有保存。请解锁后重新打开 App。", "The settings could not be read yet, so this change was not saved. Unlock the phone and reopen the app."); return }
        do { try ConfigurationStore().save(value) } catch { self.error = error.localizedDescription }
    }
}
/// The app's pages. The bar at the bottom switches between them, and each keeps its own
/// navigation stack, so coming back to a page finds it where it was left.
enum HomeTab: String, CaseIterable {
    case start, plugins, settings, me

    var title: String {
        switch self {
        case .start: return L("首页", "Home")
        case .plugins: return L("插件", "Plugins")
        case .settings: return L("设置", "Settings")
        case .me: return L("我的", "Me")
        }
    }

    var symbol: String {
        switch self {
        case .start: return "house"
        case .plugins: return "puzzlepiece.extension"
        case .settings: return "gearshape"
        case .me: return "person.crop.circle"
        }
    }
}

struct HomeView: View {
    @EnvironmentObject private var model: SettingsModel
    @EnvironmentObject private var inbox: DeviceInboxModel
    /// The page last shown, kept for the scene so the app reopens where it was.
    @SceneStorage("home.tab") private var tab = HomeTab.start
    var body: some View {
        TabView(selection: $tab) {
            ForEach(HomeTab.allCases, id: \.self) { item in
                NavigationStack { page(item) }
                    .tabItem { Label(item.title, systemImage: item.symbol) }
                    .badge(item == .plugins ? inbox.unread : 0)
                    .tag(item)
            }
        }
        .alert(L("无法保存", "Could not save"), isPresented: Binding(get: { model.error != nil }, set: { if !$0 { model.error = nil } })) { Button("OK") { model.error = nil } } message: { Text(model.error ?? "") }
    }

    @ViewBuilder private func page(_ tab: HomeTab) -> some View {
        switch tab {
        case .start: StartPage()
        case .plugins: PluginsPage()
        case .settings: SettingsPage()
        case .me: MePage()
        }
    }
}

/// Who is signed in on this device, as the account rows of 首页 and 我的 show it.
enum HomeAccount: Equatable {
    /// Not read yet.
    case unknown
    case signedOut
    /// `name` is the account's address, or who it is on the platform it signs in with. It is empty for an
    /// account the service gives neither for.
    case signedIn(name: String, member: Bool)

    @MainActor init(_ model: ServiceAccountModel) {
        #if DEBUG
        if let preview = DevelopmentSmoke.accountPreview { self = preview; return }
        #endif
        guard model.loaded else { self = .unknown; return }
        guard model.phase == .signedIn, let session = model.credentials else { self = .signedOut; return }
        self = .signedIn(name: session.displayName.trimmingCharacters(in: .whitespacesAndNewlines), member: model.membership != nil)
    }
}

/// 会员: shown beside the account's name while a membership lasts, and nowhere else. It is granted by the
/// service's owner, so nothing here leads to getting one.
struct MemberBadge: View {
    var body: some View {
        Text(L("会员", "Member")).font(.caption.weight(.semibold)).foregroundStyle(.white)
            .padding(.horizontal, 8).padding(.vertical, 3)
            .background(Color.teal, in: Capsule())
            .fixedSize()
            .accessibilityIdentifier("account.member")
    }
}

/// 首页: what the app is and who is signed in, the typing stats last saved from the keyboard, and the first
/// things to do.
private struct StartPage: View {
    @Environment(\.scenePhase) private var phase
    @Environment(\.dynamicTypeSize) private var typeSize
    @EnvironmentObject private var account: ServiceAccountModel
    /// The figures of the stats card last saved from the keyboard.
    @State private var record: TypingCardRecord?
    @State private var showingCard = false
    var body: some View {
        List {
            Section {
                HStack(spacing: 16) {
                    Image("BrandLogo").resizable().scaledToFit()
                        .frame(width: 72, height: 72)
                        .clipShape(RoundedRectangle(cornerRadius: 16))
                        .accessibilityHidden(true)
                    VStack(alignment: .leading, spacing: 8) {
                        Text("\(ProductBrand.name)").font(.system(size: 32, weight: .bold, design: .rounded))
                        VStack(alignment: .leading, spacing: 4) {
                            Text(L("世界对智者太过挑剔", "The world is too hard on the wise."))
                            Text(L("好奇的人需要朋友", "Curious minds need friends."))
                        }.font(.system(size: 13)).foregroundStyle(.secondary)
                            .lineLimit(1).minimumScaleFactor(0.8)
                    }.frame(maxWidth: .infinity, alignment: .leading)
                }.padding(.vertical, 12)
                    .accessibilityElement(children: .combine)
                    .accessibilityIdentifier("settings.home.hero")
                // Accounts are shown wherever the account page is: see ServiceFeature.
                if ServiceFeature.isEnabled() {
                    NavigationLink { ServiceAccountView() } label: { accountLabel }
                        .accessibilityIdentifier("settings.home.account")
                }
            }.listRowBackground(Color.teal.opacity(0.08))
            // Whoever has stats sees them first; before that, setting the keyboard up comes first.
            if record != nil { stats; setup } else { setup; stats }
        }.navigationTitle(L("欢迎", "Welcome"))
        .navigationDestination(isPresented: $showingCard) { TypingStatsCardView() }
        .onAppear { reload() }
        .onChange(of: phase) { _, value in if value == .active { reload() } }
    }

    /// The brand card's second row: who is signed in, or the way to sign in.
    @ViewBuilder private var accountLabel: some View {
        switch HomeAccount(account) {
        case .signedIn(let name, let member):
            Label {
                let shown = name.isEmpty ? L("已登录", "Signed in") : name
                // On one line when the name fits beside the state, otherwise the state goes under it. Only the
                // largest text sizes let the name take more than one line.
                ViewThatFits(in: .horizontal) {
                    HStack(spacing: 8) { Text(shown).lineLimit(1); Spacer(minLength: 0); accountState(name: name, member: member) }
                    VStack(alignment: .leading, spacing: 2) { Text(shown).lineLimit(typeSize.isAccessibilitySize ? 3 : 1).truncationMode(.middle); accountState(name: name, member: member) }
                }
            } icon: { Image(systemName: "person.crop.circle.fill") }
        case .signedOut:
            Label(L("登录或注册", "Sign in or register"), systemImage: "person.crop.circle")
        case .unknown:
            // Keeps the row's height until the session is read, without saying something that may be wrong.
            Label(L("登录或注册", "Sign in or register"), systemImage: "person.crop.circle").hidden()
        }
    }

    /// A member's badge says that the account is signed in too.
    @ViewBuilder private func accountState(name: String, member: Bool) -> some View {
        if member { MemberBadge() }
        else if !name.isEmpty { Text(L("已登录", "Signed in")).font(.footnote).foregroundStyle(.secondary).lineLimit(1) }
    }

    private var setup: some View {
        Section(L("开始使用", "Get started")) {
            NavigationLink { SetupView() } label: { Label(L("启用 \(ProductBrand.name) 键盘", "Enable \(ProductBrand.name) keyboard"), systemImage: "keyboard") }
            NavigationLink { PlaygroundView() } label: { Label(L("输入体验", "Try typing"), systemImage: "square.and.pencil") }
        }
    }

    /// The figures of the card last saved, as a mosaic of tiles. The card itself, to share, save or delete, is one
    /// tap away: on the block or on the button in the header. With no card saved that page says how to get one.
    private var stats: some View {
        Section {
            TypingStatsSummaryView(figures: record?.figures)
                .contentShape(Rectangle()).onTapGesture { showingCard = true }
                .listRowInsets(EdgeInsets()).listRowBackground(Color.clear)
                .accessibilityIdentifier("settings.home.stats")
        } header: {
            HStack {
                Text(L("打字统计", "Typing stats"))
                Spacer()
                Button { showingCard = true } label: { Image(systemName: "square.and.arrow.up") }
                    .accessibilityLabel(L("打字统计卡片", "Typing stats card"))
                    .accessibilityIdentifier("settings.home.stats.card")
            }
        }
    }

    private func reload() { record = TypingCardStore().record() }
}

/// The hosts that plugins belong to, in the order the 插件 page shows them. A host that comes to this phone
/// later is one more case here, and so one more segment on the page, not one more page in the bar.
private enum PluginHost: String, CaseIterable {
    case buffer, inbox, extensions

    /// 信箱 is there with the account, and as long as it holds something.
    static func shown(hasTexts: Bool) -> [PluginHost] { allCases.filter { $0 != .inbox || hasTexts || ServiceFeature.isEnabled() } }

    var title: String {
        switch self {
        case .buffer: return L("缓冲区", "Buffer")
        case .inbox: return L("信箱", "Inbox")
        // The longest name sets the width of all segments, and the button that empties the inbox stands beside them.
        case .extensions: return L("内置扩展", "Extensions")
        }
    }
}

/// 插件: pages inside the page. The switch at the top picks a host, and so does a swipe left or right.
///
/// Only the host being shown is in the view tree. A paging `TabView` was tried first and gave every list but
/// the first the wrong side margins, so the pages are not laid side by side.
private struct PluginsPage: View {
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @EnvironmentObject private var inbox: DeviceInboxModel
    /// The host last shown, kept for the scene like the page itself.
    @SceneStorage("plugins.host") private var host = PluginHost.buffer
    /// Which way the last switch went. The host that comes in slides in from that side.
    @State private var forward = true
    var body: some View {
        ZStack {
            switch host {
            case .buffer: BufferHostPage().transition(arrival)
            case .inbox: InboxHostPage().transition(arrival)
            case .extensions: ExtensionsHostPage().transition(arrival)
            }
        }
        // Beside the list's own scrolling, not instead of it: only a clearly sideways drag changes the host.
        .simultaneousGesture(DragGesture(minimumDistance: 30).onEnded { drag in
            let across = drag.translation.width, down = drag.translation.height
            guard abs(across) > 60, abs(across) > 2 * abs(down) else { return }
            step(across < 0 ? 1 : -1)
        })
        .navigationTitle(HomeTab.plugins.title)
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            ToolbarItem(placement: .principal) {
                Picker(HomeTab.plugins.title, selection: Binding(get: { host }, set: { show($0) })) {
                    ForEach(hosts, id: \.self) { Text($0 == .inbox && $0 != host && inbox.unread > 0 ? "\($0.title) \(inbox.unread)" : $0.title).tag($0) }
                }.pickerStyle(.segmented).fixedSize()
                    .accessibilityIdentifier("settings.plugins.host")
            }
        }
    }

    private var hosts: [PluginHost] { PluginHost.shown(hasTexts: !inbox.items.isEmpty) }

    /// The host going away only fades, so its direction never has to be known; the one arriving also slides,
    /// unless the person asked the system for less motion.
    private var arrival: AnyTransition {
        if reduceMotion { return .opacity }
        return .asymmetric(insertion: .offset(x: forward ? 60 : -60).combined(with: .opacity), removal: .opacity)
    }

    private func show(_ next: PluginHost) {
        guard next != host, let from = hosts.firstIndex(of: host), let to = hosts.firstIndex(of: next) else { return }
        forward = to > from
        withAnimation(.snappy(duration: 0.25)) { host = next }
    }

    /// To the next host or the previous one; nothing happens past either end.
    private func step(_ by: Int) {
        guard let index = hosts.firstIndex(of: host), hosts.indices.contains(index + by) else { return }
        show(hosts[index + by])
    }
}

/// 缓冲区: what the keyboard's Buffer can run.
private struct BufferHostPage: View {
    var body: some View {
        List {
            Section(L("AI 助手", "AI assistants")) {
                NavigationLink { AssistantView() } label: { Label(L("AI 助手与快捷入口", "AI assistant & quick entrance"), systemImage: "wand.and.stars") }
                NavigationLink { PoemLibraryView() } label: { Label(L("AI 作诗：句式与词卡", "AI Poem: patterns & word cards"), systemImage: "text.book.closed") }
            }
            Section(L("缓冲插件", "Buffer plugins")) {
                NavigationLink { OfficialPluginsView(kind: "buffer") } label: { Label(L("官方插件", "Official plugins"), systemImage: "puzzlepiece.extension") }
                NavigationLink { TranslationSetupView() } label: { Label(L("Apple 本地翻译语言包", "Apple translation languages"), systemImage: "translate") }
            }
        }
    }
}

/// 内置扩展: features that work on typing itself.
private struct ExtensionsHostPage: View {
    var body: some View {
        List {
            Section {
                NavigationLink { OfficialPluginsView(kind: "extension") } label: { Label(L("官方插件", "Official plugins"), systemImage: "puzzlepiece.extension") }
            }
            Section(L("并击", "Slide chords")) {
                NavigationLink { ChordProfilesView() } label: { Label(L("滑动并击与键位", "Slide chords & mappings"), systemImage: "hand.draw") }
            }
        }
    }
}

/// 设置: which scheme types, how the keyboard looks and behaves, the AI service, and this device's data.
private struct SettingsPage: View {
    @EnvironmentObject private var model: SettingsModel
    @EnvironmentObject private var devices: DeviceLinkModel
    /// isaac2026 is listed only while the slide-chord plugin is on.
    private var chordPluginOn: Bool { (try? MobileOfficialPlugins.makeStore().isEnabled(legacyID: "chord")) == true }
    var body: some View {
        List {
            Section(L("输入方案", "Input schemes")) {
                Picker(selection: $model.value.scheme) { ForEach(InputScheme.allCases.filter { $0 != .chord || chordPluginOn || model.value.scheme == .chord }) { Text($0.title).tag($0) } } label: { Label(L("默认方案", "Default scheme"), systemImage: "character.cursor.ibeam") }.onChange(of: model.value.scheme) { _,_ in do { try RimeSchemeStore().activate(nil); model.value.schemeSelectionRevision = UUID(); model.save() } catch { model.error = error.localizedDescription } }
                NavigationLink { RimeSchemesView() } label: { Label(L("Rime 方案包与导入", "Rime schemes & import"), systemImage: "shippingbox") }
                NavigationLink { ExtraSchemesSetupView() } label: { Label(L("语音与手写（实验）", "Voice & handwriting (experimental)"), systemImage: "mic") }
            }
            Section(L("键盘与外观", "Keyboard & appearance")) {
                NavigationLink { InputHabitsView() } label: { Label(L("输入习惯", "Input preferences"), systemImage: "slider.horizontal.3") }
                NavigationLink { KeyboardAppearanceView() } label: { Label(L("键盘布局与换肤", "Keyboard layout & skins"), systemImage: "keyboard") }
                NavigationLink { StatusSkinsView() } label: { Label(L("宠物轮换", "Pet rotation"), systemImage: "pawprint") }
            }
            Section {
                NavigationLink { ProvidersView() } label: { Label(L("AI 服务", "AI services"), systemImage: "sparkles") }
                if ServiceFeature.isEnabled() {
                    NavigationLink { SettingsSyncView() } label: {
                        LabeledContent { if let summary = devices.state.sync.summary { Text(summary) } }
                            label: { Label(L("设置同步", "Settings sync"), systemImage: "arrow.triangle.2.circlepath") }
                    }.accessibilityIdentifier("settings.sync")
                }
                NavigationLink { DataManagementView() } label: { Label(L("数据管理", "Data management"), systemImage: "externaldrive") }
            }
        }.navigationTitle(HomeTab.settings.title)
    }
}

/// 我的: the account and the app itself.
private struct MePage: View {
    @EnvironmentObject private var account: ServiceAccountModel
    @EnvironmentObject private var devices: DeviceLinkModel
    var body: some View {
        List {
            if ServiceFeature.isEnabled() {
                Section {
                    NavigationLink { ServiceAccountView() } label: { accountCard }
                        .accessibilityIdentifier("settings.home.service")
                }.listRowBackground(Color.teal.opacity(0.08))
                Section {
                    NavigationLink { DevicesView() } label: {
                        LabeledContent { if devices.state.isSignedIn, !devices.state.recipients.isEmpty { Text(L("已配对 \(devices.state.recipients.count) 台", "\(devices.state.recipients.count) paired")) } }
                            label: { Label(L("我的设备", "My devices"), systemImage: "laptopcomputer.and.iphone") }
                    }.accessibilityIdentifier("me.devices")
                }
            }
            Section {
                NavigationLink { StoreUpdateView() } label: { Label(L("检查更新", "Software update"), systemImage: "arrow.down.circle") }
                NavigationLink { PrivacyView() } label: { Label(L("隐私与第三方许可", "Privacy & licenses"), systemImage: "hand.raised") }
                Text("\(ProductBrand.name) " + (Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0.1.0")).font(.caption).foregroundStyle(.secondary)
            } footer: {
                VStack(spacing: 0) {
                    Link("xsime.com", destination: URL(string: "https://xsime.com")!)
                        .accessibilityLabel(L("官网，xsime.com", "Website, xsime.com"))
                        .accessibilityIdentifier("settings.home.website")
                        .frame(minHeight: 44)
                    Link("pm@scholay.com", destination: URL(string: "mailto:pm@scholay.com")!)
                        .accessibilityLabel(L("联系邮箱，pm@scholay.com", "Email, pm@scholay.com"))
                        .accessibilityIdentifier("settings.home.email")
                        .frame(minHeight: 44)
                }.font(.footnote).frame(maxWidth: .infinity)
            }
        }.navigationTitle(HomeTab.me.title)
    }

    /// Who is signed in, and until when a membership lasts. Everything about the account is behind it.
    private var accountCard: some View {
        HStack(spacing: 14) {
            let shown = HomeAccount(account)
            Image(systemName: shown == .signedOut ? "person.crop.circle.badge.plus" : "person.crop.circle.fill")
                .font(.system(size: 40)).foregroundStyle(.tint).frame(width: 52).accessibilityHidden(true)
            VStack(alignment: .leading, spacing: 4) {
                switch shown {
                case .signedIn(let name, let member):
                    Text(name.isEmpty ? L("已登录", "Signed in") : name).font(.headline).lineLimit(1).truncationMode(.middle)
                    if member, let membership = account.membership {
                        HStack(spacing: 8) {
                            MemberBadge()
                            Text(ServiceText.membershipValidity(membership, chinese: L("zh", "en") == "zh")).font(.footnote).foregroundStyle(.secondary)
                        }
                    } else {
                        Text(L("服务与账号", "Service & account")).font(.footnote).foregroundStyle(.secondary)
                    }
                case .signedOut:
                    Text(L("登录或注册", "Sign in or register")).font(.headline)
                    Text(L("登录后直接使用犀术AI", "Sign in to use XSIME AI")).font(.footnote).foregroundStyle(.secondary)
                case .unknown:
                    // Keeps the row's height until the session is read, without saying something that may be wrong.
                    Text(L("登录或注册", "Sign in or register")).font(.headline).hidden()
                    Text(L("服务与账号", "Service & account")).font(.footnote).hidden()
                }
            }
        }.padding(.vertical, 8).accessibilityElement(children: .combine)
    }
}
struct SetupView: View {
    var body: some View {
        List {
            Section(L("添加键盘", "Add the keyboard")) {
                Text(L("1. 打开系统设置 → 通用 → 键盘 → 键盘。\n2. 点击“添加新键盘”，选择 \(ProductBrand.name)。\n3. 回到输入框，长按地球按钮切换至 \(ProductBrand.name)。", "1. Open Settings → General → Keyboard → Keyboards.\n2. Tap Add New Keyboard and choose \(ProductBrand.name).\n3. In a text field, hold the globe key and choose \(ProductBrand.name)."))
                Button(L("打开设置", "Open Settings")) { if let url = URL(string: UIApplication.openSettingsURLString) { UIApplication.shared.open(url) } }
            }
            Section(L("完全访问是可选的", "Full Access is optional")) {
                Text(L("普通输入、Buffer 和统计图片预览可离线使用。键盘内图片导出、剪贴板、联网 AI 和在自己的设备之间传文字需要完全访问；保存到相册时只申请添加照片的权限，AI 发送还会单独征求同意。", "Typing, Buffer and stats previews work offline. Image export, clipboard access, online AI and passing text between your own devices need Full Access in the keyboard. Saving to Photos requests add-only access; AI sends require separate consent."))
                Text(L("密码等安全输入框、禁止第三方键盘的 App 将使用系统键盘。", "Secure fields and apps that disallow third-party keyboards use the system keyboard."))
            }
        }.navigationTitle(L("启用键盘", "Enable keyboard"))
    }
}
struct PlaygroundView: View {
    @State private var text = ""
    @State private var second = ""
    var body: some View {
        Form {
            Section(L("使用系统地球键切换至 \(ProductBrand.name)", "Switch to \(ProductBrand.name) using the globe key")) { TextEditor(text: $text).frame(minHeight: 170).accessibilityIdentifier("playground.primary") }
            Section(L("另一个输入框", "Another field")) { TextField(L("测试切换输入目标", "Test switching fields"), text: $second).submitLabel(.send).accessibilityIdentifier("playground.secondary") }
            #if DEBUG
            NavigationLink(L("本地引擎检查", "Local engine check")) { EngineCheckView() }
            #endif
        }.navigationTitle(L("输入体验", "Try typing"))
    }
}
struct EngineCheckView: View {
    @State private var text = "nihao"
    @State private var scheme: InputScheme = .pinyin
    @State private var candidates = [String]()
    private let engine = MobileEngine()
    var body: some View {
        Form {
            Picker("Scheme", selection: $scheme) { ForEach([InputScheme.pinyin,.ziranma,.wubi86,.lingxiWubi]) { Text($0.title).tag($0) } }
            TextField("Code",text:$text).textInputAutocapitalization(.never).autocorrectionDisabled()
            Button(L("检查候选", "Check candidates")) {
                guard engine.select(schema: scheme.schemaID) else { candidates = ["Engine unavailable"]; return }
                var snapshot = EngineSnapshot(); for c in text.unicodeScalars { snapshot = engine.process(key: Int32(c.value)) }; candidates = snapshot.candidates
            }
            ForEach(Array(candidates.enumerated()),id:\.offset) { Text($0.element) }
        }.navigationTitle(L("引擎检查", "Engine check"))
    }
}
struct ProvidersView: View {
    @EnvironmentObject private var model: SettingsModel
    @EnvironmentObject private var account: ServiceAccountModel
    @State private var editing: ProviderConfiguration?
    @State private var askingConsent = false
    /// Under the name: where 犀术AI comes from and the filed model behind it, or the model the user entered.
    private func detail(_ p: ProviderConfiguration) -> String {
        guard p.id == BuiltInAI.providerID else { return p.model }
        let source = L("来自已登录的账号", "From the signed-in account")
        return source + "\n" + ServiceText.modelNotice(model.value.serviceNote.shownModel, chinese: L("zh", "en") == "zh")
    }
    var body: some View {
        List {
            // Listed while signed out too, so the service that needs no key can be found here.
            if ServiceFeature.isEnabled(), account.loaded, account.phase != .signedIn {
                Section {
                    NavigationLink { ServiceAccountView() } label: {
                        Label { VStack(alignment: .leading) { Text(L("犀术AI", "XSIME AI")); Text(L("登录后直接使用，不用填 API Key", "Sign in to use it. No API key needed")).font(.caption).foregroundStyle(.secondary) } }
                            icon: { Image(systemName: "person.crop.circle.badge.plus") }
                    }.accessibilityIdentifier("ai.entry.signIn")
                }
            }
            Section {
                ForEach(model.value.providers) { p in
                    Button { if p.id == BuiltInAI.providerID { model.value.selectedProvider = p.id; model.save(); askingConsent = model.value.needsBuiltInAIConsent } else { editing = p } } label: { HStack { VStack(alignment:.leading) { Text(p.name).foregroundStyle(Color.primary); Text(detail(p)).font(.caption).foregroundStyle(Color.secondary) }; Spacer(); if model.value.selectedProvider == p.id { Image(systemName:"checkmark.circle.fill") } } }
                    .swipeActions { if p.id != BuiltInAI.providerID { Button(role:.destructive) { do { try KeychainStore().delete(p.id); model.value.providers.removeAll { $0.id == p.id }; if model.value.selectedProvider == p.id { model.value.selectedProvider = model.value.providers.first?.id }; model.save() } catch { model.error = error.localizedDescription } } label: { Label(L("删除", "Delete"),systemImage:"trash") }.tint(.red) } }
                }
                Button { editing = ProviderConfiguration() } label: { Label(L("添加服务", "Add service"),systemImage:"plus") }
            } footer: {
                VStack(alignment: .leading, spacing: 8) {
                    Text(L("已选 AI 服务用于快问快答、AI 润色、AI 作诗和 AI 字符画。Apple 本地翻译使用本机语言包，单独在“Apple 本地翻译语言包”中准备。", "The selected AI service powers Quick Q&A, AI Polish, AI Poem and AI Text Art. Apple on-device translation uses language packs prepared separately under Apple translation languages."))
                    if model.value.providers.contains(where: { $0.id == BuiltInAI.providerID }) {
                        Text(L("“犀术AI”来自已登录的服务，不需要 API Key；点一下即选用，发送许可在“服务与账号”里设置，退出登录后自动移除。", "XSIME AI comes from the service you are signed in to and needs no API key. Tap to select it; its sending permission is under Service & account, and it is removed when you sign out."))
                    }
                    Text(L("使用自己的 API Key。支持采用通用接口格式的 HTTPS AI 服务。Key 仅保存在本设备 Keychain。", "Bring your own API key. Supports HTTPS AI services using a general-purpose interface format. Keys stay in this device's Keychain."))
                }
            }
        }.navigationTitle(L("AI 服务", "AI services"))
        .sheet(item:$editing) { ProviderEditor(provider:$0).environmentObject(model) }
        .sheet(isPresented: $askingConsent) { BuiltInAIConsentView().environmentObject(model) }
    }
}
struct ProviderEditor: View {
    @EnvironmentObject private var model: SettingsModel
    @Environment(\.dismiss) private var dismiss
    @State var provider: ProviderConfiguration
    @State private var key = ""
    @State private var consent = false
    @State private var models = [String]()
    @State private var message = ""
    @State private var probing = false
    var body: some View {
        NavigationStack {
            Form {
                Section {
                    TextField(L("名称", "Name"),text:$provider.name)
                    TextField("https://api.example.com/v1",text:$provider.baseURL).keyboardType(.URL).textInputAutocapitalization(.never).autocorrectionDisabled().onChange(of:provider.baseURL) { _,_ in consent = false }
                    SecureField("API Key",text:$key).textInputAutocapitalization(.never).autocorrectionDisabled()
                    TextField("Model ID",text:$provider.model).textInputAutocapitalization(.never).autocorrectionDisabled()
                    Button(probing ? L("查询中…", "Loading…") : L("查询模型列表", "Fetch models")) {
                        probing = true; message = ""
                        Task { do { models = try await AIClient().models(provider:provider,key:key); message = models.isEmpty ? L("列表为空，可手动填写模型 ID", "No models returned; enter a model ID manually") : "" } catch { message = L("查询失败，可手动填写模型 ID", "Lookup failed; enter a model ID manually") }; probing = false }
                    }.disabled(probing || key.isEmpty || (try? provider.endpoint("models")) == nil)
                    Text(L("查询模型列表会将 API Key 发送到上方地址，不发送 Buffer 文本。查询失败不影响手动填写和保存。", "Fetching models sends the API key to the address above, without Buffer text. You can enter and save a model ID even if lookup fails.")).font(.caption).foregroundStyle(.secondary)
                    if !models.isEmpty { Picker("Models",selection:$provider.model) { Text(provider.model).tag(provider.model); ForEach(models.filter { $0 != provider.model },id:\.self) { Text($0).tag($0) } } }
                } header: { Text(L("连接信息", "Connection")) } footer: {
                    Text(L("保存并选用后，在键盘选择快问快答、AI 润色、AI 作诗或 AI 字符画，输入内容并点 ▶ 执行。请先为 \(ProductBrand.name) 开启完全访问。Apple 本地翻译始终使用本机语言包。", "After Save & select, choose Quick Q&A, AI Polish, AI Poem or AI Text Art in the keyboard, enter text and tap ▶ to run. Enable Full Access for \(ProductBrand.name) first. Apple on-device translation uses the device's language packs."))
                }
                Section(L("发送许可", "Sending permission")) {
                    Text(provider.consentIdentity.isEmpty ? L("填写有效地址后显示接收方", "Enter a valid endpoint to see the recipient") : provider.consentIdentity).font(.caption).textSelection(.enabled)
                    Toggle(L("允许将主动提交的 Buffer 文本发送到此服务", "Allow explicitly submitted Buffer text to be sent to this service"),isOn:$consent)
                    Text(L("不会自动发送打字记录、宿主全文或剪贴板。服务方的数据处理政策适用；不同意也可以保存配置并使用离线输入。", "No typing history, host documents or clipboard are sent automatically. The provider's data policy applies. You may save without consent and keep typing offline.")).font(.caption)
                }
                if !message.isEmpty { Text(message).foregroundStyle(.red) }
            }.navigationTitle(L("AI 配置", "AI configuration"))
            .toolbar { ToolbarItem(placement:.cancellationAction) { Button(L("取消", "Cancel")) { dismiss() } }; ToolbarItem(placement:.confirmationAction) { Button(L("保存并选用", "Save & select")) { save() } } }
            .onAppear { do { key = try KeychainStore().read(provider.id); consent = model.value.consents.contains(provider.consentIdentity) } catch { message = L("无法读取密钥", "Could not read key") } }
        }
    }
    private func save() {
        do {
            _ = try provider.endpoint("chat/completions")
            guard !provider.name.trimmingCharacters(in:.whitespacesAndNewlines).isEmpty, !provider.model.trimmingCharacters(in:.whitespacesAndNewlines).isEmpty else { message = L("请填写名称和模型 ID", "Enter a name and model ID"); return }
            try KeychainStore().save(key,id:provider.id)
            var next = model.value
            let old = next.providers.first { $0.id == provider.id }
            next.providers.removeAll { $0.id == provider.id }; next.providers.append(provider); next.selectedProvider = provider.id
            if let old { next.consents.removeAll { $0 == old.consentIdentity } }
            if consent { next.consents.append(provider.consentIdentity) }
            try ConfigurationStore().save(next); model.value = next; dismiss()
        } catch { message = error.localizedDescription }
    }
}
struct StatusSkinsView: View {
    @EnvironmentObject private var model: SettingsModel
    private var chosen: [StatusSkin] { StatusSkin.rotation(model.value.statusSkins ?? []) }
    var body: some View {
        List {
            Section { Text(L("轻点键盘 Buffer 左上角的宠物，会在选中的主题之间轮换，同时切换整个键盘的配色，包括并击键盘。", "Tap the pet at the top left of the Buffer to rotate through these themes. The whole keyboard, including chord mode, changes colors with it.")).font(.callout) }
            Section(L("轮换的样式", "Looks in the rotation")) {
                ForEach(StatusSkin.themes) { skin in
                    Toggle(skin.title + (skin.isNoto ? L("（动画）", " (animated)") : ""), isOn: Binding(get: { chosen.contains(skin) }, set: { on in
                        var next = chosen
                        if on { next.append(skin) } else if next.count > 1 { next.removeAll { $0 == skin } }
                        model.value.statusSkins = StatusSkin.themes.filter(next.contains).map(\.rawValue)
                        model.value.statusSkinsRevision = UUID(); model.save()
                    }))
                }
            }
            Section { Text(L("动画宠物来自 Google Noto Animated Emoji，采用 CC BY 4.0 许可；为键盘缩小为 96 像素并精简了帧。", "Animated pets: Google Noto Animated Emoji, licensed CC BY 4.0; resized to 96 px with fewer frames for the keyboard.")).font(.caption).foregroundStyle(.secondary) }
        }.navigationTitle(L("宠物轮换", "Pet rotation"))
    }
}
struct PoemLibraryView: View {
    @EnvironmentObject private var model: SettingsModel
    @State private var pattern: PoemPattern?
    @State private var card: PoemWordCard?
    var body: some View {
        List {
            Section {
                AIServiceEntry { title, detail, symbol in
                    Label { VStack(alignment: .leading) { Text(title); Text(detail).font(.caption).foregroundStyle(.secondary) } } icon: { Image(systemName: symbol) }
                }
            }
            Section { Text(L("在键盘里打开“AI 作诗”，点输入行左侧的选项键选择即兴、藏头或藏尾，以及每句字数、句式和词卡。写好后点 ▶ 才会生成。", "Open AI Poem in the keyboard and use the options key left of the input line to choose improvise, hidden start or hidden end, line length, pattern and word cards. Nothing is generated until you tap ▶.")).font(.callout) }
            Section(L("内置句式", "Built-in patterns")) {
                ForEach(PoemPattern.builtIn) { item in VStack(alignment: .leading, spacing: 2) { Text(item.name); Text(item.instruction).font(.caption).foregroundStyle(.secondary) } }
            }
            Section {
                ForEach(model.value.poemLibrary.patterns) { item in
                    Button { pattern = item } label: { VStack(alignment: .leading, spacing: 2) { Text(item.name).foregroundStyle(.primary); Text(item.instruction).font(.caption).foregroundStyle(.secondary).lineLimit(2) } }
                }.onDelete { model.value.poemLibrary.patterns.remove(atOffsets: $0); model.save() }
                Button { pattern = PoemPattern() } label: { Label(L("添加句式", "Add pattern"), systemImage: "plus") }
            } header: { Text(L("自定义句式", "Custom patterns")) } footer: { Text(L("用一句话描述格式，例如“每句以‘你’结尾，语气温柔”。", "Describe the form in a sentence, e.g. “every line ends with ‘you’, gentle tone”.")) }
            Section {
                ForEach(model.value.poemLibrary.cards) { item in
                    Button { card = item } label: { VStack(alignment: .leading, spacing: 2) { Text(item.name).foregroundStyle(.primary); Text(item.words.joined(separator: " ")).font(.caption).foregroundStyle(.secondary).lineLimit(2) } }
                }.onDelete { model.value.poemLibrary.cards.remove(atOffsets: $0); model.save() }
                Button { card = PoemWordCard() } label: { Label(L("添加词卡", "Add word card"), systemImage: "plus") }
            } header: { Text(L("词卡", "Word cards")) } footer: { Text(L("选中的词卡会让 AI 尽量把其中的词语写进诗里。", "The AI tries to weave words from the selected cards into the poem.")) }
        }.navigationTitle(L("AI 作诗", "AI Poem"))
        .sheet(item: $pattern) { PoemPatternEditor(pattern: $0).environmentObject(model) }
        .sheet(item: $card) { PoemCardEditor(card: $0).environmentObject(model) }
    }
}
struct PoemPatternEditor: View {
    @EnvironmentObject private var model: SettingsModel
    @Environment(\.dismiss) private var dismiss
    @State var pattern: PoemPattern
    @State private var message = ""
    var body: some View {
        NavigationStack {
            Form {
                TextField(L("名称，如“七绝”", "Name, e.g. “Quatrain”"), text: $pattern.name)
                TextField(L("格式要求", "Form description"), text: $pattern.instruction, axis: .vertical).lineLimit(3...6)
                Picker(L("即兴时的句数", "Lines when improvising"), selection: $pattern.lines) {
                    Text(L("不固定", "Any")).tag(Int?.none)
                    ForEach([2, 4, 6, 8, 12], id: \.self) { Text("\($0)").tag(Int?.some($0)) }
                }
                if !message.isEmpty { Text(message).foregroundStyle(.red) }
            }.navigationTitle(L("句式", "Pattern"))
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button(L("取消", "Cancel")) { dismiss() } }; ToolbarItem(placement: .confirmationAction) { Button(L("保存", "Save")) { save() } } }
        }
    }
    private func save() {
        pattern.name = pattern.name.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !pattern.name.isEmpty else { message = L("请填写名称", "Enter a name"); return }
        var next = model.value
        if let index = next.poemLibrary.patterns.firstIndex(where: { $0.id == pattern.id }) { next.poemLibrary.patterns[index] = pattern } else { next.poemLibrary.patterns.append(pattern) }
        do { try ConfigurationStore().save(next); model.value = next; dismiss() } catch { message = error.localizedDescription }
    }
}
struct PoemCardEditor: View {
    @EnvironmentObject private var model: SettingsModel
    @Environment(\.dismiss) private var dismiss
    @State var card: PoemWordCard
    @State private var words = ""
    @State private var message = ""
    var body: some View {
        NavigationStack {
            Form {
                TextField(L("名称，如“春日”", "Name, e.g. “Spring”"), text: $card.name)
                Section { TextField(L("词语，用空格或逗号分隔", "Words, separated by spaces or commas"), text: $words, axis: .vertical).lineLimit(3...8) } footer: { Text(L("例如：杏花 细雨 燕归 东风", "For example: blossom drizzle swallow breeze")) }
                if !message.isEmpty { Text(message).foregroundStyle(.red) }
            }.navigationTitle(L("词卡", "Word card"))
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button(L("取消", "Cancel")) { dismiss() } }; ToolbarItem(placement: .confirmationAction) { Button(L("保存", "Save")) { save() } } }
            .onAppear { words = card.words.joined(separator: " ") }
        }
    }
    private func save() {
        card.name = card.name.trimmingCharacters(in: .whitespacesAndNewlines)
        card.words = words.components(separatedBy: CharacterSet(charactersIn: " ,，、;；\n\t")).map { $0.trimmingCharacters(in: .whitespaces) }.filter { !$0.isEmpty }
        guard !card.name.isEmpty, !card.words.isEmpty else { message = L("请填写名称和至少一个词语", "Enter a name and at least one word"); return }
        var next = model.value
        if let index = next.poemLibrary.cards.firstIndex(where: { $0.id == card.id }) { next.poemLibrary.cards[index] = card } else { next.poemLibrary.cards.append(card) }
        do { try ConfigurationStore().save(next); model.value = next; dismiss() } catch { message = error.localizedDescription }
    }
}
struct ChordProfilesView: View {
    @EnvironmentObject private var model: SettingsModel
    @State private var importing = false
    @State private var editing: ChordProfile?
    var body: some View {
        List {
            Section { Text(L("每手：起点＋终点。途中经过的键不计入；双手全部松开时提交。划回起点恢复单键。", "Each hand selects start + end. Passed keys do not count. Release both hands to submit; return to the start for a single key.")) }
            Section(L("当前方案", "Active profile")) {
                ForEach([ChordProfile.builtIn] + model.value.profiles) { p in
                    HStack { Button(p.id == ChordProfile.builtIn.id ? L("默认并击", "Default chord") : p.name) { model.value.chord = p; model.save() }; Spacer(); if model.value.chord.id == p.id { Image(systemName:"checkmark").foregroundStyle(.teal) }; Button { editing = p.id == "builtin.flyyao" ? p.copy() : p } label: { Image(systemName:"pencil") } }
                    .contextMenu { Button(L("复制方案", "Duplicate profile")) { editing = p.copy() } }
                }
            }
            Button(L("复制默认并击", "Copy default chord")) { editing = ChordProfile.builtIn.copy() }
            Button(L("导入 JSON", "Import JSON")) { importing = true }
        }.navigationTitle(L("滑动并击", "Slide chords"))
        .fileImporter(isPresented:$importing,allowedContentTypes:[.json]) { result in
            do { let url = try result.get(); let access = url.startAccessingSecurityScopedResource(); defer { if access { url.stopAccessingSecurityScopedResource() } }; editing = try ChordProfile.imported(Data(contentsOf:url,options:.mappedIfSafe)) } catch { model.error = error.localizedDescription }
        }.sheet(item:$editing) { ChordEditor(profile:$0).environmentObject(model) }
    }
}
struct JSONDocument: FileDocument {
    static var readableContentTypes: [UTType] { [.json] }
    var data: Data
    init(_ data: Data) { self.data = data }
    init(configuration: ReadConfiguration) throws { data = configuration.file.regularFileContents ?? Data() }
    func fileWrapper(configuration: WriteConfiguration) throws -> FileWrapper { FileWrapper(regularFileWithContents:data) }
}
struct ChordEditor: View {
    @EnvironmentObject private var model: SettingsModel
    @Environment(\.dismiss) private var dismiss
    @State var profile: ChordProfile
    @State private var search = ""
    @State private var message = ""
    @State private var exporting = false
    @State private var document = JSONDocument(Data())
    var body: some View {
        NavigationStack {
            Form {
                TextField(L("名称", "Name"),text:$profile.name)
                TextField(L("左区字母", "Left keys"),text:$profile.leftKeys).textInputAutocapitalization(.never).autocorrectionDisabled()
                TextField(L("右区字母", "Right keys"),text:$profile.rightKeys).textInputAutocapitalization(.never).autocorrectionDisabled()
                Picker(L("输出编码", "Output encoding"),selection:$profile.outputEncoding) { Text("全拼").tag(ChordOutputEncoding.fullPinyin); Text("自然码").tag(ChordOutputEncoding.ziranma) }
                Picker(L("音节边界", "Syllable boundaries"),selection:$profile.boundaryPolicy) { Text(L("每批次", "Each batch")).tag(ChordBoundaryPolicy.legacyBatches); Text(L("按映射类型", "By mapping kind")).tag(ChordBoundaryPolicy.explicitSyllables) }
                Section(L("映射", "Mappings")) {
                    TextField(L("查找键或拼音", "Find keys or pinyin"),text:$search).textInputAutocapitalization(.never)
                    ForEach(profile.mappings.indices.filter { search.isEmpty || profile.mappings[$0].keys.contains(search) || profile.mappings[$0].output.contains(search) },id:\.self) { i in
                        HStack {
                            TextField("keys",text:$profile.mappings[i].keys).frame(width:65)
                            TextField("pinyin",text:$profile.mappings[i].output)
                            Picker("Kind",selection:$profile.mappings[i].kind) { Text(L("音节", "Syllable")).tag(ChordMappingKind.syllable); Text(L("片段", "Fragment")).tag(ChordMappingKind.fragment) }.labelsHidden()
                        }.textInputAutocapitalization(.never).autocorrectionDisabled()
                    }.onDelete { offsets in let indices = profile.mappings.indices.filter { search.isEmpty || profile.mappings[$0].keys.contains(search) || profile.mappings[$0].output.contains(search) }; for i in offsets.map({ indices[$0] }).sorted(by:>) { profile.mappings.remove(at:i) } }
                    Button(L("添加映射", "Add mapping")) { profile.mappings.append(.init(keys:"",output:"",kind:.syllable)); search = "" }
                }
                Button(L("导出 JSON", "Export JSON")) { do { _ = try profile.validated(); document = JSONDocument(try JSONEncoder().encode(profile)); exporting = true } catch { message = error.localizedDescription } }
                Button(L("另存为副本", "Save a copy")) { profile = profile.copy(); message = L("已创建副本，点击“保存并应用”完成。", "Copy created. Choose Save & apply to keep it.") }
                if !message.isEmpty { Text(message).foregroundStyle(.red) }
            }.navigationTitle(L("键位方案", "Chord profile"))
            .toolbar { ToolbarItem(placement:.cancellationAction) { Button(L("取消", "Cancel")) { dismiss() } }; ToolbarItem(placement:.confirmationAction) { Button(L("保存并应用", "Save & apply")) { do { profile = try profile.validated(); var next = model.value; next.profiles.removeAll { $0.id == profile.id }; next.profiles.append(profile); next.chord = profile; try ConfigurationStore().save(next); model.value = next; dismiss() } catch { message = error.localizedDescription } } } }
            .fileExporter(isPresented:$exporting,document:document,contentType:.json,defaultFilename:"rimes-chord") { _ in }
        }
    }
}
struct PrivacyView: View {
    @EnvironmentObject private var settings: SettingsModel
    /// Who receives the text is said in the same words as where the permission is given.
    private var aiNote: String {
        let zh = L("zh", "en") == "zh"
        let host = settings.value.builtInAI.flatMap { URL(string: $0.baseURL)?.host } ?? "xsime.com"
        return [ServiceText.aiRecipients(host: host, model: settings.value.serviceNote.shownModel, chinese: zh),
                ServiceText.aiNeverSent(chinese: zh),
                L("提交的文字和回答保存最长 6 个月，不带邮箱，你要求删除时能从账号找到；只有运营者能看，用来查找故障和改进回答。发送许可可以随时在“服务与账号”里收回，保存的对话也可以在那里删除。手表上的犀术AI 借用这部 iPhone 的登录，处理方式相同。回答由 AI 生成，可能有错。",
                  "The text and the answer are kept for up to six months, without your email address, and can be found from the account to delete them when you ask; only the operator can read them, to find faults and improve the answers. Under Service & account you can take the permission back at any time and delete kept conversations. XSIME AI on Apple Watch uses this iPhone's sign-in and works the same way. Answers are generated by AI and can be wrong.")]
            .joined(separator: zh ? "" : " ")
    }
    var body: some View {
        List {
            Section(L("本机输入", "On-device typing")) { Text(L("打字在设备上完成，不需要账号。学到的词和联想记录只留在这台设备上，不进系统备份，也不同步。没有广告，没有遥测，不记录输入正文。缓冲区的草稿不写入文件，键盘会话结束时清除。", "Typing runs on the device and needs no account. Learned words and associations stay on this device, are left out of backups and are not synced. No ads, no telemetry and no text logs. Buffer drafts are not written to files and are cleared when the keyboard session ends.")) }
            Section(L("本地剪贴板", "Local clipboard")) { Text(L("打开键盘设置或 Buffer 设置里的“本地剪贴板”。只有主动点收录才读取当前文字，需要完全访问；不会后台监听。最多 40 条、总共 128 KiB、单条 16 KiB，保存在键盘私有目录并排除备份，可逐条删除或清空。点条目只加入 Buffer，不自动上屏或联网；已保存的本地历史不需要完全访问。", "Open Local clipboard from the keyboard or Buffer settings. Only an explicit Collect tap reads current text and needs Full Access; there is no background monitoring. Up to 40 entries, 128 KiB total and 16 KiB each stay in the keyboard’s private storage, excluded from backup. Delete entries or clear the list. Tapping an entry only adds it to Buffer, without automatic insertion or networking. Saved local history works without Full Access.")) }
            Section(L("统计图片", "Stats images")) { Text(L("图片在本机生成，只含汇总统计，不含输入正文。保存时只申请相册添加权限，不读取你的照片；App 同时保留最新一张主动保存的卡片，不参与备份，可在卡片页面删除。相册中的副本请在照片 App 中删除。", "Images are generated on-device with aggregate statistics, without typed text. Saving requests add-only access and never reads your photos. The app keeps the latest explicitly saved card, excluded from backup and deletable on its page. Delete Photos copies in the Photos app.")) }
            Section(L("你自己的 AI 服务", "Your own AI service")) { Text(L("只把你主动提交的缓冲区文字发到你填写并同意的服务。API Key 保存在这台设备的钥匙串里。请求不跟随重定向。服务方怎样保存和使用，由它的政策决定。", "Only Buffer text you submit is sent, to the service you entered and agreed to. The API key stays in this device's Keychain. Requests never follow redirects. How the provider keeps and uses the text is up to its policy.")) }
            if ServiceFeature.isEnabled() {
                Section(L("犀术账号", "XSIME account")) { Text(L("账号可选，只有犀术AI、在自己的设备之间传文字和设置同步需要它。注册和登录在 xsime.com 完成，App 看不到密码；只有注销时需要在 App 里输入一次，不保存。服务器保存邮箱、加盐散列后的密码、注册和登录时间、你同意过的说明版本、会员身份、账号的操作记录，每台已登录设备的名称、类型、公钥、编号和最近在线时间，以及移除过的设备的编号。App 把登录令牌、邮箱和会员状态放在这台设备的钥匙串里。", "The account is optional. Only XSIME AI, sending text between your devices and settings sync need it. You register and sign in on xsime.com, where the app does not see your password; you type it in the app only to delete the account, and it is not stored. The server keeps your email address, a salted hash of the password, the times you registered and signed in, the versions of the notice you agreed to, your membership, a log of account actions, the name, type, public keys, number and last online time of each signed-in device, and the numbers of devices you removed. The app keeps the sign-in tokens, your email address and your membership in this device's Keychain.")) }
                Section(L("犀术AI", "XSIME AI")) { Text(aiNote) }
                Section(L("在自己的设备之间传文字", "Text between your devices")) { Text(L("文字在发出的设备上加密，只有收到的设备能解开。服务器只转交密文，读不到内容；它能看到账号、两台设备的编号、消息的大小和时间，以及 IP 地址。取走后就删除，没取走的最长留 7 天。收到的文字留在这台设备的信箱里等你处理，不会自动上屏，不进系统备份；退出登录后也还在，直到你删除。相机只用来扫描配对的二维码，画面不保存、不上传。", "Text is encrypted on the sending device and can be decrypted only on the receiving one. The server only passes the encrypted text on and cannot read it; it can see the account, the numbers of the two devices, the size and times of a message, and the IP address. It is deleted once fetched, and after seven days at the latest. Received text waits in this device's inbox and is never inserted on its own; it is left out of backups and stays after you sign out, until you delete it. The camera is used only to scan the pairing code; pictures are neither saved nor sent.")) }
                Section(L("设置同步", "Settings sync")) { Text(L("默认关闭，在每台设备上分别打开。只同步五笔的输入习惯、翻译语言这类设置，不同步输入的文字、学到的词、剪贴板和 Key。设置在设备上加密，服务器只存密文，能看到大小、类别名、修改时间和是哪台设备改的。会员结束后保留 90 天再删除。", "Off until you turn it on, on each device. Only settings such as Wubi habits and translation languages are synced, never typed text, learned words, the clipboard or keys. They are encrypted on the device; the server stores only the encrypted form and can see its size, category name, time of change and which device changed it. It is kept for 90 days after a membership ends, then deleted.")) }
            }
            Section(L("语音与手写", "Voice & handwriting")) { Text(L("语音输入需要主动开始。设备支持时在本机识别，否则音频发给 Apple 识别；不保存录音文件。手写在设备上识别。", "Voice input starts only when you ask for it. Speech is recognized on the device when supported; otherwise the audio is sent to Apple. No recording is saved as a file. Handwriting is recognized on the device.")) }
            Section(L("Apple 本地翻译", "Apple on-device translation")) { Text(L("翻译在设备上使用已下载的 Apple 语言模型。下载语言包可能需要联网；翻译不可用时不会自动改用 AI 服务。", "Translation uses downloaded Apple language models on your device. Preparing languages may need a network connection. Unavailable translations never fall back to an AI service automatically.")) }
            if ServiceFeature.isEnabled() {
                Section(L("退出与注销", "Signing out and deleting")) { Text(L("退出登录结束这台设备上的登录，它也不再是你的设备：配对解除，设置同步关闭，还没取走的文字会丢失。注销账号会删除账号、会员、保存的对话、设备列表、还没取走的文字和同步的设置，只留下不含邮箱的操作记录和用量计数，它们到期也会删除，期限写在隐私政策里。除了等待取走的文字，删除的数据在加密备份里最多再留 8 周。要查看、导出或更正数据，写信到 pm@scholay.com。", "Signing out ends the sign-in on this device. It is then no longer one of your devices: its pairing ends, settings sync is turned off, and text still waiting is lost. Deleting the account removes the account, the membership, kept conversations, the device list, text still waiting and synced settings. A log of account actions and usage counts, without your email address, remain until their period ends; the privacy policy says how long that is. Except for text that was waiting, deleted data can stay in encrypted backups for up to eight weeks. To see, export or correct your data, write to pm@scholay.com.")) }
            }
            Section {
                Link(L("隐私政策", "Privacy policy"), destination: URL(string: "https://scholay.github.io/rimes/ios/privacy/")!)
                if ServiceFeature.isEnabled() {
                    Link(L("xsime.com 的隐私说明", "Privacy notice of xsime.com"), destination: URL(string: "https://xsime.com/privacy/")!)
                }
                Link(L("使用帮助与联系", "Help & contact"), destination: URL(string: "https://scholay.github.io/rimes/ios/support/")!)
            }
            Section(L("第三方声明", "Third-party notices")) { Text(Bundle.main.url(forResource:"THIRD_PARTY",withExtension:"txt").flatMap { try? String(contentsOf:$0,encoding:.utf8) } ?? L("许可文件缺失", "License file missing")).font(.caption).textSelection(.enabled) }
        }.navigationTitle(L("隐私与许可", "Privacy & licenses"))
    }
}

/// App Store is the only installer for the production iOS application.
private struct StoreUpdateView: View {
    @Environment(\.openURL) private var openURL
    @State private var checking = false
    @State private var available: String?
    @State private var message = ""
    private var current: String { Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0.0.0" }
    private var testFlight: Bool { ServiceFeature.isTestFlight() }
    var body: some View {
        Form {
            Section {
                LabeledContent(L("当前版本", "Current version"), value: current)
                if !message.isEmpty { Text(message).foregroundStyle(.secondary).accessibilityIdentifier("update.status") }
                if checking { ProgressView() }
                Button(L("检查更新", "Check for updates")) { Task { await check() } }.disabled(checking)
                    .accessibilityIdentifier("update.check")
                if let available {
                    Button(L("前往 App Store 更新至 \(available)", "Update to \(available) in App Store")) {
                        UserDefaults.standard.set(available, forKey: "storeUpdateTarget")
                        openURL(URL(string: "https://apps.apple.com/app/id6814620242")!) { accepted in
                            message = accepted ? L("请在 App Store 完成下载与安装，然后重新打开应用。", "Download and install in App Store, then reopen the app.") : L("无法打开 App Store，请重试。", "Could not open App Store. Try again.")
                        }
                    }.accessibilityIdentifier("update.install")
                } else {
                    Link(L("在 App Store 查看", "View in App Store"), destination: URL(string: "https://apps.apple.com/app/id6814620242")!)
                }
                if testFlight {
                    Button(L("打开 TestFlight", "Open TestFlight")) { openURL(URL(string: "https://testflight.apple.com/join/Kdj9RB4q")!) }
                    Text(L("这是测试渠道，测试版本更新由 TestFlight 管理。", "TestFlight manages updates for this testing channel."))
                }
            } footer: {
                Text(L("iOS 更新由 Apple 商店下载和安装，保留现有设置、方案及学习记录。", "Apple downloads and installs iOS updates, preserving settings, schemes and learned words."))
            }
        }.navigationTitle(L("应用更新", "Software update"))
            .onAppear {
                if let target = UserDefaults.standard.string(forKey: "storeUpdateTarget"),
                   current.compare(target, options: .numeric) != .orderedAscending {
                    message = L("更新完成，当前版本 \(current)", "Update complete. Version \(current)")
                    UserDefaults.standard.removeObject(forKey: "storeUpdateTarget")
                }
            }
    }
    @MainActor private func check() async {
        checking = true; available = nil
        defer { checking = false }
        do {
            // The Apple-account storefront can differ from the device's region.
            // Fetch it for each check; never cache it or silently query another country.
            guard let storefront = await Storefront.current,
                  let country = StorefrontRegion.lookupCountry(for: storefront.countryCode) else {
                message = L("无法确定当前 App Store 地区，请直接在 App Store 查看更新。", "The App Store region is unavailable. Check for updates in App Store.")
                return
            }
            var url = URLComponents(string: "https://itunes.apple.com/lookup")!
            url.queryItems = [URLQueryItem(name: "id", value: "6814620242"),
                             URLQueryItem(name: "country", value: country)]
            var request = URLRequest(url: url.url!, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 25)
            request.setValue("application/json", forHTTPHeaderField: "Accept")
            let (data, response) = try await URLSession.shared.data(for: request)
            guard let http = response as? HTTPURLResponse, http.statusCode == 200, data.count <= 1024 * 1024 else { throw URLError(.badServerResponse) }
            struct Lookup: Decodable {
                struct App: Decodable { let trackId: Int; let bundleId: String; let version: String; let minimumOsVersion: String }
                let results: [App]
            }
            let result = try JSONDecoder().decode(Lookup.self, from: data)
            guard let app = result.results.first(where: { $0.trackId == 6814620242 && $0.bundleId == "org.scholay.rimes.ios" }) else {
                message = L("当前地区暂未查到商店版本，请在 App Store 查看。", "No listing was found for this region. Check App Store.")
                return
            }
            guard app.version.range(of: #"^\d+\.\d+\.\d+$"#, options: .regularExpression) != nil else { throw URLError(.cannotParseResponse) }
            guard UIDevice.current.systemVersion.compare(app.minimumOsVersion, options: .numeric) != .orderedAscending else {
                message = L("新版本需要 iOS \(app.minimumOsVersion) 或更新系统。", "The update requires iOS \(app.minimumOsVersion) or later."); return
            }
            if app.version.compare(current, options: .numeric) == .orderedDescending {
                available = app.version
                message = L("发现商店新版本 \(app.version)", "App Store version \(app.version) is available")
            } else {
                message = L("当前已是最新商店版本（商店 \(app.version)）。", "Up to date with App Store (\(app.version)).")
            }
        } catch {
            message = L("检查失败，可重试：", "Check failed. Try again: ") + error.localizedDescription
        }
    }
}
