import Foundation
import Security

// MARK: - Providers

struct MailProviderPreset: Equatable {
    let id: String
    let name: String
    let domains: [String]
    let imapHost: String
    let smtpHost: String
    /// Where the user creates the IMAP authorization code / app password.
    let passwordHelp: String
    /// MX host suffixes that identify this provider on a custom domain.
    var mxSuffixes: [String] = []

    static let all: [MailProviderPreset] = [
        MailProviderPreset(id: "qq", name: "QQ 邮箱", domains: ["qq.com", "vip.qq.com", "foxmail.com"],
                           imapHost: "imap.qq.com", smtpHost: "smtp.qq.com",
                           passwordHelp: "QQ 邮箱网页 → 设置 → 账号 → POP3/IMAP/SMTP 服务 → 开启 IMAP/SMTP，按提示生成授权码。"),
        MailProviderPreset(id: "163", name: "网易 163", domains: ["163.com"],
                           imapHost: "imap.163.com", smtpHost: "smtp.163.com",
                           passwordHelp: "163 邮箱网页 → 设置 → POP3/SMTP/IMAP → 开启 IMAP/SMTP 服务，新增授权密码。"),
        MailProviderPreset(id: "126", name: "网易 126", domains: ["126.com"],
                           imapHost: "imap.126.com", smtpHost: "smtp.126.com",
                           passwordHelp: "126 邮箱网页 → 设置 → POP3/SMTP/IMAP → 开启 IMAP/SMTP 服务，新增授权密码。"),
        MailProviderPreset(id: "yeah", name: "网易 yeah", domains: ["yeah.net"],
                           imapHost: "imap.yeah.net", smtpHost: "smtp.yeah.net",
                           passwordHelp: "yeah.net 邮箱网页 → 设置 → POP3/SMTP/IMAP → 开启 IMAP/SMTP 服务，新增授权密码。"),
        MailProviderPreset(id: "sina", name: "新浪邮箱", domains: ["sina.com", "sina.cn", "vip.sina.com"],
                           imapHost: "imap.sina.com", smtpHost: "smtp.sina.com",
                           passwordHelp: "新浪邮箱网页 → 设置 → 客户端 POP/IMAP/SMTP → 开启 IMAP/SMTP 服务，生成授权码。"),
        MailProviderPreset(id: "gmail", name: "Gmail", domains: ["gmail.com", "googlemail.com"],
                           imapHost: "imap.gmail.com", smtpHost: "smtp.gmail.com",
                           passwordHelp: "Google 账户开启两步验证后，在 myaccount.google.com/apppasswords 生成 16 位应用专用密码。中国大陆需要代理（系统代理模式会被自动使用）。",
                           mxSuffixes: ["google.com", "googlemail.com"]),
        MailProviderPreset(id: "aliyun", name: "阿里邮箱", domains: ["aliyun.com"],
                           imapHost: "imap.aliyun.com", smtpHost: "smtp.aliyun.com",
                           passwordHelp: "阿里邮箱网页 → 设置 → POP3/SMTP 和 IMAP/SMTP → 开启 IMAP；开启了三方客户端安全密码时，填该专用密码。"),
        MailProviderPreset(id: "aliyun-qiye", name: "阿里企业邮箱", domains: [],
                           imapHost: "imap.qiye.aliyun.com", smtpHost: "smtp.qiye.aliyun.com",
                           passwordHelp: "阿里企业邮箱网页 → 设置 → 账号与安全 → 账号安全 → 三方客户端安全密码 → 生成新密码，填这个专用密码（未开启时用登录密码）。",
                           mxSuffixes: ["mxhichina.com", "qiye.aliyun.com"]),
        MailProviderPreset(id: "exmail", name: "腾讯企业邮箱", domains: [],
                           imapHost: "imap.exmail.qq.com", smtpHost: "smtp.exmail.qq.com",
                           passwordHelp: "腾讯企业邮箱网页 → 设置 → 客户端设置 → 开启 IMAP/SMTP；绑定了微信时到 设置 → 账户绑定 → 客户端专用密码 生成新密码。",
                           mxSuffixes: ["exmail.qq.com"]),
        MailProviderPreset(id: "qiye163", name: "网易企业邮箱", domains: [],
                           imapHost: "imap.qiye.163.com", smtpHost: "smtp.qiye.163.com",
                           passwordHelp: "网易企业邮箱网页 → 设置 → 客户端设置 → 开启 IMAP/SMTP；开启了客户端授权密码时填该密码。",
                           mxSuffixes: ["mxmail.netease.com", "qiye.163.com"]),
    ]

