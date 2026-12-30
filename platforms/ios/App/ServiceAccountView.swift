import AuthenticationServices
import RimesCore
import SwiftUI
import UIKit

extension ServiceAccountModel {
    /// The app and the keyboard share the session through the shared keychain group.
    static func makeForApp() -> ServiceAccountModel {
        let account = ServiceAccount.sharedOnDevice(backgroundTime: .app)
        return ServiceAccountModel(account: account, deviceName: UIDevice.current.name)
    }
}

/// Optional sign-in to the official service. Typing never depends on it.
struct ServiceAccountView: View {
    @EnvironmentObject private var model: ServiceAccountModel
    @EnvironmentObject private var settings: SettingsModel
    @Environment(\.openURL) private var openURL
    @Environment(\.scenePhase) private var phase
    @State private var confirmingSignOut = false
    @State private var deleting = false
    @State private var confirmingForget = false
    /// What the switch to help improve 犀术AI was just set to, until the service has answered.
    @State private var wanted: Bool?
    @State private var outcome: Outcome?
    @State private var changingServer = false
    /// What is in the field for the server's address.
    @State private var typedServer = ""
    @State private var browser = ServiceSignInBrowser {
        UIApplication.shared.connectedScenes.compactMap { ($0 as? UIWindowScene)?.keyWindow }.first ?? ASPresentationAnchor()
    }

    private var zh: Bool { Locale.preferredLanguages.first?.hasPrefix("zh") == true }
    private var host: String { URL(string: model.credentials?.address ?? model.address)?.host ?? model.address }

    /// How something went that the page does not show by itself.
    private struct Outcome { var title: String, text: String }

    private func forget() {
        Task {
            if await model.forgetConversations() {
                let done = ServiceText.conversationsDeleted(chinese: zh)
                outcome = Outcome(title: done.title, text: done.text)
            } else { tell(L("没有删除", "Not deleted")) }
        }
    }

    private func improve(_ agree: Bool) {
        wanted = agree
        Task {
            if await !model.setImprovement(agree) { tell(agree ? L("没有打开", "Not turned on") : L("没有关掉", "Not turned off")) }
            wanted = nil
        }
    }

    /// Why something did not happen, said on its own: the page shows errors at its top, which may be out of sight.
    private func tell(_ title: String) {
        guard model.phase == .signedIn, let error = model.error else { return }
        outcome = Outcome(title: title, text: ServiceText.message(for: error, chinese: zh))
        model.clearError()
    }

    /// The service in use: the official one, or a server of the user's own. Changing it signs out first.
    private var server: some View {
        Section(L("服务器", "Server")) {
            Button {
                typedServer = model.isOfficial ? "" : model.credentials?.address ?? model.address
                changingServer = true
            } label: {
                LabeledContent(ServiceText.serverTitle(chinese: zh), value: ServiceText.serverValue(model.shownAddress, chinese: zh))
            }
            .tint(.primary)
            .accessibilityIdentifier("service.server")
        }
    }

    private func changeServer() {
        Task {
            guard await !model.useServer(typedServer), let error = model.error else { return }
            // Said where it was asked: the address in the field was not taken, and nothing changed.
            outcome = Outcome(title: L("没有更改", "Not changed"), text: ServiceText.message(for: error, chinese: zh))
            model.clearError()
        }
    }

    private func updateSettings(_ change: (inout AppConfiguration) -> Void) {
        var next = settings.value
        change(&next)
        settings.value = next
        settings.save()
    }

