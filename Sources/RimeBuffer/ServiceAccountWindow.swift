import Cocoa
import RimesCore
import SwiftUI

/// Asks for the password once more, after saying what deleting the account does.
struct ServiceAccountDeleteSheet: View {
    @ObservedObject var model: ServiceAccountModel
    @Binding var isPresented: Bool
    @State private var password = ""
    @State private var stillThere = false

    var body: some View {
        if model.credentials?.hasPassword == false { onSite } else { withPassword }
    }

    /// Which account it is, and what happens to it.
    @ViewBuilder private var consequences: some View {
        Text("注销账号").font(.headline)
        Text(model.credentials?.displayName ?? "").bold().lineLimit(1).truncationMode(.middle)
        Text(ServiceText.deleteConsequences(chinese: true)).fixedSize(horizontal: false, vertical: true)
    }

    /// An account without a password is deleted on the service's page; this sheet sends the
    /// user there and then checks that the account is gone.
    private var onSite: some View {
        VStack(alignment: .leading, spacing: 12) {
            consequences
            Text(ServiceText.deleteOnSiteSteps(chinese: true)).fixedSize(horizontal: false, vertical: true)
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
            consequences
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
        let page = AccountSettingsPage(.account, source: .shared)
        page.translatesAutoresizingMaskIntoConstraints = false
        let document = FlippedView()
        document.translatesAutoresizingMaskIntoConstraints = false
        document.addSubview(page)
        let scroll = NSScrollView()
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.drawsBackground = false
        scroll.documentView = document
        NSLayoutConstraint.activate([
            page.leadingAnchor.constraint(equalTo: document.leadingAnchor), page.trailingAnchor.constraint(equalTo: document.trailingAnchor),
            page.topAnchor.constraint(equalTo: document.topAnchor), page.bottomAnchor.constraint(equalTo: document.bottomAnchor),
            document.leadingAnchor.constraint(equalTo: scroll.contentView.leadingAnchor), document.topAnchor.constraint(equalTo: scroll.contentView.topAnchor),
            document.widthAnchor.constraint(equalTo: scroll.contentView.widthAnchor),
        ])
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 700, height: 620),
                              styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
        window.title = "账号"
        window.contentView = scroll
        window.contentMinSize = NSSize(width: 700, height: 320)
        window.center()
        self.init(window: window)
    }

    private final class FlippedView: NSView { override var isFlipped: Bool { true } }
}

/// `RimeBuffer service-account` shows the account page of Settings in a process of its own,
/// without starting the input method.
enum ServiceAccountCommand {
    private final class Delegate: NSObject, NSApplicationDelegate {
        func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
    }

    static func handleIfRequested(arguments: [String]) -> Int32? {
        guard arguments.dropFirst().first == "service-account" else { return nil }
        guard ServiceFeature.isEnabled() else {
            FileHandle.standardError.write(Data("service accounts are switched off on this Mac (\(ServiceFeature.defaultsKey))\n".utf8))
            return 2
        }
        // main.swift calls this on the main thread before any other AppKit startup.
        MainActor.assumeIsolated {
            MacAccount.mayConnect = false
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
