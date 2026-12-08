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

/// Optional sign-in to an official or self-hosted service. Typing never depends on it.
struct ServiceAccountView: View {
    @StateObject private var model = ServiceAccountModel.makeForApp()
    @EnvironmentObject private var settings: SettingsModel
    @State private var confirmingSignOut = false
    @State private var removing: ServiceDevice?

    private var zh: Bool { Locale.preferredLanguages.first?.hasPrefix("zh") == true }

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

    private func usageText(_ usage: ServiceAIUsage) -> String {
        let used = usage.usedTokens.formatted()
        guard usage.limitTokens > 0 else { return used + " tokens" }
        return used + " / " + usage.limitTokens.formatted() + L("，", ", ")
            + L("\(usage.resetsAt.formatted(date: .abbreviated, time: .omitted)) 重置", "resets \(usage.resetsAt.formatted(date: .abbreviated, time: .omitted))")
    }

    var body: some View {
        Form {
            switch model.phase {
            case .signedOut: signedOut
            case .awaitingCode: awaitingCode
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
        .alert(L("退出登录？", "Sign out?"), isPresented: $confirmingSignOut) {
            Button(L("退出登录", "Sign out"), role: .destructive) { Task { await model.signOut() } }
            Button(L("取消", "Cancel"), role: .cancel) { }
        } message: {
            Text(L("本机数据不受影响。", "Data on this device is not affected."))
        }
        .alert(L("移除这台设备？", "Remove this device?"), isPresented: Binding(get: { removing != nil }, set: { if !$0 { removing = nil } })) {
            Button(L("移除", "Remove"), role: .destructive) { if let device = removing { Task { await model.remove(device) } } }
            Button(L("取消", "Cancel"), role: .cancel) { }
        } message: {
            Text(L("它会立即退出登录。", "It is signed out immediately."))
        }
    }

    @ViewBuilder private var signedOut: some View {
        Section {
            TextField(L("服务地址", "Service address"), text: $model.address)
                .keyboardType(.URL).textInputAutocapitalization(.never).autocorrectionDisabled()
                .accessibilityIdentifier("service.address")
            TextField(L("邮箱", "Email"), text: $model.email)
                .keyboardType(.emailAddress).textContentType(.emailAddress)
                .textInputAutocapitalization(.never).autocorrectionDisabled()
                .accessibilityIdentifier("service.email")
            Button(L("发送验证码", "Send code")) { Task { await model.sendCode() } }
                .disabled(model.address.isEmpty || model.email.isEmpty)
                .accessibilityIdentifier("service.sendCode")
        } header: {
            Text(L("登录", "Sign in"))
        } footer: {
            Text(L("账号是可选的，不登录不影响输入。登录时，这台设备的名称、公钥和你的邮箱会发给上面填写的服务；不会上传输入内容、词库或设置。",
                   "An account is optional; typing works without one. Signing in sends this device's name, public keys and your email to the service above. Typed text, dictionaries and settings are not uploaded."))
        }
    }

    @ViewBuilder private var awaitingCode: some View {
        Section {
            TextField(L("6 位验证码", "6-digit code"), text: $model.code)
                .keyboardType(.numberPad).textContentType(.oneTimeCode)
                .accessibilityIdentifier("service.code")
            Button(L("登录", "Sign in")) { Task { await model.signIn() } }
                .disabled(model.code.count < 6)
                .accessibilityIdentifier("service.signIn")
            Button(L("返回", "Back"), role: .cancel) { model.cancelSignIn() }
        } header: {
            Text(L("输入验证码", "Enter the code"))
        } footer: {
            Text(L("验证码已发到 \(model.email)，10 分钟内有效。", "A code was sent to \(model.email). It is valid for 10 minutes."))
        }
    }

    @ViewBuilder private var signedIn: some View {
        Section(L("账号", "Account")) {
            LabeledContent(L("邮箱", "Email"), value: model.credentials?.email ?? "")
            LabeledContent(L("服务", "Service"), value: model.credentials?.address ?? "")
        }
        if let until = model.deletionPendingUntil {
            Section {
                Text(L("这个账号将在 \(until.formatted(date: .abbreviated, time: .shortened)) 删除。", "This account will be deleted on \(until.formatted(date: .abbreviated, time: .shortened))."))
                    .foregroundStyle(.red)
                Button(L("撤销注销，保留账号", "Keep my account")) { Task { await model.keepAccount() } }
                    .accessibilityIdentifier("service.keepAccount")
            }
        }
        Section(L("设备", "Devices")) {
            ForEach(model.devices) { device in
                HStack {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(device.name + (device.isCurrent ? L("（本机）", " (this device)") : ""))
                        Text(device.platform + " · " + device.lastSeenAt.formatted(date: .abbreviated, time: .shortened))
                            .font(.caption).foregroundStyle(.secondary)
                    }
                    Spacer()
                    if !device.isCurrent {
                        Button(L("移除", "Remove"), role: .destructive) { removing = device }.buttonStyle(.borderless)
                    }
                }
            }
        }
        if let ai = model.ai, let provider = settings.value.providers.first(where: { $0.id == BuiltInAI.providerID }) {
            Section {
                Picker(L("模型", "Model"), selection: Binding(get: { provider.model }, set: { choice in
                    updateSettings { value in
                        if let index = value.providers.firstIndex(where: { $0.id == BuiltInAI.providerID }) { value.providers[index].model = choice }
                    }
                })) { ForEach(ai.models, id: \.self) { Text($0).tag($0) } }
                if let usage = model.aiUsage { LabeledContent(L("本月用量", "Used this month"), value: usageText(usage)) }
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
                Text(L("犀术AI 不需要 API Key，用量计在账号上。它不是端到端加密的：你主动提交的文本会发到这个服务，再转给它使用的模型提供方。不会自动发送打字记录、宿主全文或剪贴板。",
                       "XSIME AI needs no API key; usage counts against the account. It is not end-to-end encrypted: text you explicitly submit goes to this service, which forwards it to its model provider. No typing history, host documents or clipboard are sent automatically."))
            }
        }
        Section {
            Button(L("退出登录", "Sign out"), role: .destructive) { confirmingSignOut = true }
                .accessibilityIdentifier("service.signOut")
        }
        Section {
            if model.deletionChallengeID == nil {
                Button(L("注销账号…", "Delete account…"), role: .destructive) { Task { await model.startDeletion() } }
                    .accessibilityIdentifier("service.deleteAccount")
            } else {
                TextField(L("邮件里的 6 位确认码", "6-digit code from the email"), text: $model.deletionCode)
                    .keyboardType(.numberPad).textContentType(.oneTimeCode)
                Button(L("确认注销", "Confirm deletion"), role: .destructive) { Task { await model.confirmDeletion() } }
                    .disabled(model.deletionCode.count < 6)
                Button(L("取消", "Cancel"), role: .cancel) { model.cancelDeletionRequest() }
            }
        } footer: {
            Text(L("确认后所有设备会退出登录，账号和云端数据在 7 天后删除；7 天内重新登录可以撤销。本机数据不受影响。",
                   "After you confirm, every device is signed out and the account and its cloud data are deleted in 7 days. Sign in again within 7 days to cancel. Data on this device is not affected."))
        }
    }
}
