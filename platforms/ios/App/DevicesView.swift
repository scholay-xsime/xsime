import RimesCore
import SwiftUI

var isChinese: Bool { L("zh", "en") == "zh" }

/// 我的设备: this iPhone, the devices it is paired with, and the account's others.
struct DevicesView: View {
    @EnvironmentObject private var account: ServiceAccountModel
    @EnvironmentObject private var devices: DeviceLinkModel
    @State private var isPairing = false
    @State private var isRenaming = false
    @State private var name = ""
    private var state: DeviceLinkState { devices.state }

    var body: some View {
        List {
            if state.isSignedIn {
                DeviceProblemSection(problem: state.problem)
                thisPhone
                paired
                others
                sent
                Section {
                    NavigationLink(L("文字怎样保护", "How text is protected")) { DeviceTextNote(title: L("文字怎样保护", "How text is protected"), text: DeviceLinkText.protection(chinese: isChinese)) }
                        .accessibilityIdentifier("devices.protection")
                }
            } else if state.isLoaded {
                SignInFirstSection()
            }
        }
        .navigationTitle(L("我的设备", "My devices"))
        .navigationBarTitleDisplayMode(.inline)
        .task(id: state.isSignedIn) {
            guard state.isSignedIn else { return }
            await devices.link.loadDevices()
            await account.lookForMembership(state.canSend)
        }
        .refreshable {
            await account.refresh()
            await devices.link.loadDevices()
            await devices.link.refresh()
        }
        .fullScreenCover(isPresented: $isPairing) { DevicePairingView().environmentObject(devices) }
        .alert(L("这部 iPhone 的名称", "This iPhone's name"), isPresented: $isRenaming) {
            TextField(L("名称", "Name"), text: $name).accessibilityIdentifier("devices.name.field")
            Button(L("好", "OK")) { let chosen = name; Task { await devices.link.rename(chosen) } }
            Button(L("取消", "Cancel"), role: .cancel) {}
        } message: {
            Text(L("你的其他设备上会显示这个名称。", "Your other devices show this name."))
        }
    }

    private var thisPhone: some View {
        Section(L("这部 iPhone", "This iPhone")) {
            Button { name = state.name; isRenaming = true } label: {
                LabeledContent { Text(L("改名", "Rename")).foregroundStyle(.tint) } label: {
                    Label { Text(state.name).foregroundStyle(Color.primary).lineLimit(2) } icon: { Image(systemName: "iphone") }
                }
            }.accessibilityIdentifier("devices.rename")
        }
    }

    private var paired: some View {
        Section {
            ForEach(state.devices) { DeviceRow(device: $0) }
            Button { isPairing = true } label: { Label(L("扫码配对电脑", "Scan to pair a computer"), systemImage: "qrcode.viewfinder").opacity(state.canSend ? 1 : 0.4) }
                .disabled(!state.canSend)
                .accessibilityIdentifier("devices.pair")
        } header: { Text(state.devices.isEmpty ? L("配对", "Pairing") : L("已配对", "Paired")) } footer: {
            Text(state.canSend
                 ? L("在 Mac 上打开犀术IME 的设置，在“我的设备”里点“显示二维码”，再用这部 iPhone 扫。二维码只用来让两台设备互认。",
                     "On your Mac, open XSIME's settings, choose Show code under My devices, and scan it with this iPhone. The code only lets the two devices recognize each other.")
                 : DeviceLinkText.membersOnly(chinese: isChinese))
                .accessibilityIdentifier("devices.pair.note")
        }
    }

    @ViewBuilder private var others: some View {
        if !state.unpaired.isEmpty {
            Section(L("账号里的其他设备", "Other devices of this account")) { ForEach(state.unpaired) { DeviceRow(device: $0) } }
        }
    }

    @ViewBuilder private var sent: some View {
        if !state.transfers.isEmpty {
            Section(L("最近发出", "Sent recently")) {
                ForEach(state.transfers.prefix(10)) { transfer in
                    VStack(alignment: .leading, spacing: 2) {
                        Text(DeviceLinkText.transfer(transfer, chinese: isChinese))
                        Ago(date: transfer.createdAt).font(.footnote).foregroundStyle(.secondary)
                    }.accessibilityElement(children: .combine)
                }
            }
        }
    }
}