    var body: some View {
        Form {
            // First, because the signed-in page is longer than the screen.
            if let error = model.error {
                Section {
                    Text(ServiceText.message(for: error, chinese: zh)).foregroundStyle(.red)
                        .accessibilityIdentifier("service.error")
                }
            }
            switch model.phase {
            case .signedOut, .signingIn: signedOut
            case .signedIn: signedIn
            }
        }
        .navigationTitle(L("服务与账号", "Service & account"))
        .disabled(model.busy)
        .task { await model.load() }
        // "Try again" needs a way to, on a page that is already open.
        .refreshable { if model.phase == .signedIn { await model.refresh() } }
        // The keyboard and the watch use requests too, so the numbers are asked for again on coming
        // back. Not under the delete sheet, which asks for itself.
        .onChange(of: phase) { _, now in if now == .active, model.phase == .signedIn, !deleting { Task { await model.refresh() } } }
        // On the page and not on a row: a row that is out of sight presents nothing.
        .alert(ServiceText.deleteConversationsQuestion(chinese: zh).title, isPresented: $confirmingForget) {
            Button(L("删除", "Delete"), role: .destructive) { forget() }
            Button(L("取消", "Cancel"), role: .cancel) { }
        } message: { Text(ServiceText.deleteConversationsQuestion(chinese: zh).text) }
        .alert(outcome?.title ?? "", isPresented: Binding(get: { outcome != nil }, set: { if !$0 { outcome = nil } }), presenting: outcome) { _ in
            Button(L("好", "OK"), role: .cancel) { }
        } message: { Text($0.text) }
        .alert(ServiceText.serverTitle(chinese: zh), isPresented: $changingServer) {
            TextField(ServiceText.serverPlaceholder(), text: $typedServer)
                .keyboardType(.URL).textInputAutocapitalization(.never).autocorrectionDisabled()
                .accessibilityIdentifier("service.server.field")
            Button(ServiceText.serverSave(chinese: zh)) { changeServer() }
            Button(L("取消", "Cancel"), role: .cancel) { }
        } message: {
            Text(ServiceText.serverNote(chinese: zh) + (model.phase == .signedIn ? "\n\n" + ServiceText.serverChangeWarning(chinese: zh) : ""))
        }
        .sheet(isPresented: $deleting) { ServiceAccountDeleteView(model: model, isPresented: $deleting) }
        .alert(L("退出登录？", "Sign out?"), isPresented: $confirmingSignOut) {
            Button(L("退出登录", "Sign out"), role: .destructive) { Task { await model.signOut() } }
            Button(L("取消", "Cancel"), role: .cancel) { }
        } message: {
            Text(L("退出后会解除配对，还没收到的文字会丢失。词库和设置不受影响。",
                   "This unpairs the iPhone, and text not yet received is lost. Dictionaries and settings stay."))
        }
    }

    @ViewBuilder private var signedOut: some View {
        if model.accountDeleted {
            Section {
                Text(L("账号已注销。本机数据没有变化。", "The account was deleted. Data on this device is unchanged."))
                    .foregroundStyle(.secondary)
                    .accessibilityIdentifier("service.deleted")
            }
        }
        Section {
            VStack(alignment: .leading, spacing: 16) {
                if model.isOfficial {
                    BesideIcon(symbol: "sparkles") {
                        VStack(alignment: .leading, spacing: 2) {
                            Text(L("犀术AI", "XSIME AI")).font(.headline)
                            Text(L("登录后，键盘里直接能用，不用填 API Key。", "Once signed in, it works in the keyboard. No API key needed.")).font(.subheadline).foregroundStyle(.secondary)
                        }
                    }
                } else {
                    // A server of the user's own has neither 犀术AI nor members.
                    BesideIcon(symbol: "server.rack") {
                        VStack(alignment: .leading, spacing: 2) {
                            Text(ServiceText.serverValue(model.shownAddress, chinese: zh)).font(.headline)
                            Text(ServiceText.ownServerPitch(chinese: zh)).font(.subheadline).foregroundStyle(.secondary)
                        }
                    }.accessibilityIdentifier("service.ownServer")
                }
                Button {
                    Task { await model.signIn { page, scheme in try await browser.open(page, scheme: scheme) } }
                } label: {
                    Text(model.phase == .signingIn ? L("正在等待登录…", "Waiting for sign-in…") : L("登录或注册", "Sign in or register")).frame(maxWidth: .infinity)
                }
                .buttonStyle(.borderedProminent).controlSize(.large)
                .accessibilityIdentifier("service.signIn")
            }.padding(.vertical, 8)
        } footer: { Text(ServiceText.signedOutNote(chinese: zh, address: model.shownAddress)) }
        server
    }

