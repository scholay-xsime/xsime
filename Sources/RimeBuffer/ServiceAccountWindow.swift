import AuthenticationServices
import Cocoa
import RimesCore
import SwiftUI

/// Optional sign-in to the official service. Typing never depends on it.
///
/// The feature is not announced yet, so this window is reachable only through the
/// `service-account` command (see `ServiceAccountCommand`). It moves into Settings when the
/// official service opens.
struct ServiceAccountView: View {
    @ObservedObject var model: ServiceAccountModel
    /// The 犀术AI route ordinary text generation uses now, if it uses one.
    @State private var aiRoute: UUID?
    @State private var aiError: String?
    @State private var browser = ServiceSignInBrowser { NSApp.keyWindow ?? NSApp.windows.first ?? ASPresentationAnchor() }
    @State private var deleting = false

    /// Keeps the 犀术AI entry in the Provider catalog in line with the signed-in service.
    private func syncBuiltInAI() {
        guard model.aiChecked else { return } // unknown while offline: leave the catalog alone
        do {
            try MacBuiltInAI.sync(offer: model.ai)
            aiError = nil
        } catch { aiError = error.localizedDescription }
        readAIRoute()
    }

    private func readAIRoute() {
        let store = AITextConnectorSelectionStore.shared
        let selected = try? store.selectedProviderRouteReference()
        aiRoute = selected?.profileID == BuiltInAI.providerID && store.selectedKind == .openAICompatible
            ? selected?.routeID : nil
    }

    private var host: String { URL(string: model.credentials?.address ?? model.address)?.host ?? model.address }

    var body: some View {
        Form {
            switch model.phase {
            case .signedOut, .signingIn: signedOut
            case .signedIn: signedIn
            }
            if let error = model.error {
                Section {
                    Text(ServiceText.message(for: error, chinese: true)).foregroundStyle(.red)
                }
            }
        }
        .formStyle(.grouped)
        .disabled(model.busy)
        .frame(minWidth: 460, minHeight: 420)
        .task { await model.load() }
        .onChange(of: model.aiChecked) { _ in syncBuiltInAI() }
        .onChange(of: model.ai) { _ in syncBuiltInAI() }
        .sheet(isPresented: $deleting) { ServiceAccountDeleteSheet(model: model, host: host, isPresented: $deleting) }
    }

    @ViewBuilder private var signedOut: some View {
        if model.accountDeleted {
            Section {
                Text("账号已注销。本机数据没有变化。").foregroundStyle(.secondary)
            }
        }
        Section {
            Button(model.phase == .signingIn ? "正在等待浏览器里的登录…" : "登录或注册…") {
                Task { await model.signIn { page, scheme in try await browser.open(page, scheme: scheme) } }
            }
            .keyboardShortcut(.defaultAction)
        } header: {
            Text("账号")
        } footer: {
            Text("账号是可选的，不登录不影响输入。登录和注册在 \(host) 的页面上进行，本应用看不到你的密码。登录时，这台设备的名称会发给该服务；不会上传输入内容、词库或设置。")
                .font(.footnote).foregroundStyle(.secondary)
        }
    }

    @ViewBuilder private var signedIn: some View {
        Section {
            let passwordless = model.credentials?.hasPassword == false
            LabeledContent(passwordless ? "账号" : "邮箱", value: model.credentials?.displayName ?? "")
            LabeledContent("服务", value: host)
            // Shown to members only. An ordinary account sees no row and nothing to buy:
            // a membership is granted by the service's owner, never started from the app.
            if let membership = model.membership {
                LabeledContent("会员", value: ServiceText.membershipValidity(membership, chinese: true))
            }
            if let page = model.accountPage {
                Button(passwordless ? "在浏览器里管理账号（添加邮箱和密码）" : "在浏览器里管理账号（改密码）") {
                    NSWorkspace.shared.open(page)
                }
            }
        } header: {
            Text("账号")
        } footer: {
            if model.ai != nil, let benefit = ServiceText.membershipAIBenefit(model.membership, chinese: true) {
                Text(benefit).font(.footnote).foregroundStyle(.secondary)
            }
        }
        if model.ai != nil {
            Section {
                HStack {
                    Text("文本 AI")
                    Spacer()
                    if aiRoute == MacBuiltInAI.routeID {
                        Text("正在使用").foregroundStyle(.secondary)
                    } else {
                        Button("用作文本 AI") {
                            AITextConnectorSelectionStore.shared.selectProviderRoute(
                                profileID: BuiltInAI.providerID, routeID: MacBuiltInAI.routeID)
                            readAIRoute()
                        }
                    }
                }
                if let allowance = model.aiAllowance {
                    LabeledContent("今天的次数", value: "还剩 \(allowance.remaining) 次，共 \(allowance.limit) 次")
                }
                if let aiError { Text(aiError).foregroundStyle(.red) }
            } header: { Text(MacBuiltInAI.displayName) } footer: {
                Text("犀术AI 不需要 API Key，次数计在账号上，每天重置。它不是端到端加密的：你主动提交给 AI 的文本会发到这个服务，再转给它使用的模型提供方。不会自动发送打字记录或剪贴板。选用后，它也会出现在设置的 Provider 列表里；退出登录后自动移除。")
                    .font(.footnote).foregroundStyle(.secondary)
            }
        }
        Section {
            Button("退出登录", role: .destructive) { Task { await model.signOut() } }
        } footer: {
            Text("退出登录不影响本机数据。").font(.footnote).foregroundStyle(.secondary)
        }
        Section {
            Button("注销账号…", role: .destructive) { deleting = true }
        } footer: {
            Text("永久删除这个账号。").font(.footnote).foregroundStyle(.secondary)
        }
    }
}