    static func match(mxHosts: [String]) -> MailProviderPreset? {
        for host in mxHosts {
            let host = host.lowercased().trimmingCharacters(in: CharacterSet(charactersIn: "."))
            if let preset = all.first(where: { $0.mxSuffixes.contains { host == $0 || host.hasSuffix("." + $0) } }) { return preset }
        }
        return nil
    }

    static func match(address: String) -> MailProviderPreset? {
        guard let domain = address.split(separator: "@").last?.lowercased() else { return nil }
        return all.first { $0.domains.contains(domain) }
    }
}

// MARK: - Models

struct MailAccount: Codable, Equatable, Identifiable {
    var id: UUID
    var address: String
    var providerID: String?
    var imapHost: String
    var imapPort: UInt16
    var smtpHost: String
    var smtpPort: UInt16

    var providerName: String {
        providerID.flatMap { id in MailProviderPreset.all.first { $0.id == id }?.name } ?? imapHost
    }
}

struct MailMessageSummary: Codable, Equatable, Identifiable {
    var accountID: UUID
    var uid: UInt32
    var fromName: String
    var fromAddress: String
    var to: String
    var subject: String
    var date: Date
    var size: Int
    var seen: Bool
    var hasAttachments: Bool
    /// Threading headers for replies; absent in caches written before sending existed.
    var messageID: String?
    var references: String?
    var replyTo: String?
    var id: String { "\(accountID.uuidString)/\(uid)" }
}

struct MailMessageBody: Codable, Equatable {
    var text: String
    var attachments: [String]
    var truncated: Bool
    var wasHTML: Bool
}

struct MailAccountCache: Codable, Equatable {
    var uidValidity: UInt32 = 0
    var messages: [MailMessageSummary] = []
    var bodies: [String: MailMessageBody] = [:] // keyed by uid
    var lastSync: Date?
    var lastError: String?
    /// The provider rejected the stored code. Automatic refresh stops until the
    /// user re-authorizes or refreshes by hand: repeated rejected logins can get
    /// an account locked.
    var authRejected: Bool?
}

// MARK: - Keychain

enum MailKeychain {
    static let service = "org.scholay.rimes.mail"

    static func save(_ password: String, account: UUID) throws {
        let query: [String: Any] = [kSecClass as String: kSecClassGenericPassword,
                                    kSecAttrService as String: service,
                                    kSecAttrAccount as String: account.uuidString]
        SecItemDelete(query as CFDictionary)
        var item = query
        item[kSecValueData as String] = Data(password.utf8)
        item[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
        item[kSecAttrLabel as String] = "犀术IME 邮箱授权码"
        let status = SecItemAdd(item as CFDictionary, nil)
        guard status == errSecSuccess else { throw MailError.server("无法写入钥匙串（\(status)）") }
    }

    static func load(account: UUID) -> String? {
        let query: [String: Any] = [kSecClass as String: kSecClassGenericPassword,
                                    kSecAttrService as String: service,
                                    kSecAttrAccount as String: account.uuidString,
                                    kSecReturnData as String: true,
                                    kSecMatchLimit as String: kSecMatchLimitOne]
        var result: AnyObject?
        guard SecItemCopyMatching(query as CFDictionary, &result) == errSecSuccess,
              let data = result as? Data else { return nil }
        return String(data: data, encoding: .utf8)
    }

    static func delete(account: UUID) {
        SecItemDelete([kSecClass as String: kSecClassGenericPassword,
                       kSecAttrService as String: service,
                       kSecAttrAccount as String: account.uuidString] as CFDictionary)
    }
}

// MARK: - IMAP operations (stateless, one short connection per call)

enum MailIMAPOperations {
    static let recentLimit = 50
    static let bodyLimit = 2 * 1_048_576

    static func summaries(account: MailAccount, envelopes: [IMAPEnvelope]) -> [MailMessageSummary] {
        envelopes.map { envelope in
            let header = MailMIME.parseHeader(envelope.header)
            let from = MailMIME.displayName(header.value("From") ?? "")
            let type = MailMIME.contentType(header).type
            return MailMessageSummary(
                accountID: account.id, uid: envelope.uid,
                fromName: from.name, fromAddress: from.address,
                to: MailMIME.decodeWords(header.value("To") ?? ""),
                subject: MailMIME.decodeWords(header.value("Subject") ?? "").trimmingCharacters(in: .whitespacesAndNewlines),
                date: MailMIME.parseDate(header.value("Date")) ?? envelope.internalDate ?? Date(timeIntervalSince1970: 0),
                size: envelope.size,
                seen: envelope.flags.contains { $0.caseInsensitiveCompare("\\Seen") == .orderedSame },
                hasAttachments: type == "multipart/mixed",
                messageID: header.value("Message-ID")?.trimmingCharacters(in: .whitespaces),
                references: header.value("References"),
                replyTo: header.value("Reply-To").map(MailMIME.decodeWords))
        }
    }