    @ViewBuilder private var signedIn: some View {
        Section {
            let passwordless = model.credentials?.hasPassword == false
            let name = model.credentials?.displayName ?? ""
            HStack(spacing: 14) {
                Image(systemName: "person.crop.circle.fill").font(.system(size: 44)).foregroundStyle(.tint).accessibilityHidden(true)
                VStack(alignment: .leading, spacing: 3) {
                    Text(name.isEmpty ? L("已登录", "Signed in") : name).font(.headline).lineLimit(2).truncationMode(.middle)
                    Text(L("\(host) 的账号", "Account of \(host)")).font(.footnote).foregroundStyle(.secondary)
                }
            }.padding(.vertical, 6).accessibilityElement(children: .combine).accessibilityIdentifier("service.account")
            // Shown to members only. An ordinary account sees no row and nothing to buy:
            // a membership is granted by the service's owner, never started from the app.
            if let membership = model.membership {
                LabeledContent { Text(ServiceText.membershipValidity(membership, chinese: zh)) } label: { MemberBadge() }
                    .accessibilityElement(children: .combine)
                    .accessibilityIdentifier("service.membership")
            }
            if let page = model.accountPage {
                Button(passwordless ? L("在浏览器里管理账号（添加邮箱和密码）", "Manage the account in a browser (add an email and password)")
                                    : L("在浏览器里管理账号（改密码）", "Manage the account in a browser (password)")) { openURL(page) }
                    .accessibilityIdentifier("service.manage")
            }
        } footer: {
            if model.ai != nil, let benefit = ServiceText.membershipAIBenefit(model.membership, chinese: zh) {
                Text(benefit).accessibilityIdentifier("service.membership.benefit")
            }
        }
        let hasAI = model.ai != nil && settings.value.providers.contains { $0.id == BuiltInAI.providerID }
        if hasAI {
            Section {
                if let allowance = model.aiAllowance { AllowanceRows(allowance: allowance, zh: zh) }
            } header: { Text(L("犀术AI", "XSIME AI")) } footer: {
                if let note = model.aiAllowance.flatMap({ ServiceText.allowanceNote($0, chinese: zh) }) { Text(note) }
            }
            Section(L("犀术AI 使用的模型", "The model behind XSIME AI")) {
                let notice = settings.value.serviceNote.shownModel
                LabeledContent(L("模型名称", "Model"), value: notice.name).accessibilityIdentifier("service.ai.model")
                if !notice.filing.isEmpty { LabeledContent(L("备案号", "Filing no."), value: notice.filing).accessibilityIdentifier("service.ai.filing") }
            }
            Section {
                Toggle(L("用作键盘的 AI 服务", "Use as the keyboard's AI service"), isOn: Binding(
                    get: { settings.value.selectedProvider == BuiltInAI.providerID },
                    set: { on in
                        updateSettings { value in
                            value.selectedProvider = on ? BuiltInAI.providerID : value.providers.first { $0.id != BuiltInAI.providerID }?.id
                        }
                    }))
                    .accessibilityIdentifier("service.ai.use")
            }
        } else if model.aiAllowance?.limit == 0 {
            Section(L("犀术AI", "XSIME AI")) {
                Text(ServiceText.noAllowance(member: model.membership != nil, chinese: zh)).foregroundStyle(.secondary)
                    .accessibilityIdentifier("service.ai.none")
            }
        }
        if let improvement = model.improvement {
            Section {
                Toggle(ServiceText.improveName(chinese: zh), isOn: Binding(get: { wanted ?? improvement }, set: { improve($0) }))
                    .accessibilityIdentifier("service.ai.improve")
            } footer: { Text(ServiceText.improveNote(chinese: zh)) }
        }
        // What was kept while there were requests is still there to delete.
        if hasAI || model.aiAllowance?.limit == 0 { ConversationsSection(privacyPage: model.privacyPage) { confirmingForget = true } }
        server
        Section {
            Button(L("退出登录", "Sign out"), role: .destructive) { confirmingSignOut = true }
                .accessibilityIdentifier("service.signOut")
        }
        Section {
            Button(L("注销账号…", "Delete account…"), role: .destructive) { deleting = true }
                .accessibilityIdentifier("service.delete")
        } footer: {
            Text(L("永久删除这个账号。", "Deletes this account for good."))
        }
    }
}

