import AuthenticationServices
import RimesCore
import SwiftUI
import UIKit

extension ServiceAccountModel {
    /// The app and the keyboard share the session through the shared keychain group.
    static func makeForApp() -> ServiceAccountModel {
        let account = ServiceAccount.sharedOnDevice()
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
    /// The user has just signed in here: what 犀术AI does with text is asked as soon as it is there.
    @State private var justSignedIn = false
    @State private var askingConsent = false
    @State private var browser = ServiceSignInBrowser {
        UIApplication.shared.connectedScenes.compactMap { ($0 as? UIWindowScene)?.keyWindow }.first ?? ASPresentationAnchor()
    }

    private var zh: Bool { Locale.preferredLanguages.first?.hasPrefix("zh") == true }
    private var host: String { URL(string: model.credentials?.address ?? model.address)?.host ?? model.address }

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
        // The keyboard and the watch use requests too, so the numbers are asked for again on coming
        // back. Not under the delete sheet, which asks for itself.
        .onChange(of: phase) { _, now in if now == .active, model.phase == .signedIn, !deleting { Task { await model.refresh() } } }
        // The entry appears once the account link has saved it, a moment after the service answered.
        .onChange(of: settings.value.needsBuiltInAIConsent) { _, needed in
            if needed, justSignedIn { justSignedIn = false; askingConsent = true }
        }
        .sheet(isPresented: $askingConsent) { BuiltInAIConsentView().environmentObject(settings) }
        .sheet(isPresented: $deleting) { ServiceAccountDeleteView(model: model, host: host, isPresented: $deleting) }
        .alert(L("退出登录？", "Sign out?"), isPresented: $confirmingSignOut) {
            Button(L("退出登录", "Sign out"), role: .destructive) { Task { await model.signOut() } }
            Button(L("取消", "Cancel"), role: .cancel) { }
        } message: {
            Text(L("本机数据不受影响。", "Data on this device is not affected."))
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
                Label {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(L("犀术AI", "XSIME AI")).font(.headline)
                        Text(L("登录后，键盘和手表里直接能用，不用填 API Key。", "Once signed in, it works in the keyboard and on the watch. No API key needed.")).font(.subheadline).foregroundStyle(.secondary)
                    }
                } icon: { Image(systemName: "sparkles").foregroundStyle(.tint) }
                Button {
                    justSignedIn = true
                    Task {
                        await model.signIn { page, scheme in try await browser.open(page, scheme: scheme) }
                        // Closed, refused, or no AI to ask about.
                        if model.ai == nil { justSignedIn = false }
                    }
                } label: {
                    Text(model.phase == .signingIn ? L("正在等待登录…", "Waiting for sign-in…") : L("登录或注册", "Sign in or register")).frame(maxWidth: .infinity)
                }
                .buttonStyle(.borderedProminent).controlSize(.large)
                .accessibilityIdentifier("service.signIn")
            }.padding(.vertical, 8)
        } footer: {
            Text(L("账号是可选的，不登录不影响输入。登录和注册在 \(host) 的页面上进行，本应用看不到你的密码。登录时，这台设备的名称会发给该服务；不会上传输入内容、词库或设置。",
                   "An account is optional; typing works without one. You sign in or register on a page of \(host); this app never sees your password. Signing in sends this device's name to that service. Typed text, dictionaries and settings are not uploaded."))
        }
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
        if model.ai != nil, settings.value.builtInAI != nil {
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
                        if on { askingConsent = settings.value.needsBuiltInAIConsent }
                    }))
                    .accessibilityIdentifier("service.ai.use")
                Toggle(L("允许把主动提交的文字发给犀术AI", "Allow text you submit to be sent to XSIME AI"), isOn: Binding(
                    get: { settings.value.allowsBuiltInAI },
                    // Given on the sheet that says what it means, and taken back at once.
                    set: { on in if on { askingConsent = true } else { updateSettings { $0.allowsBuiltInAI = false } } }))
                    .accessibilityIdentifier("service.ai.consent")
            } footer: {
                Text([ServiceText.aiRecipients(host: host, model: settings.value.serviceNote.shownModel, chinese: zh),
                      ServiceText.aiKept(chinese: zh), ServiceText.aiNeverSent(chinese: zh)].joined(separator: zh ? "" : " "))
            }
            AIAnswersSection(model: model, zh: zh)
        } else if model.aiAllowance?.limit == 0 {
            Section(L("犀术AI", "XSIME AI")) {
                Text(ServiceText.noAllowance(member: model.membership != nil, chinese: zh)).foregroundStyle(.secondary)
                    .accessibilityIdentifier("service.ai.none")
            }
            // What was kept while there were requests is still there to delete.
            AIAnswersSection(model: model, zh: zh)
        }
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