/// Asks for the password once more, after saying what deleting the account does.
struct ServiceAccountDeleteSheet: View {
    @ObservedObject var model: ServiceAccountModel
    let host: String
    @Binding var isPresented: Bool
    @State private var password = ""
    @State private var stillThere = false

    var body: some View {
        if model.credentials?.hasPassword == false { onSite } else { withPassword }
    }

    /// An account without a password is deleted on the service's page; this sheet sends the
    /// user there and then checks that the account is gone.
    private var onSite: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text("注销账号").font(.headline)
            Text(ServiceText.deleteOnSiteConsequences(account: model.credentials?.displayName ?? "", host: host, chinese: true))
                .fixedSize(horizontal: false, vertical: true)
            if let error = model.error {
                Text(ServiceText.message(for: error, chinese: true)).foregroundStyle(.red)
            } else if stillThere {
                Text(ServiceText.stillThere(chinese: true)).foregroundStyle(.red)
            }
            HStack {
                Button("打开账号页") { if let page = model.accountPage { NSWorkspace.shared.open(page) } }
                Spacer()
                Button("取消", role: .cancel) { isPresented = false }
                    .keyboardShortcut(.cancelAction)
                Button("我已注销") {
                    Task {
                        stillThere = false
                        if await model.confirmDeletedOnSite() { isPresented = false } else { stillThere = model.error == nil }
                    }
                }
            }
        }
        .padding(20)
        .frame(width: 420)
        .disabled(model.busy)
        .onAppear { model.clearError() }
    }

    private var withPassword: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text("注销账号").font(.headline)
            Text(ServiceText.deleteConsequences(email: model.credentials?.email ?? "", host: host, chinese: true))
                .fixedSize(horizontal: false, vertical: true)
            SecureField("密码", text: $password)
                .textContentType(.password)
                .onSubmit(confirm)
            if let error = model.error {
                Text(ServiceText.message(for: error, chinese: true)).foregroundStyle(.red)
            }
            HStack {
                Spacer()
                Button("取消", role: .cancel) { isPresented = false }
                    .keyboardShortcut(.cancelAction)
                Button("永久注销", role: .destructive, action: confirm)
                    .disabled(password.isEmpty || model.busy)
            }
        }
        .padding(20)
        .frame(width: 420)
        .disabled(model.busy)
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

final class ServiceAccountWindowController: NSWindowController {
    @MainActor
    convenience init() {
        let model = ServiceAccountModel(account: MacBuiltInAI.account,
                                        deviceName: Host.current().localizedName ?? "Mac")
        let window = NSWindow(contentViewController: NSHostingController(rootView: ServiceAccountView(model: model)))
        window.title = "服务与账号"
        window.styleMask = [.titled, .closable, .miniaturizable, .resizable]
        window.setContentSize(NSSize(width: 480, height: 520))
        window.center()
        self.init(window: window)
    }
}

/// `RimeBuffer service-account` opens the account window in its own process, without starting
/// the input method. It is the only entry point while the feature is unannounced.
enum ServiceAccountCommand {
    private final class Delegate: NSObject, NSApplicationDelegate {
        func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
    }

    static func handleIfRequested(arguments: [String]) -> Int32? {
        guard arguments.dropFirst().first == "service-account" else { return nil }
        guard ServiceFeature.isEnabled() else {
            FileHandle.standardError.write(Data("service accounts are not enabled in this build\n".utf8))
            return 2
        }
        // main.swift calls this on the main thread before any other AppKit startup.
        MainActor.assumeIsolated {
            let app = NSApplication.shared
            let delegate = Delegate()
            app.delegate = delegate
            app.setActivationPolicy(.regular)
            let controller = ServiceAccountWindowController()
            controller.showWindow(nil)
            app.activate(ignoringOtherApps: true)
            withExtendedLifetime((delegate, controller)) { app.run() }
        }
        return 0
    }
}