extension ServiceAccountModel {
    /// For a page that is about to say that something is for members: the owner may have made the
    /// user one since the service was last asked.
    func lookForMembership(_ isKnown: Bool) async {
        if !isKnown { await refresh(ifOlderThan: 30) }
    }
}

/// What is wrong between this iPhone and the user's other devices, at the top of a page about them.
struct DeviceProblemSection: View {
    let problem: DeviceLinkProblem?

    var body: some View {
        if let problem {
            Section { Text(DeviceLinkText.problem(problem, chinese: isChinese)).foregroundStyle(.orange).accessibilityIdentifier("devices.problem") }
        }
    }
}

/// What a page about the user's own devices shows to somebody who is not signed in.
struct SignInFirstSection: View {
    var body: some View {
        Section {
            Text(DeviceLinkText.signInFirst(chinese: isChinese))
            NavigationLink { ServiceAccountView() } label: { Label(L("登录或注册", "Sign in or register"), systemImage: "person.crop.circle.badge.plus") }
                .accessibilityIdentifier("devices.signIn")
        }
    }
}

private struct DeviceRow: View {
    let device: LinkedDevice

    var body: some View {
        NavigationLink { DeviceDetailView(device: device) } label: {
            BesideIcon(symbol: device.platform.symbol) {
                VStack(alignment: .leading, spacing: 2) {
                    Text(device.name).lineLimit(2)
                    Text(DeviceLinkText.platform(device.platform) + " · " + DeviceLinkText.status(device, chinese: isChinese)).font(.footnote).foregroundStyle(.secondary)
                }
            }
        }.accessibilityIdentifier("devices.row")
    }
}

/// Some lines beside an icon. Very large text has the whole width to itself.
struct BesideIcon<Lines: View>: View {
    @Environment(\.dynamicTypeSize) private var size
    let symbol: String
    @ViewBuilder let lines: Lines

    var body: some View {
        if size.isAccessibilitySize { lines } else { Label { lines } icon: { Image(systemName: symbol).foregroundStyle(.tint) } }
    }
}

/// One of the user's other devices, and the way to stop trusting it.
private struct DeviceDetailView: View {
    @EnvironmentObject private var devices: DeviceLinkModel
    @Environment(\.dismiss) private var dismiss
    /// As it was when its row was tapped.
    let device: LinkedDevice
    @State private var isRemoving = false
    private var current: LinkedDevice? { (devices.state.devices + devices.state.unpaired).first { $0.id == device.id } }

    var body: some View {
        let shown = current ?? device
        List {
            Section {
                LabeledContent(L("类型", "Kind"), value: DeviceLinkText.platform(shown.platform))
                LabeledContent(L("状态", "Status"), value: DeviceLinkText.status(shown, chinese: isChinese))
                if let date = shown.pairedAt { LabeledContent(L("配对时间", "Paired on")) { Text(date, format: .dateTime.year().month().day().hour().minute()) } }
                if let date = shown.lastSeen { LabeledContent(L("最近在线", "Last online")) { Ago(date: date) } }
            }
            Section {
                Button(L("移除这台设备…", "Remove this device…"), role: .destructive) { isRemoving = true }.accessibilityIdentifier("devices.remove")
            }
        }
        .navigationTitle(shown.name)
        .navigationBarTitleDisplayMode(.inline)
        .alert(L("移除“\(shown.name)”？", "Remove “\(shown.name)”?"), isPresented: $isRemoving) {
            Button(L("移除", "Remove"), role: .destructive) { Task { await devices.link.remove(device.id); dismiss() } }
            Button(L("取消", "Cancel"), role: .cancel) {}
        } message: { Text(DeviceLinkText.removal(of: shown.name, chinese: isChinese)) }
    }
}

/// How long ago something was. It stays right for as long as the page is open.
struct Ago: View {
    var before = ""
    let date: Date

    var body: some View {
        TimelineView(.periodic(from: date, by: 30)) { _ in
            // The clock that set the date may be a little ahead of this one.
            Text(verbatim: before + min(date, Date()).formatted(.relative(presentation: .named)))
        }
    }
}

/// A few sentences to read at length.
struct DeviceTextNote: View {
    let title: String, text: String

    var body: some View {
        ScrollView { Text(text).frame(maxWidth: .infinity, alignment: .leading).padding() }
            .navigationTitle(title)
            .navigationBarTitleDisplayMode(.inline)
    }
}