/// What can be done about 犀术AI's answers: delete the kept ones, and report one.
private struct AIAnswersSection: View {
    @ObservedObject var model: ServiceAccountModel
    let zh: Bool
    @Environment(\.openURL) private var openURL
    @State private var confirming = false
    @State private var note: (text: String, failed: Bool)?
    private static let address = "pm@scholay.com"

    var body: some View {
        Section {
            Button(L("删除已保存的对话", "Delete kept conversations"), role: .destructive) { confirming = true }
                .accessibilityIdentifier("service.ai.forget")
                .alert(L("删除已保存的对话？", "Delete kept conversations?"), isPresented: $confirming) {
                    Button(L("删除", "Delete"), role: .destructive) { forget() }
                    Button(L("取消", "Cancel"), role: .cancel) { }
                } message: {
                    Text(L("会删除你和犀术AI 的全部对话记录，不能恢复。加密备份里最多再留 8 周。以后再提问，新的对话还会保存。",
                           "This deletes all your conversations with XSIME AI and cannot be undone. They can remain in encrypted backups for up to eight weeks. New questions are kept again."))
                }
            Button(L("举报犀术AI 的回答", "Report an XSIME AI answer")) { report() }
                .accessibilityIdentifier("service.ai.report")
        } footer: {
            if let note {
                Text(note.text).foregroundStyle(note.failed ? Color.red : Color.secondary).textSelection(.enabled)
                    .accessibilityIdentifier("service.ai.answers.note")
            }
        }
    }

    private func forget() {
        note = nil
        Task {
            if await model.forgetConversations() {
                note = (L("已删除。", "Deleted."), false)
            } else if model.phase == .signedIn, let error = model.error {
                // Said here, next to the button; the page shows errors at its top.
                note = (ServiceText.message(for: error, chinese: zh), true)
                model.clearError()
            }
        }
    }

    /// Opens an empty message: what was asked and answered is left for the user to add.
    private func report() {
        var mail = URLComponents()
        mail.scheme = "mailto"; mail.path = Self.address
        mail.queryItems = [URLQueryItem(name: "subject", value: L("举报犀术AI 的回答", "Report an XSIME AI answer"))]
        guard let url = mail.url else { return }
        openURL(url) { opened in
            if !opened { note = (L("没有可用的邮件 App。请把问题和回答写信发到 \(Self.address)。", "There is no mail app to open. Please write to \(Self.address) with the question and the answer."), false) }
        }
    }
}

/// Asks for the password once more, after saying what deleting the account does.
private struct ServiceAccountDeleteView: View {
    @ObservedObject var model: ServiceAccountModel
    let host: String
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
            Text(ServiceText.deleteOnSiteConsequences(account: model.credentials?.displayName ?? "", host: host, chinese: zh))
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
            }
        }
    }

    var body: some View {
        NavigationStack {
            Form {
                if passwordless { onSite } else {
                Section {
                    Text(ServiceText.deleteConsequences(email: model.credentials?.email ?? "", host: host, chinese: zh))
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
