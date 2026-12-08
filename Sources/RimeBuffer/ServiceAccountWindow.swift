import Cocoa
import RimesCore
import SwiftUI

/// Optional sign-in to an official or self-hosted service. Typing never depends on it.
///
/// The feature is not announced yet, so this window is reachable only through the
/// `service-account` command (see `ServiceAccountCommand`). It moves into Settings when the
/// official service opens.
struct ServiceAccountView: View {
    @ObservedObject var model: ServiceAccountModel
    @State private var removing: ServiceDevice?
    /// The 犀术AI route ordinary text generation uses now, if it uses one.
    @State private var aiRoute: UUID?
    @State private var aiError: String?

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

    var body: some View {
        Form {
            switch model.phase {
            case .signedOut: signedOut
            case .awaitingCode: awaitingCode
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
        .alert("移除这台设备？", isPresented: Binding(get: { removing != nil }, set: { if !$0 { removing = nil } })) {
            Button("移除", role: .destructive) { if let device = removing { Task { await model.remove(device) } } }
            Button("取消", role: .cancel) { }
        } message: {
            Text("它会立即退出登录。")
        }
    }

    @ViewBuilder private var signedOut: some View {
        Section {
            TextField("服务地址", text: $model.address, prompt: Text("https://"))
            TextField("邮箱", text: $model.email)
            Button("发送验证码") { Task { await model.sendCode() } }
                .disabled(model.address.isEmpty || model.email.isEmpty)
        } header: {
            Text("登录")
        } footer: {
            Text("账号是可选的，不登录不影响输入。登录时，这台设备的名称、公钥和你的邮箱会发给上面填写的服务；不会上传输入内容、词库或设置。")
                .font(.footnote).foregroundStyle(.secondary)
        }
    }

    @ViewBuilder private var awaitingCode: some View {
        Section {
            TextField("6 位验证码", text: $model.code)
            HStack {
                Button("登录") { Task { await model.signIn() } }
                    .keyboardShortcut(.defaultAction)
                    .disabled(model.code.trimmingCharacters(in: .whitespaces).count < 6)
                Button("返回") { model.cancelSignIn() }
            }
        } header: {
            Text("输入验证码")
        } footer: {
            Text("验证码已发到 \(model.email)，10 分钟内有效。").font(.footnote).foregroundStyle(.secondary)
        }
    }

    @ViewBuilder private var signedIn: some View {
        Section("账号") {
            LabeledContent("邮箱", value: model.credentials?.email ?? "")
            LabeledContent("服务", value: model.credentials?.address ?? "")
        }
        if let until = model.deletionPendingUntil {
            Section {
                Text("这个账号将在 \(until.formatted(date: .abbreviated, time: .shortened)) 删除。").foregroundStyle(.red)
                Button("撤销注销，保留账号") { Task { await model.keepAccount() } }
            }
        }
        if let ai = model.ai {
            Section {
                ForEach(ai.models, id: \.self) { name in
                    let route = MacBuiltInAI.routeID(for: name)
                    HStack {
                        Text(name)
                        Spacer()
                        if aiRoute == route {
                            Text("正在使用").foregroundStyle(.secondary)
                        } else {
                            Button("用作文本 AI") {
                                AITextConnectorSelectionStore.shared.selectProviderRoute(
                                    profileID: BuiltInAI.providerID, routeID: route)
                                readAIRoute()
                            }
                        }
                    }
                }
                if let usage = model.aiUsage {
                    LabeledContent("本月用量", value: usage.limitTokens > 0
                        ? "\(usage.usedTokens.formatted()) / \(usage.limitTokens.formatted())，\(usage.resetsAt.formatted(date: .abbreviated, time: .omitted)) 重置"
                        : "\(usage.usedTokens.formatted()) tokens")
                }
                if let aiError { Text(aiError).foregroundStyle(.red) }
            } header: { Text(MacBuiltInAI.displayName) } footer: {
                Text("犀术AI 不需要 API Key，用量计在账号上。它不是端到端加密的：你主动提交给 AI 的文本会发到这个服务，再转给它使用的模型提供方。不会自动发送打字记录或剪贴板。选用后，它也会出现在设置的 Provider 列表里；退出登录后自动移除。")
                    .font(.footnote).foregroundStyle(.secondary)
            }
        }
        Section("设备") {
            ForEach(model.devices) { device in
                HStack {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(device.name + (device.isCurrent ? "（本机）" : ""))
                        Text(device.platform + " · " + device.lastSeenAt.formatted(date: .abbreviated, time: .shortened))
                            .font(.caption).foregroundStyle(.secondary)
                    }
                    Spacer()
                    if !device.isCurrent {
                        Button("移除", role: .destructive) { removing = device }
                    }
                }
            }
        }
        Section {
            Button("退出登录", role: .destructive) { Task { await model.signOut() } }
        } footer: {
            Text("退出登录不影响本机数据。").font(.footnote).foregroundStyle(.secondary)
        }
        Section {
            if model.deletionChallengeID == nil {
                Button("注销账号…", role: .destructive) { Task { await model.startDeletion() } }
            } else {
                TextField("邮件里的 6 位确认码", text: $model.deletionCode)
                HStack {
                    Button("确认注销", role: .destructive) { Task { await model.confirmDeletion() } }
                        .disabled(model.deletionCode.trimmingCharacters(in: .whitespaces).count < 6)
                    Button("取消") { model.cancelDeletionRequest() }
                }
            }
        } footer: {
            Text("确认后所有设备会退出登录，账号和云端数据在 7 天后删除；7 天内重新登录可以撤销。本机数据不受影响。")
                .font(.footnote).foregroundStyle(.secondary)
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