    static func open(_ account: MailAccount, password: String, timeout: TimeInterval = 30) async throws -> IMAPSession {
        let session = IMAPSession(host: account.imapHost, port: account.imapPort, timeout: timeout)
        try await session.connect()
        try await session.login(user: account.address, password: password)
        return session
    }

    static func fetchInbox(_ account: MailAccount, password: String, limit: Int = recentLimit) async throws
        -> (status: IMAPMailboxStatus, messages: [MailMessageSummary]) {
        let session = try await open(account, password: password)
        let status = try await session.select("INBOX", readOnly: true)
        let envelopes = try await session.fetchRecentHeaders(limit: limit)
        await session.logout()
        return (status, summaries(account: account, envelopes: envelopes))
    }

    static func fetchBody(_ account: MailAccount, password: String, uid: UInt32, markSeen: Bool) async throws -> MailMessageBody {
        let session = try await open(account, password: password)
        try await session.select("INBOX", readOnly: !markSeen)
        let fetched = try await session.fetchBody(uid: uid, maximumBytes: bodyLimit)
        if markSeen { try? await session.markSeen(uid: uid) }
        await session.logout()
        let decoded = MailMIME.decodeMessage(fetched.data)
        return MailMessageBody(text: decoded.text, attachments: decoded.attachments,
                               truncated: fetched.truncated, wasHTML: decoded.wasHTML)
    }
}

// MARK: - Sending

struct MailSendResult: Equatable {
    /// Where the copy went, or nil when the provider files sent mail itself or APPEND failed.
    var sentCopyFolder: String?
    var providerFilesCopy: Bool
    var copyError: String?
}

enum MailSMTPOperations {
    /// Providers whose SMTP server already files a copy in Sent; appending would duplicate it.
    static let providersThatFileSentMail: Set<String> = ["gmail"]

    static func send(_ message: MailOutgoing, account: MailAccount, password: String, timeout: TimeInterval = 30) async throws -> MailSendResult {
        guard !account.smtpHost.isEmpty else { throw MailError.server("这个账户没有 SMTP 服务器，请在账户页点「重新授权」并填写 SMTP 服务器") }
        let smtp = SMTPSession(host: account.smtpHost, port: account.smtpPort, timeout: timeout)
        try await smtp.connect()
        try await smtp.login(user: account.address, password: password)
        try await smtp.send(message)
        await smtp.quit()
        if let provider = account.providerID, providersThatFileSentMail.contains(provider) {
            return MailSendResult(sentCopyFolder: nil, providerFilesCopy: true, copyError: nil)
        }
        // The message is already sent; failing to file a copy must not look like a failed send.
        do {
            let session = try await MailIMAPOperations.open(account, password: password, timeout: timeout)
            let folder = IMAPSession.sentMailbox(in: try await session.listMailboxes())
            if let folder { try await session.append(message.rfc822(), to: folder) }
            await session.logout()
            return MailSendResult(sentCopyFolder: folder, providerFilesCopy: false,
                                  copyError: folder == nil ? "没有找到「已发送」文件夹" : nil)
        } catch {
            return MailSendResult(sentCopyFolder: nil, providerFilesCopy: false,
                                  copyError: (error as? LocalizedError)?.errorDescription ?? error.localizedDescription)
        }
    }

    /// `imap.example.com` → `smtp.example.com` for accounts with a hand-entered IMAP host.
    static func guessedHost(fromIMAP host: String) -> String {
        host.lowercased().hasPrefix("imap.") ? "smtp." + host.dropFirst(5) : ""
    }
}

// MARK: - Store

extension Notification.Name {
    static let mailStoreDidChange = Notification.Name("org.scholay.rimes.mail.storeDidChange")
}

/// Accounts and a bounded local cache of recent INBOX headers and opened bodies.
/// Passwords live only in the Keychain.
@MainActor
final class MailStore {
    static let shared = MailStore()
    static let retainedMessages = 200

    let rootURL: URL
    private(set) var accounts: [MailAccount] = []
    private(set) var caches: [UUID: MailAccountCache] = [:]
    private(set) var syncing: Set<UUID> = []
    private var loadingBodies: Set<String> = []
    var passwordProvider: (UUID) -> String? = MailKeychain.load(account:)

