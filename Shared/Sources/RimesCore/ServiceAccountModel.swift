import Foundation

/// Accounts are optional and not yet announced. Until the official service exists the entry
/// points are shown only in debug builds, or when this default is set by hand.
public enum ServiceFeature {
    public static let defaultsKey = "ServiceAccountsEnabled"
    public static func isEnabled(defaults: UserDefaults = .standard) -> Bool {
        #if DEBUG
        return true
        #else
        return defaults.bool(forKey: defaultsKey)
        #endif
    }
}

/// Drives the service and account screen on every Apple platform. Views only render this.
@MainActor
public final class ServiceAccountModel: ObservableObject {
    public enum Phase: Equatable {
        case signedOut
        case awaitingCode
        case signedIn
    }

    @Published public var address = ""
    @Published public var email = ""
    @Published public var code = ""
    @Published public private(set) var phase: Phase = .signedOut
    @Published public private(set) var busy = false
    @Published public private(set) var error: ServiceError?
    @Published public private(set) var credentials: ServiceCredentials?
    @Published public private(set) var devices: [ServiceDevice] = []
    @Published public private(set) var deletionPendingUntil: Date?
    /// The service's built-in AI, when it has one, and this month's usage.
    @Published public private(set) var ai: ServiceAIOffer?
    @Published public private(set) var aiUsage: ServiceAIUsage?
    /// True once the service has been asked what it offers in this session.
    @Published public private(set) var aiChecked = false
    /// Set while a deletion confirmation code is awaited.
    @Published public private(set) var deletionChallengeID: String?
    @Published public var deletionCode = ""

    private let account: ServiceAccount
    private let deviceName: String
    private var challenge: ServiceLoginChallenge?

    public init(account: ServiceAccount, deviceName: String) {
        self.account = account
        self.deviceName = deviceName
    }

    /// Runs one user action, recording its error and clearing the session when it has ended.
    private func run(_ action: () async throws -> Void) async {
        guard !busy else { return }
        busy = true
        error = nil
        do {
            try await action()
        } catch let failure as ServiceError {
            error = failure
            if failure.isUnauthorized, await account.credentials() == nil { showSignedOut() }
        } catch {
            self.error = ServiceError(status: 0, code: "network", message: error.localizedDescription)
        }
        busy = false
    }

    private func showSignedOut() {
        credentials = nil
        ai = nil
        aiUsage = nil
        aiChecked = true
        devices = []
        deletionPendingUntil = nil
        deletionChallengeID = nil
        deletionCode = ""
        challenge = nil
        code = ""
        phase = .signedOut
    }

    /// Shows the stored session, if any, and refreshes it from the service.
    public func load() async {
        guard let stored = await account.credentials() else {
            showSignedOut()
            return
        }
        credentials = stored
        address = stored.address
        email = stored.email
        phase = .signedIn
        await refresh()
    }

    public func refresh() async {
        await run {
            let info = try await account.authorized { client, token in try await client.account(token: token) }
            devices = try await account.authorized { client, token in try await client.devices(token: token) }
            deletionPendingUntil = info.deletionPendingUntil
            ai = try await account.builtInAI()
            aiChecked = true
            aiUsage = ai == nil ? nil : try? await account.authorized { client, token in try await client.aiUsage(token: token) }
        }
    }

    public func sendCode() async {
        await run {
            challenge = try await account.startSignIn(address: address, email: email)
            code = ""
            phase = .awaitingCode
        }
    }

    public func cancelSignIn() {
        challenge = nil
        code = ""
        error = nil
        phase = .signedOut
    }

    public func signIn() async {
        guard let challenge else { return }
        await run {
            let login = try await account.completeSignIn(address: address, challenge: challenge, code: code, deviceName: deviceName)
            self.challenge = nil
            code = ""
            credentials = await account.credentials()
            deletionPendingUntil = login.deletionPendingUntil
            phase = .signedIn
        }
        if phase == .signedIn { await refresh() }
    }

    public func signOut() async {
        await run { await account.signOut() }
        showSignedOut()
    }

    public func remove(_ device: ServiceDevice) async {
        await run {
            try await account.authorized { client, token in try await client.removeDevice(device.id, token: token) }
            devices.removeAll { $0.id == device.id }
        }
        // Removing this device ends its own session.
        if device.isCurrent {
            await account.signOut()
            showSignedOut()
        }
    }

    public func startDeletion() async {
        await run {
            deletionChallengeID = try await account.authorized { client, token in try await client.startDeletion(token: token) }
            deletionCode = ""
        }
    }

    public func cancelDeletionRequest() {
        deletionChallengeID = nil
        deletionCode = ""
        error = nil
    }

    /// Confirms deletion. The service signs every device out, this one included.
    public func confirmDeletion() async {
        guard let id = deletionChallengeID else { return }
        var confirmed = false
        await run {
            _ = try await account.confirmDeletion(challengeID: id, code: deletionCode)
            confirmed = true
        }
        if confirmed { showSignedOut() }
    }

    /// Withdraws a pending deletion after signing in again within the grace period.
    public func keepAccount() async {
        await run {
            try await account.authorized { client, token in try await client.cancelDeletion(token: token) }
            deletionPendingUntil = nil
        }
    }
}

public enum ServiceText {
    /// A message for the user. Server messages are not shown: they are English only.
    public static func message(for error: ServiceError, chinese: Bool) -> String {
        func pick(_ zh: String, _ en: String) -> String { chinese ? zh : en }
        switch error.code {
        case "invalid_address": return pick("服务地址需要是 HTTPS 地址。", "The service address must be an HTTPS address.")
        case "origin_mismatch": return pick("这个服务报告的地址与填写的不一致，已停止。", "The service reports a different address than the one entered.")
        case "unsupported": return pick("这个服务没有开启账号功能。", "This service does not offer accounts.")
        case "bad_response": return pick("服务返回了无法识别的内容。", "The service sent an unexpected response.")
        case "invalid_email": return pick("邮箱地址无效。", "The email address is not valid.")
        case "rate_limited": return pick("请求太频繁，请稍后再试。", "Too many requests. Try again later.")
        case "mail_unavailable": return pick("验证码邮件发送失败，请稍后再试。", "The code could not be emailed. Try again later.")
        case "invalid_code": return pick("验证码不正确或已过期。", "The code is wrong or has expired.")
        case "device_bound_elsewhere": return pick("这台设备已登录另一个账号，请先在那个账号里移除它。", "This device is signed in to another account. Remove it there first.")
        case "too_many_devices": return pick("这个账号的设备数已达上限，请先移除一台。", "This account has reached its device limit. Remove one first.")
        case "unauthorized", "signed_out": return pick("登录已失效，请重新登录。", "You have been signed out. Sign in again.")
        case "network": return pick("无法连接服务：", "Could not reach the service: ") + error.message
        default: return pick("操作失败（\(error.code)）。", "Something went wrong (\(error.code)).")
        }
    }
}
