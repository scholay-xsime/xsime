import Cocoa

/// `RimeBuffer mail-receive-probe <address> [imap-host] [--show]`
/// Logs in with an authorization code read without echo (or RIMES_MAIL_PASSWORD),
/// reads INBOX headers and decodes the newest body. Saves nothing. Subjects are
/// printed only with --show, so the default output carries no mail content.
enum MailReceiveProbe {
    static func run(arguments: [String]) -> Int32 {
        let positional = arguments.filter { !$0.hasPrefix("--") }
        let show = arguments.contains("--show")
        guard let address = positional.first else {
            print("用法: RimeBuffer mail-receive-probe <邮箱地址> [IMAP服务器] [--show]"); return 2
        }
        let semaphore = DispatchSemaphore(value: 0)
        var detected: MailProviderPreset?
        Task.detached { detected = await MailDomainDetector.preset(for: address); semaphore.signal() }
        semaphore.wait()
        let preset = detected
        if let preset, MailProviderPreset.match(address: address) == nil { print("按 MX 记录识别为：\(preset.name)") }
        guard let host = positional.dropFirst().first ?? preset?.imapHost else { print("未知邮箱域名，请给出 IMAP 服务器"); return 2 }
        var password = ProcessInfo.processInfo.environment["RIMES_MAIL_PASSWORD"] ?? ""
        if password.isEmpty {
            if let preset { print(preset.passwordHelp) }
            guard let raw = getpass("\(address) 的 IMAP 授权码（输入不显示）: ") else { return 2 }
            password = String(cString: raw).replacingOccurrences(of: " ", with: "")
        }
        let account = MailAccount(id: UUID(), address: address, providerID: preset?.id, imapHost: host, imapPort: 993,
                                  smtpHost: preset?.smtpHost ?? "", smtpPort: 465)
        if let proxy = MailSystemProxy.current() { print("系统代理: \(proxy.kind) \(proxy.host):\(proxy.port)") } else { print("系统代理: 无（直连）") }
        print("连接 \(host):993 …")
        var code: Int32 = 1
        Task.detached {
            defer { semaphore.signal() }
            do {
                let started = Date()
                let session = try await MailIMAPOperations.open(account, password: password)
                print("✓ 登录成功（\(String(format: "%.1f", Date().timeIntervalSince(started))) 秒），ID 扩展: \(session.capabilities.contains("ID") ? "有" : "无")")
                let status = try await session.select("INBOX", readOnly: true)
                print("✓ 收件箱共 \(status.exists) 封，UIDVALIDITY \(status.uidValidity)")
                let envelopes = try await session.fetchRecentHeaders(limit: 20)
                let messages = MailIMAPOperations.summaries(account: account, envelopes: envelopes).sorted { $0.date > $1.date }
                let undecoded = messages.filter { $0.subject.contains("=?") || $0.fromName.contains("=?") }.count
                print("✓ 读取最近 \(messages.count) 封邮件头，未读 \(messages.filter { !$0.seen }.count) 封，主题未解码 \(undecoded) 封")
                let formatter = DateFormatter(); formatter.dateFormat = "yyyy-MM-dd HH:mm"
                for message in messages.prefix(show ? 10 : 0) {
                    print("  \(formatter.string(from: message.date))  \(message.fromName.prefix(20))  \(message.subject.prefix(50))")
                }
                if let newest = messages.first {
                    let body = try await session.fetchBody(uid: newest.uid, maximumBytes: MailIMAPOperations.bodyLimit)
                    let decoded = MailMIME.decodeMessage(body.data)
                    print("✓ 最新一封（\(formatter.string(from: newest.date))）正文解码 \(decoded.text.count) 字\(decoded.wasHTML ? "（由 HTML 转出）" : "")，附件 \(decoded.attachments.count) 个\(body.truncated ? "，正文已截断" : "")")
                    if show { print(String(decoded.text.prefix(300))) }
                }
                await session.logout()
                code = 0
            } catch {
                print("✗ \((error as? LocalizedError)?.errorDescription ?? "\(error)")")
            }
        }
        semaphore.wait()
        return code
    }
}