    init(rootURL: URL = MailStore.defaultRootURL()) {
        self.rootURL = rootURL
        load()
    }

    nonisolated static func defaultRootURL(environment: [String: String] = ProcessInfo.processInfo.environment,
                               homeDirectory: URL = FileManager.default.homeDirectoryForCurrentUser) -> URL {
        let userRoot: URL
        if let override = environment["RIMEBUFFER_USER_DIR"], !override.isEmpty {
            userRoot = URL(fileURLWithPath: override, isDirectory: true)
        } else {
            userRoot = homeDirectory.appendingPathComponent("Library/\(RimesPaths.directoryName)", isDirectory: true)
        }
        return userRoot.appendingPathComponent("mail", isDirectory: true)
    }

    private static let decoder: JSONDecoder = { let d = JSONDecoder(); d.dateDecodingStrategy = .secondsSince1970; return d }()

    private var accountsURL: URL { rootURL.appendingPathComponent("accounts.json") }
    private func cacheURL(_ id: UUID) -> URL { rootURL.appendingPathComponent("cache/\(id.uuidString).json") }

    private func load() {
        if let data = try? Data(contentsOf: accountsURL),
           let decoded = try? JSONDecoder().decode([MailAccount].self, from: data) { accounts = decoded }
        for account in accounts {
            if let data = try? Data(contentsOf: cacheURL(account.id)),
               let cache = try? Self.decoder.decode(MailAccountCache.self, from: data) { caches[account.id] = cache }
        }
    }

    private func ensureDirectories() throws {
        try FileManager.default.createDirectory(at: rootURL.appendingPathComponent("cache"), withIntermediateDirectories: true,
                                                attributes: [.posixPermissions: 0o700])
        try? FileManager.default.setAttributes([.posixPermissions: 0o700], ofItemAtPath: rootURL.path)
    }

    private func saveAccounts() throws {
        try ensureDirectories()
        let encoder = JSONEncoder(); encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        try encoder.encode(accounts).write(to: accountsURL, options: [.atomic])
    }

    private func saveCache(_ id: UUID) {
        guard let cache = caches[id] else { return }
        try? ensureDirectories()
        let encoder = JSONEncoder(); encoder.dateEncodingStrategy = .secondsSince1970
        if let data = try? encoder.encode(cache) { try? data.write(to: cacheURL(id), options: [.atomic]) }
    }

    private func changed() { NotificationCenter.default.post(name: .mailStoreDidChange, object: self) }

    // MARK: Accounts

    /// Verifies the credentials by logging in and selecting INBOX before saving anything.
    func addAccount(address rawAddress: String, password: String, imapHost: String? = nil, smtpHost: String? = nil) async throws -> MailAccount {
        let address = rawAddress.trimmingCharacters(in: .whitespacesAndNewlines)
        let preset = await MailDomainDetector.preset(for: address)
        // Re-authorizing keeps the servers the account already uses unless new
        // ones are typed, so a hand-configured account survives a new code.
        let existing = accounts.first(where: { $0.address.caseInsensitiveCompare(address) == .orderedSame })
        func filled(_ value: String?) -> String? {
            let trimmed = value?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
            return trimmed.isEmpty ? nil : trimmed
        }
        guard address.contains("@"), let host = filled(imapHost) ?? preset?.imapHost ?? filled(existing?.imapHost) else {
            throw MailError.server("无法识别这个邮箱的服务器，请填写 IMAP 服务器地址。")
        }
        var account = MailAccount(id: UUID(), address: address, providerID: preset?.id,
                                  imapHost: host, imapPort: 993,
                                  smtpHost: filled(smtpHost) ?? preset?.smtpHost ?? filled(existing?.smtpHost)
                                      ?? MailSMTPOperations.guessedHost(fromIMAP: host), smtpPort: 465)
        if let existing { account.id = existing.id }
        let result = try await MailIMAPOperations.fetchInbox(account, password: password)
        try MailKeychain.save(password, account: account.id)
        accounts.removeAll { $0.id == account.id }
        accounts.append(account)
        try saveAccounts()
        apply(result, to: account)
        return account
    }

    func removeAccount(_ id: UUID) {
        accounts.removeAll { $0.id == id }
        caches[id] = nil
        MailKeychain.delete(account: id)
        try? FileManager.default.removeItem(at: cacheURL(id))
        try? saveAccounts()
        changed()
    }

    // MARK: Sync

