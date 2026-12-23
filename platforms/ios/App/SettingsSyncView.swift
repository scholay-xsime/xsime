import RimesCore
import SwiftUI

/// 设置同步: the few settings that can be the same on all of the user's devices. It is off until the
/// user turns it on, and what the server holds can be cleared at any time.
struct SettingsSyncView: View {
    @EnvironmentObject private var account: ServiceAccountModel
    @EnvironmentObject private var devices: DeviceLinkModel
    /// What the switch was just set to, until the link has taken it over.
    @State private var wanted: Bool?
    @State private var isAskingReset = false
    @State private var isAskingClear = false
    @State private var isClearing = false
    @State private var cleared: Cleared?
    private var state: DeviceLinkState { devices.state }
    /// A clock that is wrong, here or on another device. What else can be wrong, `status` tells.
    private var clock: DeviceLinkProblem? { state.problem.flatMap { $0 == .clock || $0 == .clockBehind ? $0 : nil } }

    private enum Cleared: Equatable { case done, failed(String) }

    var body: some View {
        List {
            if state.isSignedIn {
                DeviceProblemSection(problem: clock)
                sync
                synced
                onTheServer
                Section {
                    NavigationLink(L("同步怎样进行", "How sync works")) {
                        DeviceTextNote(title: L("同步怎样进行", "How sync works"),
                                       text: DeviceLinkText.syncExplanation(chinese: isChinese) + L("这部 iPhone 在打开 App 时同步。", " This iPhone syncs while the app is open."))
                    }.accessibilityIdentifier("sync.explanation")
                }
            } else if state.isLoaded {
                SignInFirstSection()
                synced
            }
        }
        .navigationTitle(L("设置同步", "Settings sync"))
        .navigationBarTitleDisplayMode(.inline)
        .task { await account.lookForMembership(state.canSync) }
    }

    private var sync: some View {
        Section {
            Toggle(isOn: Binding(get: { wanted ?? (state.sync != .off) }, set: { isOn in
                wanted = isOn
                Task { await devices.link.setSync(isOn); wanted = nil }
            })) { Label(L("在我的设备之间同步设置", "Sync settings between my devices"), systemImage: "arrow.triangle.2.circlepath") }
                .disabled(state.sync == .off && !state.canSync)
                .accessibilityIdentifier("sync.switch")
            // Until the clock is right the key cannot come, whatever the other devices do, and a reset would
            // only throw away what they have synced.
            if clock == nil || state.sync != .waitingForKey {
                status
                if state.sync == .waitingForKey, state.recipients.isEmpty {
                    NavigationLink { DevicesView() } label: { Label(L("我的设备", "My devices"), systemImage: "laptopcomputer.and.iphone") }
                }
                if state.sync.canReset {
                    Button(L("重置同步…", "Reset sync…"), role: .destructive) { isAskingReset = true }
                        .disabled(!state.canSync)
                        .accessibilityIdentifier("sync.reset")
                }
            }
        } footer: {
            if state.sync == .off, !state.canSync {
                Text(DeviceLinkText.membersOnly(chinese: isChinese)).accessibilityIdentifier("sync.membersOnly")
            } else {
                Text(DeviceLinkText.syncNote(chinese: isChinese))
            }
        }
        .alert(L("重置同步？", "Reset sync?"), isPresented: $isAskingReset) {
            Button(L("重置同步", "Reset sync"), role: .destructive) { Task { await devices.link.resetSync() } }
            Button(L("取消", "Cancel"), role: .cancel) {}
        } message: { Text(DeviceLinkText.resetConsequences(chinese: isChinese)) }
    }

    @ViewBuilder private var status: some View {
        let text = DeviceLinkText.sync(state.sync, hasDevices: !state.recipients.isEmpty, chinese: isChinese)
        switch state.sync {
        case .off: EmptyView()
        case .working: LabeledContent { ProgressView() } label: { Text(text) }.accessibilityIdentifier("sync.status")
        case .upToDate(let date): LabeledContent { Ago(date: date) } label: { Text(text) }.accessibilityIdentifier("sync.status")
        case .waitingForKey, .failed(.membership): Text(text).foregroundStyle(.secondary).accessibilityIdentifier("sync.status")
        case .failed: Text(text).foregroundStyle(.orange).accessibilityIdentifier("sync.status")
        }
    }

    private var synced: some View {
        Section(L("会同步的设置", "What syncs")) {
            ForEach(SyncedSettings.groups) { group in
                BesideIcon(symbol: Self.symbols[group.id] ?? "gearshape") {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(group.title(chinese: isChinese))
                        Text(group.detail(chinese: isChinese)).font(.footnote).foregroundStyle(.secondary)
                    }
                }.accessibilityElement(children: .combine)
            }
        }
    }

    private static let symbols = ["habits": "keyboard", "translation": "character.bubble", "speech": "speaker.wave.2"]

    private var onTheServer: some View {
        Section(L("服务器上的设置", "Settings on the server")) {
            Button(role: .destructive) { isAskingClear = true } label: {
                HStack {
                    Text(L("清空服务器上的设置…", "Clear settings on the server…"))
                    if isClearing { Spacer(); ProgressView() }
                }
            }
            .disabled(isClearing)
            .accessibilityIdentifier("sync.clear")
        }
        .alert(L("清空服务器上的设置？", "Clear the settings on the server?"), isPresented: $isAskingClear) {
            Button(L("清空", "Clear"), role: .destructive) { clear() }
            Button(L("取消", "Cancel"), role: .cancel) {}
        } message: { Text(DeviceLinkText.clearConsequences(chinese: isChinese)) }
        .alert(cleared == .done ? L("已清空服务器上的设置", "The settings on the server are cleared") : L("没有清空", "Not cleared"),
               isPresented: Binding(get: { cleared != nil }, set: { if !$0 { cleared = nil } })) {
            Button(L("好", "OK"), role: .cancel) {}
        } message: { if case .failed(let reason) = cleared { Text(reason) } }
    }

    private func clear() {
        isClearing = true
        Task {
            do {
                try await devices.link.clearSync()
                cleared = .done
            } catch {
                cleared = .failed((error as? DeviceCloudError).map { DeviceLinkText.service($0, retries: false, chinese: isChinese) } ?? L("请稍后再试。", "Try again later."))
            }
            isClearing = false
        }
    }
}

extension SettingsSyncState {
    /// Only this device's settings can put these right.
    var canReset: Bool {
        switch self {
        case .waitingForKey, .failed(.rolledBack), .failed(.unreadable): true
        default: false
        }
    }

    /// What the row on 设置 says of it.
    var summary: String? {
        switch self {
        case .off: nil
        case .working, .upToDate, .failed(.service): L("已打开", "On")
        // Only what the user can do something about. The rest goes on by itself, or is for members.
        case .waitingForKey, .failed(.rolledBack), .failed(.needsUpdate), .failed(.unreadable): L("需要处理", "Needs attention")
        case .failed: L("暂未同步", "Not syncing")
        }
    }
}