/// `RimeBuffer mail-send-probe <address> [--to <address>] [--smtp <host>] [--imap <host>]`
/// Sends one test message (to yourself by default) with the same code as IMAP,
/// files the copy in Sent like the workspace does, then checks that the message
/// arrived and that Sent holds exactly one copy. Saves nothing locally.
enum MailSendProbe {
    static func run(arguments: [String]) -> Int32 {
        func option(_ name: String) -> String? {
            guard let index = arguments.firstIndex(of: name), index + 1 < arguments.count else { return nil }
            return arguments[index + 1]
        }
        let optionValues = Set(["--to", "--smtp", "--imap"].compactMap(option))
        guard let address = arguments.first(where: { !$0.hasPrefix("--") && !optionValues.contains($0) }) else {
            print("用法: RimeBuffer mail-send-probe <邮箱地址> [--to 收件人] [--smtp SMTP服务器] [--imap IMAP服务器]"); return 2
        }
        let recipient = option("--to") ?? address
        let semaphore = DispatchSemaphore(value: 0)
        var detected: MailProviderPreset?
        Task.detached { detected = await MailDomainDetector.preset(for: address); semaphore.signal() }
        semaphore.wait()
        let preset = detected
        guard let imapHost = option("--imap") ?? preset?.imapHost else { print("未知邮箱域名，请用 --imap 和 --smtp 给出服务器"); return 2 }
        let smtpHost = option("--smtp") ?? preset?.smtpHost ?? MailSMTPOperations.guessedHost(fromIMAP: imapHost)
        var password = ProcessInfo.processInfo.environment["RIMES_MAIL_PASSWORD"] ?? ""
        if password.isEmpty {
            if let preset { print(preset.passwordHelp) }
            guard let raw = getpass("\(address) 的授权码（输入不显示）: ") else { return 2 }
            password = String(cString: raw).replacingOccurrences(of: " ", with: "")
        }
        let account = MailAccount(id: UUID(), address: address, providerID: preset?.id, imapHost: imapHost, imapPort: 993,
                                  smtpHost: smtpHost, smtpPort: 465)
        let stamp = DateFormatter(); stamp.dateFormat = "MM-dd HH:mm:ss"
        let subject = "XSIME 发信测试 \(stamp.string(from: Date())) 中文主题"
        let message = MailOutgoing(fromAddress: address, fromName: "犀术 测试", to: [recipient], subject: subject,
                                   body: "这是犀术IME 邮箱的发信测试。\n第二行：English, 标点，。！\n.以点开头的一行\n— XSIME",
                                   messageID: MailOutgoing.newMessageID(domain: address.split(separator: "@").last.map(String.init)))
        print("SMTP \(smtpHost):465 → \(recipient) …")
        var code: Int32 = 1
        Task.detached {
            defer { semaphore.signal() }
            do {
                let started = Date()
                let result = try await MailSMTPOperations.send(message, account: account, password: password)
                print("✓ 已发送（\(String(format: "%.1f", Date().timeIntervalSince(started))) 秒）")
                if result.providerFilesCopy { print("✓ 服务商自动存入「已发送」，未追加副本") }
                else if let folder = result.sentCopyFolder { print("✓ 副本已存入「\(MailIMAPUTF7.decode(folder))」") }
                else { print("✗ 副本未存入：\(result.copyError ?? "未知")") }
                guard recipient.caseInsensitiveCompare(address) == .orderedSame else { code = 0; return }
                let session = try await MailIMAPOperations.open(account, password: password)
                var arrived = false
                for attempt in 0..<12 where !arrived {
                    if attempt > 0 { try await Task.sleep(nanoseconds: 5_000_000_000) }
                    try await session.select("INBOX", readOnly: true)
                    let recent = MailIMAPOperations.summaries(account: account, envelopes: try await session.fetchRecentHeaders(limit: 10))
                    if let hit = recent.first(where: { $0.subject == subject }) {
                        arrived = true
                        let body = MailMIME.decodeMessage(try await session.fetchBody(uid: hit.uid, maximumBytes: 65536).data)
                        let intact = body.text.contains("第二行：English, 标点，。！") && body.text.contains("\n.以点开头的一行")
                        print("✓ 收件箱收到，主题\(hit.subject == subject ? "完整" : "不符")，正文\(intact ? "完整" : "有误")，发件人显示为「\(hit.fromName)」")
                    }
                }
                if !arrived { print("✗ 60 秒内收件箱没有收到") }
                var sentCopies = -1
                if let folder = IMAPSession.sentMailbox(in: try await session.listMailboxes()) {
                    try await session.select(folder, readOnly: true)
                    let sent = MailIMAPOperations.summaries(account: account, envelopes: try await session.fetchRecentHeaders(limit: 10))
                    sentCopies = sent.filter { $0.subject == subject }.count
                    print("\(sentCopies == 1 ? "✓" : "✗") 「已发送」里有 \(sentCopies) 份")
                }
                await session.logout()
                code = arrived && sentCopies == 1 ? 0 : 1
            } catch {
                print("✗ \((error as? LocalizedError)?.errorDescription ?? "\(error)")")
            }
        }
        semaphore.wait()
        return code
    }
}