    func refreshAll(automatic: Bool = false) {
        for account in accounts where !(automatic && caches[account.id]?.authRejected == true) { refresh(account.id) }
    }

    func refresh(_ id: UUID) {
        guard let account = accounts.first(where: { $0.id == id }), !syncing.contains(id) else { return }
        guard let password = passwordProvider(id) else { recordError(MailError.missingPassword, for: id); return }
        syncing.insert(id); changed()
        Task { @MainActor in
            defer { syncing.remove(id); changed() }
            do {
                let result = try await MailIMAPOperations.fetchInbox(account, password: password)
                guard accounts.contains(where: { $0.id == id }) else { return }
                apply(result, to: account)
            } catch {
                recordError(error, for: id)
            }
        }
    }

    private func apply(_ result: (status: IMAPMailboxStatus, messages: [MailMessageSummary]), to account: MailAccount) {
        var cache = caches[account.id] ?? MailAccountCache()
        if cache.uidValidity != result.status.uidValidity {
            // UIDs from an older UIDVALIDITY no longer identify the same messages.
            cache.messages = []; cache.bodies = [:]
            cache.uidValidity = result.status.uidValidity
        }
        var byUID = Dictionary(cache.messages.map { ($0.uid, $0) }, uniquingKeysWith: { _, new in new })
        for message in result.messages { byUID[message.uid] = message }
        cache.messages = byUID.values.sorted { $0.date > $1.date || ($0.date == $1.date && $0.uid > $1.uid) }
        if cache.messages.count > Self.retainedMessages { cache.messages = Array(cache.messages.prefix(Self.retainedMessages)) }
        let kept = Set(cache.messages.map { String($0.uid) })
        cache.bodies = cache.bodies.filter { kept.contains($0.key) }
        cache.lastSync = Date()
        cache.lastError = nil
        cache.authRejected = nil
        caches[account.id] = cache
        saveCache(account.id)
        changed()
    }

    private func recordError(_ error: Error, for id: UUID) {
        var cache = caches[id] ?? MailAccountCache()
        cache.lastError = (error as? LocalizedError)?.errorDescription ?? error.localizedDescription
        if case MailError.authentication = error { cache.authRejected = true }
        caches[id] = cache
        saveCache(id)
        changed()
    }

    // MARK: Messages

    var allMessages: [MailMessageSummary] {
        caches.values.flatMap(\.messages).sorted { $0.date > $1.date }
    }

    var unreadCount: Int { caches.values.reduce(0) { $0 + $1.messages.filter { !$0.seen }.count } }

    func account(_ id: UUID) -> MailAccount? { accounts.first { $0.id == id } }

    func body(for message: MailMessageSummary) -> MailMessageBody? {
        caches[message.accountID]?.bodies[String(message.uid)]
    }

    func isLoadingBody(_ message: MailMessageSummary) -> Bool { loadingBodies.contains(message.id) }

    /// Sends only when the user pressed 发送; nothing is retried in the background.
    func send(_ message: MailOutgoing, from accountID: UUID) async throws -> MailSendResult {
        guard let account = account(accountID) else { throw MailError.server("发件账户已被移除") }
        guard let password = passwordProvider(account.id) else { throw MailError.missingPassword }
        let result = try await MailSMTPOperations.send(message, account: account, password: password)
        let recipientCount = message.recipients.count
        IMELog.write("mail sent provider=\(account.providerID ?? "custom") recipients=\(recipientCount) copy=\(result.sentCopyFolder != nil || result.providerFilesCopy)")
        return result
    }

    func loadBody(_ message: MailMessageSummary, completion: @escaping (Result<MailMessageBody, Error>) -> Void) {
        if let body = body(for: message) { completion(.success(body)); return }
        guard let account = account(message.accountID) else { return }
        guard let password = passwordProvider(account.id) else { completion(.failure(MailError.missingPassword)); return }
        guard !loadingBodies.contains(message.id) else { return }
        loadingBodies.insert(message.id)
        Task { @MainActor in
            defer { loadingBodies.remove(message.id) }
            do {
                let body = try await MailIMAPOperations.fetchBody(account, password: password, uid: message.uid, markSeen: !message.seen)
                guard var cache = caches[account.id] else { return }
                cache.bodies[String(message.uid)] = body
                if let index = cache.messages.firstIndex(where: { $0.uid == message.uid }) { cache.messages[index].seen = true }
                caches[account.id] = cache
                saveCache(account.id)
                changed()
                completion(.success(body))
            } catch {
                completion(.failure(error))
            }
        }
    }
}
