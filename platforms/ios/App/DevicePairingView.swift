import AVFoundation
import RimesCore
import SwiftUI
import UIKit

/// 配对电脑: the camera reads the code a computer shows, the user allows it on the computer, and
/// from then on the two devices trust each other. What is read is a key that works once: it goes
/// to the link and nowhere else, neither onto the screen nor into a log.
struct DevicePairingView: View {
    @EnvironmentObject private var devices: DeviceLinkModel
    @Environment(\.dismiss) private var dismiss
    @Environment(\.scenePhase) private var phase
    @State private var access = AVCaptureDevice.authorizationStatus(for: .video)
    /// A code has been read, and the computer is being asked.
    @State private var isAsking = false
    private static let hasCamera = AVCaptureDevice.default(for: .video) != nil

    var body: some View {
        NavigationStack {
            content
                .navigationTitle(L("配对电脑", "Pair a computer"))
                .navigationBarTitleDisplayMode(.inline)
                .toolbar { ToolbarItem(placement: .cancellationAction) { Button(L("关闭", "Close")) { dismiss() }.accessibilityIdentifier("pairing.close") } }
        }
        .task { if Self.hasCamera, access == .notDetermined { _ = await AVCaptureDevice.requestAccess(for: .video); look() } }
        // The permission may have been given in Settings meanwhile.
        .onChange(of: phase) { _, now in if now == .active { look() } }
        .onDisappear { Task { await devices.link.closePairing() } }
    }

    private func look() { access = AVCaptureDevice.authorizationStatus(for: .video) }

    @ViewBuilder private var content: some View {
        switch devices.state.pairing {
        case .paired(let name):
            PairingNote(symbol: "checkmark.circle.fill", color: .teal, title: L("已和“\(name)”配对", "Paired with “\(name)”"),
                        text: L("在键盘的缓冲区里写好字，点纸飞机就发到电脑。电脑发来的文字在“插件 → 信箱”里，键盘上也能取用。", "Write in the keyboard's Buffer and tap the paper plane to send it to the computer. What the computer sends is under Plugins → Inbox, and in the keyboard.")) {
                Button(L("好", "Done")) { dismiss() }.buttonStyle(.borderedProminent)
            }
        case .failed(let failure):
            PairingNote(symbol: "exclamationmark.triangle.fill", color: .orange, title: L("没有配对", "Not paired"), text: DeviceLinkText.pairing(failure, chinese: isChinese)) {
                if failure == .removedBefore {
                    // The sign-in has gone with the old keys. The page behind this one leads to a new one.
                    Button(L("好", "OK")) { dismiss() }.buttonStyle(.borderedProminent).accessibilityIdentifier("pairing.leave")
                } else {
                    Button(L("再扫一次", "Scan again")) { Task { await devices.link.closePairing() } }.buttonStyle(.borderedProminent).accessibilityIdentifier("pairing.again")
                }
            }
        case .waiting: waiting
        default:
            if isAsking { waiting } else { scanner }
        }
    }

    private var waiting: some View {
        PairingNote(symbol: "laptopcomputer.and.iphone", color: .teal, title: L("请在电脑上点“允许”", "Choose Allow on the computer"),
                    text: L("电脑上会显示这部 iPhone 的名称：\(devices.state.name)。两台设备都要保持打开。", "The computer shows this iPhone's name: \(devices.state.name). Keep both devices open.")) {
            ProgressView()
        }
    }

    @ViewBuilder private var scanner: some View {
        if !Self.hasCamera {
            PairingNote(symbol: "camera.fill", color: .secondary, title: L("没有可用的相机", "No camera"), text: L("配对要用相机扫电脑上的二维码。", "Pairing uses the camera to scan the code on the computer.")) {
                #if DEBUG
                // The Simulator has no camera. A development build takes the code from the clipboard instead.
                PasteButton(payloadType: String.self) { if let code = $0.first { ask(code) } }.accessibilityIdentifier("pairing.development.paste")
                #endif
            }
        } else {
            switch access {
            case .authorized:
                CodeScanner(onCode: ask)
                    .overlay { ScannerFrame().accessibilityHidden(true) }
                    .overlay(alignment: .bottom) {
                        Text(L("把电脑上的二维码放进框里", "Place the computer's code in the frame"))
                            .font(.headline).foregroundStyle(.white).padding(.horizontal, 18).padding(.vertical, 12)
                            .background(.black.opacity(0.55), in: Capsule()).padding(.bottom, 32)
                    }
                    .ignoresSafeArea(edges: .bottom)
            case .notDetermined: Color.clear
            default:
                PairingNote(symbol: "camera.fill", color: .secondary, title: L("没有相机权限", "No access to the camera"),
                            text: L("在系统设置里允许犀术IME 使用相机，才能扫电脑上的二维码。相机只用来扫码，画面不保存，也不上传。", "Allow XSIME to use the camera in Settings to scan the code on the computer. The camera is used for scanning only; no picture is saved or sent.")) {
                    Button(L("打开设置", "Open Settings")) { if let url = URL(string: UIApplication.openSettingsURLString) { UIApplication.shared.open(url) } }.buttonStyle(.borderedProminent)
                }
            }
        }
    }