/// The requests left at 犀术AI, one row for each period they are counted over. A request has to
/// fit in every one of them, so the row that has run out is the one that stands out.
private struct AllowanceRows: View {
    let allowance: ServiceAIAllowance
    let zh: Bool

    var body: some View {
        if allowance.windows.isEmpty {
            // Counted over periods this version has no name for.
            row(L("次数", "Requests"), limit: allowance.limit, remaining: allowance.remaining, reset: nil)
        } else {
            ForEach(allowance.windows, id: \.period) { window in
                row(ServiceText.allowanceTitle(window.period, chinese: zh), limit: window.limit, remaining: window.remaining,
                    reset: ServiceText.allowanceReset(window, chinese: zh))
                    .accessibilityIdentifier("service.ai.allowance.\(window.period.rawValue)")
            }
        }
    }

    private func row(_ title: String, limit: Int, remaining: Int, reset: String?) -> some View {
        VStack(alignment: .leading, spacing: 8) {
            ViewThatFits(in: .horizontal) {
                HStack(alignment: .firstTextBaseline, spacing: 12) {
                    Text(title); Spacer(minLength: 0); count(limit, remaining)
                }
                VStack(alignment: .leading, spacing: 2) { Text(title); count(limit, remaining) }
            }
            ProgressView(value: Double(min(max(remaining, 0), max(limit, 1))), total: Double(max(limit, 1)))
                .tint(remaining > 0 ? .teal : .orange)
            if let reset { Text(reset).font(.footnote).foregroundStyle(remaining > 0 ? AnyShapeStyle(.secondary) : AnyShapeStyle(.orange)) }
        }.padding(.vertical, 4).accessibilityElement(children: .combine)
    }

    private func count(_ limit: Int, _ remaining: Int) -> some View {
        Text(ServiceText.allowanceCount(limit: limit, remaining: remaining, chinese: zh)).foregroundStyle(.secondary).monospacedDigit()
    }
}

/// What can be done about conversations with 犀术AI: read what is kept of them, delete them, and report an answer.
private struct ConversationsSection: View {
    let privacyPage: URL?
    let forget: () -> Void
    @Environment(\.openURL) private var openURL
    @State private var note: String?
    private static let address = "pm@scholay.com"
    private var zh: Bool { Locale.preferredLanguages.first?.hasPrefix("zh") == true }

    var body: some View {
        Section {
            if let privacyPage {
                Button(L("《隐私说明》", "Privacy notice")) { openURL(privacyPage) }
                    .accessibilityIdentifier("service.ai.notice")
            }
            Button(L("举报犀术AI 的回答", "Report an XSIME AI answer")) { report() }
                .accessibilityIdentifier("service.ai.report")
            Button(ServiceText.deleteConversations(chinese: zh), role: .destructive, action: forget)
                .accessibilityIdentifier("service.ai.forget")
        } footer: {
            if let note { Text(note).foregroundStyle(Color.secondary).textSelection(.enabled).accessibilityIdentifier("service.ai.answers.note") }
        }
    }

