import Combine
import RimesCore
import SwiftUI
import UIKit

extension DeviceLinkModel {
    /// This iPhone as one of the user's devices, for the app's pages.
    static func makeForApp() -> DeviceLinkModel {
        DeviceLinkModel(link: .onThisPhone(inbox: DeviceInboxStore(), settings: MobileSyncedSettings(), backgroundTime: .app))
    }

    /// The app is in front.
    func come() { Task { await link.start() } }

    /// The app is left. That leaves a moment for what is under way, such as the receipt for a text
    /// that has just come in. The link itself sees to it that iOS never suspends the app while it
    /// holds a file lock.
    func rest() {
        Task { try? await BackgroundTime.app.run("DeviceLink") { try await Task.sleep(for: .seconds(3)) } }
        // On its own, and not inside: there the start of an app that is back at once could overtake
        // it, and it would close the connection while the app is in front.
        Task { await link.stop() }
    }
}

/// 信箱 as the app's pages show it.
@MainActor final class DeviceInboxModel: ObservableObject {
    @Published private(set) var items: [DeviceInboxStore.Item] = []
    let store: DeviceInboxStore
    private var changes: AnyCancellable?
    /// The beginnings of the texts whose rows were on the screen.
    private var previews: [String: DeviceInboxStore.Preview] = [:]

    init(store: DeviceInboxStore = .init()) {
        self.store = store
        DeviceInboxSignal.listen
        changes = NotificationCenter.default.publisher(for: .deviceInboxChanged).receive(on: DispatchQueue.main).sink { [weak self] _ in self?.reload() }
    }

    var unread: Int { items.reduce(0) { $0 + ($1.isNew ? 1 : 0) } }
    var isFull: Bool { store.isFull(items) }

    /// Looks again: the keyboard may have taken texts in, or marked some as seen.
    func reload() {
        let next = store.items()
        if next != items { items = next }
    }

    func preview(_ item: DeviceInboxStore.Item) -> DeviceInboxStore.Preview? {
        if let known = previews[item.id] { return known }
        guard let read = store.preview(item) else { return nil }
        if previews.count >= 200 { previews.removeAll() }
        previews[item.id] = read
        return read
    }

    /// Deletes them, and lets the service know if a full inbox has room again.
    func delete(_ gone: [DeviceInboxStore.Item], link: DeviceLink) {
        let wasFull = isFull
        store.remove(gone)
        gone.forEach { previews[$0.id] = nil }
        reload()
        if wasFull, !isFull { Task { await link.inboxHasRoom() } }
    }
}

/// Runs this iPhone's part among the user's devices while the app is in front: takes in what was
/// sent to it, sends what is left to send, and syncs settings. Nothing runs while signed out.
struct DeviceLinkLife: ViewModifier {
    @EnvironmentObject private var account: ServiceAccountModel
    @EnvironmentObject private var devices: DeviceLinkModel
    @EnvironmentObject private var inbox: DeviceInboxModel
    @Environment(\.scenePhase) private var phase
    @State private var isRunning = false

    private struct Known: Equatable {
        var loaded: Bool, signedIn: Bool
        var membership: ServiceMembership?
    }
    private var known: Known { Known(loaded: account.loaded, signedIn: account.phase == .signedIn, membership: account.membership) }

    func body(content: Content) -> some View {
        content
            .onAppear { account.onLeave = { [link = devices.link] in await link.signedOut() } }
            .onChange(of: phase, initial: true) { _, now in
                switch now {
                case .active: come()
                case .background: rest()
                default: break
                }
            }
            .onChange(of: known) { old, now in follow(old, now) }
            // The connection is often the first to be told that the service has ended the sign-in.
            .onChange(of: devices.state.isSignedIn) { _, isSignedIn in
                if !isSignedIn, account.phase == .signedIn { Task { await account.load() } }
            }
            // Or that the membership has: then the pages that still show one have to ask.
            .onChange(of: devices.state.sync) { _, sync in
                if sync == .failed(.membership), account.membership != nil { Task { await account.refresh() } }
            }
    }

    private func come() {
        inbox.reload()
        guard ServiceFeature.isEnabled() else { return }
        isRunning = true
        devices.come()
    }

    private func rest() {
        guard isRunning else { return }
        isRunning = false
        devices.rest()
    }

    /// The account page and the service say who is signed in, and as what. Reading the stored
    /// session for the first time is not a sign-in.
    private func follow(_ old: Known, _ now: Known) {
        guard ServiceFeature.isEnabled(), old.loaded, now.loaded else { return }
        Task {
            if now.signedIn, !old.signedIn {
                await devices.link.accountChanged()
                // Makes this iPhone one of the account's devices, so that the computer lists it
                // before 我的设备 has ever been opened here.
                await devices.link.loadDevices()
            } else if now.signedIn {
                await devices.link.refresh()
            } else {
                await devices.link.look()
            }
        }
    }
}