    private func ask(_ code: String) {
        guard !isAsking else { return }
        isAsking = true
        Task { await devices.link.scan(code); isAsking = false }
    }
}

private struct PairingNote<Action: View>: View {
    let symbol: String, color: Color, title: String, text: String
    @ViewBuilder let action: Action

    var body: some View {
        ScrollView {
            VStack(spacing: 16) {
                Image(systemName: symbol).font(.system(size: 56)).foregroundStyle(color).accessibilityHidden(true)
                Text(title).font(.title2.weight(.semibold)).accessibilityIdentifier("pairing.title")
                Text(text).foregroundStyle(.secondary).accessibilityIdentifier("pairing.text")
                action.controlSize(.large).padding(.top, 8)
            }
            .multilineTextAlignment(.center).padding(24).frame(maxWidth: 480).frame(maxWidth: .infinity)
        }.defaultScrollAnchor(.center)
    }
}

private struct ScannerFrame: View {
    var body: some View {
        GeometryReader { area in
            let side = min(area.size.width, area.size.height) * 0.64
            RoundedRectangle(cornerRadius: 28).strokeBorder(.white, lineWidth: 4).frame(width: side, height: side)
                .position(x: area.size.width / 2, y: area.size.height * 0.45)
        }
    }
}

private struct CodeScanner: UIViewControllerRepresentable {
    let onCode: (String) -> Void
    func makeUIViewController(context: Context) -> CodeScannerController { CodeScannerController(onCode: onCode) }
    func updateUIViewController(_ controller: CodeScannerController, context: Context) {}
}

/// Shows what the back camera sees, and reads QR codes from it. Nothing it sees is kept.
private final class CodeScannerController: UIViewController, AVCaptureMetadataOutputObjectsDelegate {
    private let onCode: (String) -> Void
    private let session = AVCaptureSession()
    private let queue = DispatchQueue(label: "org.scholay.rimes.code-scanner")
    private lazy var preview = AVCaptureVideoPreviewLayer(session: session)
    private var rotation: AVCaptureDevice.RotationCoordinator?
    private var rotationWatch: NSKeyValueObservation?

    init(onCode: @escaping (String) -> Void) { self.onCode = onCode; super.init(nibName: nil, bundle: nil) }
    required init?(coder: NSCoder) { fatalError("not used") }

    override func viewDidLoad() {
        super.viewDidLoad()
        view.backgroundColor = .black
        preview.videoGravity = .resizeAspectFill
        view.layer.addSublayer(preview)
        guard let camera = AVCaptureDevice.default(for: .video), let input = try? AVCaptureDeviceInput(device: camera), session.canAddInput(input) else { return }
        let output = AVCaptureMetadataOutput()
        session.addInput(input)
        guard session.canAddOutput(output) else { return }
        session.addOutput(output)
        output.setMetadataObjectsDelegate(self, queue: .main)
        output.metadataObjectTypes = output.availableMetadataObjectTypes.filter { $0 == .qr }
        let rotation = AVCaptureDevice.RotationCoordinator(device: camera, previewLayer: preview)
        self.rotation = rotation
        rotationWatch = rotation.observe(\.videoRotationAngleForHorizonLevelPreview, options: [.initial, .new]) { [weak self] coordinator, _ in
            let angle = coordinator.videoRotationAngleForHorizonLevelPreview
            guard let connection = self?.preview.connection, connection.isVideoRotationAngleSupported(angle) else { return }
            connection.videoRotationAngle = angle
        }
    }

    override func viewDidLayoutSubviews() { super.viewDidLayoutSubviews(); preview.frame = view.bounds }
    // Starting and stopping the camera can take a while and must not hold up the screen.
    override func viewWillAppear(_ animated: Bool) { super.viewWillAppear(animated); queue.async { [session] in session.startRunning() } }
    override func viewWillDisappear(_ animated: Bool) { super.viewWillDisappear(animated); queue.async { [session] in session.stopRunning() } }

    func metadataOutput(_ output: AVCaptureMetadataOutput, didOutput objects: [AVMetadataObject], from connection: AVCaptureConnection) {
        guard let code = objects.lazy.compactMap({ ($0 as? AVMetadataMachineReadableCodeObject)?.stringValue }).first else { return }
        // Once. The page goes on from here, and shows a new scanner if the user has to scan again.
        output.setMetadataObjectsDelegate(nil, queue: nil)
        onCode(code)
    }
}