    /// Opens an empty message: what was asked and answered is left for the user to add.
    private func report() {
        var mail = URLComponents()
        mail.scheme = "mailto"; mail.path = Self.address
        mail.queryItems = [URLQueryItem(name: "subject", value: L("举报犀术AI 的回答", "Report an XSIME AI answer"))]
        guard let url = mail.url else { return }
        openURL(url) { opened in
            if !opened { note = L("没有可用的邮件 App。请把问题和回答写信发到 \(Self.address)。", "There is no mail app to open. Please write to \(Self.address) with the question and the answer.") }
        }
    }
}

/// Asks for the password once more, after saying what deleting the account does.
private struct ServiceAccountDeleteView: View {
    @ObservedObject var model: ServiceAccountModel
    @Binding var isPresented: Bool
    @State private var password = ""
    @State private var stillThere = false
    @Environment(\.openURL) private var openURL

    private var zh: Bool { Locale.preferredLanguages.first?.hasPrefix("zh") == true }
    private var passwordless: Bool { model.credentials?.hasPassword == false }

    /// An account without a password is deleted on the service's page; these rows send the
    /// user there and then check that the account is gone.
    @ViewBuilder private var onSite: some View {
        Section {
            LabeledContent(L("账号", "Account"), value: model.credentials?.displayName ?? "")
            Text(ServiceText.deleteConsequences(chinese: zh))
        }
        Section {
            if let page = model.accountPage {
                Button(L("打开账号页", "Open the account page")) { openURL(page) }
                    .accessibilityIdentifier("service.delete.openPage")
            }
            Button(L("我已注销", "I have deleted it"), role: .destructive) {
                Task {
                    stillThere = false
                    if await model.confirmDeletedOnSite() { isPresented = false } else { stillThere = model.error == nil }
                }
            }
            .accessibilityIdentifier("service.delete.confirmOnSite")
        } footer: {
            if let error = model.error {
                Text(ServiceText.message(for: error, chinese: zh)).foregroundStyle(.red)
            } else if stillThere {
                Text(ServiceText.stillThere(chinese: zh)).foregroundStyle(.red)
            } else {
                Text(ServiceText.deleteOnSiteSteps(chinese: zh))
            }
        }
    }

    var body: some View {
        NavigationStack {
            Form {
                if passwordless { onSite } else {
                Section {
                    LabeledContent(L("账号", "Account"), value: model.credentials?.email ?? "")
                    Text(ServiceText.deleteConsequences(chinese: zh))
                }
                Section {
                    SecureField(L("密码", "Password"), text: $password)
                        .textContentType(.password)
                        // The keyboard's Done key only closes it. Deleting takes the button below.
                        .submitLabel(.done)
                        .accessibilityIdentifier("service.delete.password")
                } footer: {
                    if let error = model.error {
                        Text(ServiceText.message(for: error, chinese: zh)).foregroundStyle(.red)
                            .accessibilityIdentifier("service.delete.error")
                    }
                }
                Section {
                    Button(L("永久注销", "Delete for good"), role: .destructive, action: confirm)
                        .disabled(password.isEmpty || model.busy)
                        .accessibilityIdentifier("service.delete.confirm")
                }
                }
            }
            .navigationTitle(L("注销账号", "Delete account"))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button(L("取消", "Cancel")) { isPresented = false }
                }
            }
            .disabled(model.busy)
        }
        .interactiveDismissDisabled(model.busy)
        .onAppear { model.clearError() }
        // The sign-in ended while this was open: there is no account left here to delete.
        .onChange(of: model.phase) { _, now in if now == .signedOut { isPresented = false } }
        // What went wrong here means nothing on the account page, unless it ended the sign-in.
        .onDisappear { password = ""; if model.phase == .signedIn { model.clearError() } }
    }

    private func confirm() {
        guard !password.isEmpty else { return }
        let typed = password
        Task {
            if await model.deleteAccount(password: typed) { isPresented = false }
            password = ""
        }
    }
}
