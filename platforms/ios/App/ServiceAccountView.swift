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
    @StateObject private var model = ServiceAccountModel.makeForApp()
    @EnvironmentObject private var settings: SettingsModel
    @Environment(\.openURL) private var openURL
    @State private var confirmingSignOut = false
    @State private var deleting = false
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

    /// Keeps the built-in AI entry in the provider list in line with the signed-in service.
    private func syncBuiltInAI() {
        guard model.aiChecked else { return } // unknown while offline: leave the list alone
        var next = settings.value
        if BuiltInAI.sync(offer: model.ai, name: L("犀术AI", "XSIME AI"), providers: &next.providers,
                          selected: &next.selectedProvider, consents: &next.consents) {
            settings.value = next
            settings.save()
        }
    }

    var body: some View {
        Form {
            switch model.phase {
            case .signedOut, .signingIn: signedOut
            case .signedIn: signedIn
            }
            if let error = model.error {
                Section {
                    Text(ServiceText.message(for: error, chinese: zh)).foregroundStyle(.red)
                        .accessibilityIdentifier("service.error")
                }
            }
        }
        .navigationTitle(L("服务与账号", "Service & account"))
        .disabled(model.busy)
        .task { await model.load() }
        .onChange(of: model.aiChecked) { _, _ in syncBuiltInAI() }
        .onChange(of: model.ai) { _, _ in syncBuiltInAI() }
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
            Button(model.phase == .signingIn ? L("正在等待登录…", "Waiting for sign-in…") : L("登录或注册…", "Sign in or register…")) {
                Task { await model.signIn { page, scheme in try await browser.open(page, scheme: scheme) } }
            }
            .accessibilityIdentifier("service.signIn")
        } header: {
            Text(L("账号", "Account"))
        } footer: {
            Text(L("账号是可选的，不登录不影响输入。登录和注册在 \(host) 的页面上进行，本应用看不到你的密码。登录时，这台设备的名称会发给该服务；不会上传输入内容、词库或设置。",
                   "An account is optional; typing works without one. You sign in or register on a page of \(host); this app never sees your password. Signing in sends this device's name to that service. Typed text, dictionaries and settings are not uploaded."))
        }
    }

    @ViewBuilder private var signedIn: some View {
        Section {
            let passwordless = model.credentials?.hasPassword == false
            LabeledContent(passwordless ? L("账号", "Account") : L("邮箱", "Email"), value: model.credentials?.displayName ?? "")
            LabeledContent(L("服务", "Service"), value: host)
            // Shown to members only. An ordinary account sees no row and nothing to buy:
            // a membership is granted by the service's owner, never started from the app.
            if let membership = model.membership {
                LabeledContent(L("会员", "Membership"), value: ServiceText.membershipValidity(membership, chinese: zh))
                    .accessibilityIdentifier("service.membership")
            }
            if let page = model.accountPage {
                Button(passwordless ? L("在浏览器里管理账号（添加邮箱和密码）", "Manage the account in a browser (add an email and password)")
                                    : L("在浏览器里管理账号（改密码）", "Manage the account in a browser (password)")) { openURL(page) }
                    .accessibilityIdentifier("service.manage")
            }
        } header: {
            Text(L("账号", "Account"))
        } footer: {
            if model.ai != nil, let benefit = ServiceText.membershipAIBenefit(model.membership, chinese: zh) {
                Text(benefit).accessibilityIdentifier("service.membership.benefit")
            }
        }
        if model.ai != nil, let provider = settings.value.providers.first(where: { $0.id == BuiltInAI.providerID }) {
            Section {
                if let allowance = model.aiAllowance { LabeledContent(L("今天的次数", "Today"), value: L("还剩 \(allowance.remaining) 次，共 \(allowance.limit) 次", "\(allowance.remaining) of \(allowance.limit) left")) }
                Toggle(L("用作键盘的 AI 服务", "Use as the keyboard's AI service"), isOn: Binding(
                    get: { settings.value.selectedProvider == BuiltInAI.providerID },
                    set: { on in updateSettings { value in
                        value.selectedProvider = on ? BuiltInAI.providerID : value.providers.first { $0.id != BuiltInAI.providerID }?.id
                    } }))
                    .accessibilityIdentifier("service.ai.use")
                Toggle(L("允许将主动提交的 Buffer 文本发送到此服务", "Allow explicitly submitted Buffer text to be sent to this service"), isOn: Binding(
                    get: { settings.value.consents.contains(provider.consentIdentity) },
                    set: { on in updateSettings { value in
                        value.consents.removeAll { $0 == provider.consentIdentity }
                        if on { value.consents.append(provider.consentIdentity) }
                    } }))
                    .accessibilityIdentifier("service.ai.consent")
            } header: { Text(L("犀术AI", "XSIME AI")) } footer: {
                Text(L("犀术AI 不需要 API Key，次数计在账号上，每天重置。它不是端到端加密的：你主动提交的文本会发到这个服务，再转给它使用的模型提供方。不会自动发送打字记录、宿主全文或剪贴板。",
                       "XSIME AI needs no API key; requests count against the account and reset daily. It is not end-to-end encrypted: text you explicitly submit goes to this service, which forwards it to its model provider. No typing history, host documents or clipboard are sent automatically."))
            }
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
                        .submitLabel(.done)
                        .onSubmit(confirm)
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
        .onDisappear { password = "" }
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