/// IMAP modified UTF-7 (RFC 3501 §5.1.3) for folder names in probe output.
enum MailIMAPUTF7 {
    static func decode(_ name: String) -> String {
        var result = ""
        var rest = Substring(name)
        while let amp = rest.firstIndex(of: "&") {
            result += rest[..<amp]
            rest = rest[rest.index(after: amp)...]
            guard let dash = rest.firstIndex(of: "-") else { result += "&" + rest; return result }
            let chunk = rest[..<dash]
            rest = rest[rest.index(after: dash)...]
            if chunk.isEmpty { result += "&"; continue }
            var base64 = chunk.replacingOccurrences(of: ",", with: "/")
            while base64.count % 4 != 0 { base64 += "=" }
            if let data = Data(base64Encoded: base64), let text = String(data: data, encoding: .utf16BigEndian) { result += text }
            else { result += "&" + chunk + "-" }
        }
        return result + rest
    }
}

enum MailMIMESmoke {
    static func run() -> Bool {
        var failures: [String] = []
        func expect(_ condition: Bool, _ name: String) { if !condition { failures.append(name) } }

        expect(MailMIME.decodeWords("=?UTF-8?B?5L2g5aW9?=") == "你好", "rfc2047 base64 utf8")
        expect(MailMIME.decodeWords("=?gb2312?B?xOO6ww==?=") == "你好", "rfc2047 gb2312")
        expect(MailMIME.decodeWords("=?utf-8?Q?Hello_=E4=B8=96?= =?utf-8?Q?=E7=95=8C?=") == "Hello 世界", "rfc2047 q adjacent")
        expect(MailMIME.decodeWords("Re: =?UTF-8?B?5L2g5aW9?= ok") == "Re: 你好 ok", "rfc2047 mixed")
        let name = MailMIME.displayName("=?UTF-8?B?5byg5LiJ?= <zhang@example.com>")
        expect(name.name == "张三" && name.address == "zhang@example.com", "display name")
        expect(MailMIME.parseDate("Tue, 15 Dec 2026 10:20:30 +0800 (CST)") != nil, "date with comment")
        expect(MailMIME.parseDate("15-Dec-2026 10:20:30 +0000") != nil, "internaldate")
        let params = MailMIME.parseParameters("attachment; filename*=UTF-8''%E6%8A%A5%E5%91%8A.pdf")
        expect(params.main == "attachment" && params.parameters["filename"] == "报告.pdf", "rfc2231 filename")

        let gbBody = Data([0xC4, 0xE3, 0xBA, 0xC3, 0xA3, 0xAC, 0xCA, 0xC0, 0xBD, 0xE7]) // 你好，世界 (GBK)
        let mixed = """
        From: =?UTF-8?B?5byg5LiJ?= <zhang@example.com>\r
        Subject: =?UTF-8?B?5rWL6K+V?=\r
        Content-Type: multipart/mixed; boundary="outer"\r
        \r
        preamble\r
        --outer\r
        Content-Type: multipart/alternative; boundary=inner\r
        \r
        --inner\r
        Content-Type: text/plain; charset=gbk\r
        Content-Transfer-Encoding: base64\r
        \r
        \(gbBody.base64EncodedString())\r
        --inner\r
        Content-Type: text/html; charset=utf-8\r
        \r
        <p>ignored</p>\r
        --inner--\r
        --outer\r
        Content-Type: application/pdf; name="a.pdf"\r
        Content-Disposition: attachment; filename="=?UTF-8?B?5oql5ZGKLnBkZg==?="\r
        Content-Transfer-Encoding: base64\r
        \r
        JVBERi0=\r
        --outer--\r
        """
        let decoded = MailMIME.decodeMessage(Data(mixed.utf8))
        expect(decoded.text == "你好，世界", "multipart gbk plain: \(decoded.text)")
        expect(decoded.attachments == ["报告.pdf"], "attachment name: \(decoded.attachments)")
        expect(!decoded.wasHTML, "prefers plain")

        let html = """
        Content-Type: text/html; charset=utf-8\r
        Content-Transfer-Encoding: quoted-printable\r
        \r
        <html><head><style>p{color:red}</style></head><body><p>=E9=AA=8C=E8=AF=81=E7=A0=81&nbsp;123456</p><br>=\r
        second&amp;line<script>alert(1)</script></body></html>\r
        """
        let htmlDecoded = MailMIME.decodeMessage(Data(html.utf8))
        expect(htmlDecoded.wasHTML && htmlDecoded.text == "验证码 123456\n\nsecond&line", "html to text: \(htmlDecoded.text.debugDescription)")

        // A truncated partial fetch must still yield the text it has.
        let truncated = "Content-Type: multipart/mixed; boundary=b\r\n\r\n--b\r\nContent-Type: text/plain; charset=utf-8\r\n\r\nhello partial"
        expect(MailMIME.decodeMessage(Data(truncated.utf8)).text == "hello partial", "truncated multipart")

        let literal = "Subject: =?UTF-8?B?5rWL6K+V?=\r\n\r\n"
        let fetch = Data("* 3 FETCH (UID 42 FLAGS (\\Seen \\Answered) INTERNALDATE \"15-Dec-2026 10:20:30 +0000\" RFC822.SIZE 1234 BODY[HEADER.FIELDS (FROM SUBJECT)] {\(literal.utf8.count)}\r\n\(literal))\r\n".utf8)
        let envelope = IMAPSession.envelope(fetch)
        expect(envelope?.uid == 42 && envelope?.size == 1234 && envelope?.flags.contains("\\Seen") == true, "fetch envelope")
        expect(envelope.map { MailMIME.decodeWords(MailMIME.parseHeader($0.header).value("Subject") ?? "") } == "测试", "fetch header literal")
        expect(IMAPSession.trailingLiteralLength(Data("* 1 FETCH (BODY[] {120}\r\n".utf8)) == 120, "literal length")
        expect(IMAPSession.quote("a\"b\\c") == "\"a\\\"b\\\\c\"", "quote")
        expect(MailProviderPreset.match(mxHosts: ["mxw.mxhichina.com."])?.id == "aliyun-qiye", "mx aliyun enterprise")
        expect(MailProviderPreset.match(mxHosts: ["mxbiz1.qq.com", "mx1.exmail.qq.com"])?.id == "exmail", "mx exmail")
        expect(MailProviderPreset.match(mxHosts: ["aspmx.l.google.com"])?.id == "gmail", "mx workspace")
        expect(MailProviderPreset.match(mxHosts: ["notgoogle.com"]) == nil, "mx suffix boundary")
        var wireName: [UInt8] = []
        for label in ["mxw", "mxhichina", "com"] {
            wireName.append(UInt8(label.utf8.count))
            wireName.append(contentsOf: Array(label.utf8))
        }
        wireName.append(0)
        expect(MailDomainDetector.decodeName(wireName) == "mxw.mxhichina.com", "dns name")

        // Sending direction
        expect(MailMIME.encodeWords("Weekly notes") == "Weekly notes", "encode ascii untouched")
        expect(MailMIME.decodeWords(MailMIME.encodeWords("周五例会改到下午三点，请大家准时参加，谢谢配合以及其他很长的说明")) == "周五例会改到下午三点，请大家准时参加，谢谢配合以及其他很长的说明", "encode words round trip")
        expect(MailMIME.encodeWords(String(repeating: "长", count: 60)).components(separatedBy: "\r\n ").allSatisfy { $0.count <= 75 }, "encoded word length")
        expect(MailMIME.encodeAddress(name: "张三", address: "z@example.com") == "=?UTF-8?B?5byg5LiJ?= <z@example.com>", "encode display name")
        expect(MailMIME.encodeAddress(name: "Ann Lee", address: "a@example.com") == "\"Ann Lee\" <a@example.com>", "quote ascii name")
        expect(MailOutgoing.parseAddresses("a@b.cn, 张三 <c@d.com>；e@f.org") == ["a@b.cn", "c@d.com", "e@f.org"], "parse recipients")
        expect(MailOutgoing.isValidAddress("x@y.cn") && !MailOutgoing.isValidAddress("x@y") && !MailOutgoing.isValidAddress("a b@c.cn"), "validate address")
        let stuffed = String(decoding: MailMIME.dotStuffed(Data("A\r\n.B\r\n".utf8)), as: UTF8.self)
        expect(stuffed == "A\r\n..B\r\n.\r\n", "dot stuffing")
        let outgoing = MailOutgoing(fromAddress: "me@example.com", fromName: "我", to: ["you@example.com"], cc: ["c@example.com"],
                                    subject: "你好 world", body: "第一行\n.第二行", inReplyTo: "<a@x>", references: ["<a@x>"])
        let wire = outgoing.rfc822()
        let wireText = String(decoding: wire, as: UTF8.self)
        expect(wire.allSatisfy { $0 < 0x80 }, "outgoing is ascii")
        expect(!wireText.replacingOccurrences(of: "\r\n", with: "").contains("\n"), "outgoing crlf only")
        let reparsed = MailMIME.decodeMessage(wire)
        let reparsedHeader = MailMIME.parseHeader(MailMIME.splitHeaderAndBody(wire).header)
        expect(reparsed.text == "第一行\n.第二行", "outgoing body round trip")
        expect(MailMIME.decodeWords(reparsedHeader.value("Subject") ?? "") == "你好 world", "outgoing subject round trip")
        expect(reparsedHeader.value("In-Reply-To") == "<a@x>" && reparsedHeader.value("Cc") == "c@example.com", "outgoing threading headers")
        let replyAccount = MailAccount(id: UUID(), address: "me@qq.com", providerID: "qq", imapHost: "imap.qq.com", imapPort: 993, smtpHost: "smtp.qq.com", smtpPort: 465)
        let original = MailMessageSummary(accountID: replyAccount.id, uid: 1, fromName: "张三", fromAddress: "z@example.com", to: "me@qq.com",
                                          subject: "Re: 会议", date: Date(), size: 1, seen: true, hasAttachments: false,
                                          messageID: "<m2@x>", references: "<m1@x>", replyTo: "Team <team@example.com>")
        let reply = MailOutgoing.reply(to: original, body: MailMessageBody(text: "原文", attachments: [], truncated: false, wasHTML: false), from: replyAccount)
        expect(reply.subject == "Re: 会议" && reply.to == ["team@example.com"], "reply subject and reply-to")
        expect(reply.inReplyTo == "<m2@x>" && reply.references == ["<m1@x>", "<m2@x>"] && reply.body.hasSuffix("> 原文"), "reply threading and quote")
        expect(SMTPSession.parseLine("250-SIZE 100")! == (250, true, "SIZE 100") && SMTPSession.parseLine("235 ok")!.continues == false
               && SMTPSession.parseLine("hello") == nil, "smtp reply lines")
        let listed = [IMAPSession.listedMailbox(Data(#"* LIST (\HasNoChildren) "/" "INBOX""#.utf8)),
                      IMAPSession.listedMailbox(Data(#"* LIST (\HasNoChildren \Sent) "/" "&XfJT0ZAB-""#.utf8))].compactMap { $0 }
        expect(IMAPSession.sentMailbox(in: listed) == "&XfJT0ZAB-", "sent special-use")
        expect(IMAPSession.sentMailbox(in: [.init(name: "Sent Messages", flags: [])]) == "Sent Messages", "sent by name")
        expect(MailIMAPUTF7.decode("&XfJT0ZAB-") == "已发送", "modified utf-7")

        if failures.isEmpty { print("mail-mime-smoke: ok"); return true }
        failures.forEach { print("mail-mime-smoke FAIL: \($0)") }
        return false
    }
}

/// `RimeBuffer mail-workspace-render-smoke <dir>`: renders the 邮箱 workspace
/// from a synthetic cache (no network, no Keychain) to PNGs for review.
@MainActor
enum MailWorkspaceRenderSmoke {
    static func run(output: URL) -> Bool {
        do {
            let root = FileManager.default.temporaryDirectory.appendingPathComponent("xsime-mail-render-\(UUID())")
            defer { try? FileManager.default.removeItem(at: root) }
            let accounts = [
                MailAccount(id: UUID(), address: "sample@qq.com", providerID: "qq", imapHost: "imap.qq.com", imapPort: 993, smtpHost: "smtp.qq.com", smtpPort: 465),
                MailAccount(id: UUID(), address: "sample@gmail.com", providerID: "gmail", imapHost: "imap.gmail.com", imapPort: 993, smtpHost: "smtp.gmail.com", smtpPort: 465),
            ]
            try FileManager.default.createDirectory(at: root.appendingPathComponent("cache"), withIntermediateDirectories: true)
            try JSONEncoder().encode(accounts).write(to: root.appendingPathComponent("accounts.json"))
            let now = Date()
            let samples: [(Int, String, String, String, Bool)] = [
                (0, "公开测试", "test@example.com", "周五例会改到下午三点", false),
                (1, "GitHub", "noreply@github.com", "[scholay-xsime/xsime] New issue: 候选框位置", false),
                (0, "物流通知", "notice@example.cn", "您的包裹已到达驿站", true),
                (1, "Alice", "alice@example.org", "Re: draft of the proposal", true),
            ]
            let encoder = JSONEncoder(); encoder.dateEncodingStrategy = .secondsSince1970
            for (position, account) in accounts.enumerated() {
                var cache = MailAccountCache(uidValidity: 1, lastSync: now)
                // The second account shows a rejected login, as a provider that revoked its code.
                if position == 1 {
                    cache.lastError = MailError.authentication("LOGIN: NO LOGIN authentication error").errorDescription
                    cache.authRejected = true
                }
                for (offset, sample) in samples.enumerated() where sample.0 == position {
                    let message = MailMessageSummary(accountID: account.id, uid: UInt32(100 + offset), fromName: sample.1, fromAddress: sample.2,
                                                     to: account.address, subject: sample.3, date: now.addingTimeInterval(-Double([600, 4000, 90_000, 400_000][offset])),
                                                     size: 4000, seen: sample.4, hasAttachments: offset == 0)
                    cache.messages.append(message)
                    cache.bodies[String(message.uid)] = MailMessageBody(text: "大家好，\n\n这是一封公开的测试邮件，用来检查邮箱工作区的阅读排版。\n\n第二段：链接 https://example.com 会被识别。\n\n— 测试", attachments: offset == 0 ? ["议程.pdf"] : [], truncated: false, wasHTML: offset == 1)
                }
                try encoder.encode(cache).write(to: root.appendingPathComponent("cache/\(account.id.uuidString).json"))
            }
            let store = MailStore(rootURL: root)
            store.passwordProvider = { _ in nil }
            guard store.allMessages.count == 4, store.unreadCount == 2 else { print("mail render: fixture load failed"); return false }

            let app = NSApplication.shared
            app.setActivationPolicy(.accessory); app.finishLaunching()
            let workspace = MailboxMailWorkspace(store: store)
            let window = NSWindow(contentRect: NSRect(origin: .zero, size: NSSize(width: 900, height: 620)),
                                  styleMask: [.titled, .resizable], backing: .buffered, defer: false)
            window.isReleasedWhenClosed = false
            window.contentViewController = workspace
            window.setContentSize(NSSize(width: 900, height: 620))
            try FileManager.default.createDirectory(at: output, withIntermediateDirectories: true)
            func capture(_ name: String) throws {
                window.orderFront(nil)
                for _ in 0..<3 { RunLoop.current.run(until: Date().addingTimeInterval(0.15)); workspace.view.layoutSubtreeIfNeeded() }
                let view = workspace.view
                guard let rep = view.bitmapImageRepForCachingDisplay(in: view.bounds) else { throw MailError.server("bitmap") }
                view.cacheDisplay(in: view.bounds, to: rep)
                try rep.representation(using: .png, properties: [:])?.write(to: output.appendingPathComponent("\(name).png"))
            }
            for (name, appearance) in [("light", NSAppearance.Name.aqua), ("dark", .darkAqua)] {
                window.appearance = NSAppearance(named: appearance)
                workspace.debugSelect(nil)
                try capture("mail-\(name)-empty")
                workspace.debugSelect(store.allMessages.first?.id)
                try capture("mail-\(name)-reader")
                workspace.debugCompose(replyingTo: store.allMessages.first?.id)
                try capture("mail-\(name)-reply")
                workspace.debugShowSetup()
                try capture("mail-\(name)-setup")
                // Tall enough to show the account cards below the form.
                window.setContentSize(NSSize(width: 900, height: 1180))
                workspace.debugReauthorize(accounts[1].id)
                try capture("mail-\(name)-reauthorize")
                window.setContentSize(NSSize(width: 900, height: 620))
            }
            let emptyRoot = root.appendingPathComponent("onboarding")
            try FileManager.default.createDirectory(at: emptyRoot, withIntermediateDirectories: true)
            let onboarding = MailboxMailWorkspace(store: MailStore(rootURL: emptyRoot))
            window.contentViewController = onboarding
            window.setContentSize(NSSize(width: 900, height: 620))
            for (name, appearance) in [("light", NSAppearance.Name.aqua), ("dark", .darkAqua)] {
                window.appearance = NSAppearance(named: appearance)
                onboarding.refresh()
                window.orderFront(nil)
                for _ in 0..<3 { RunLoop.current.run(until: Date().addingTimeInterval(0.15)); onboarding.view.layoutSubtreeIfNeeded() }
                guard let rep = onboarding.view.bitmapImageRepForCachingDisplay(in: onboarding.view.bounds) else { throw MailError.server("bitmap") }
                onboarding.view.cacheDisplay(in: onboarding.view.bounds, to: rep)
                try rep.representation(using: .png, properties: [:])?.write(to: output.appendingPathComponent("mail-\(name)-onboarding.png"))
            }
            window.orderOut(nil)
            // A rejected code is not retried automatically; a manual refresh still tries it.
            var asked: [UUID] = []
            store.passwordProvider = { asked.append($0); return nil }
            store.refreshAll(automatic: true)
            guard asked == [accounts[0].id] else { print("mail render: automatic refresh retried a rejected code"); return false }
            asked = []
            store.refreshAll()
            guard Set(asked) == Set(accounts.map(\.id)) else { print("mail render: manual refresh skipped an account"); return false }
            print("mail-workspace-render-smoke: wrote \(output.path)")
            return true
        } catch {
            print("mail-workspace-render-smoke FAIL: \(error)")
            return false
        }
    }
}
