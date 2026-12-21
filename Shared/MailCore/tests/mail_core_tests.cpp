// MailCore unit tests: shared fixtures ported from the Swift mail-mime-smoke,
// plus scripted IMAP/SMTP conversations over a fake Transport.
#include "../charset.hpp"
#include "../compose.hpp"
#include "../mail_service.hpp"
#include "../mail_store.hpp"
#include "../mime.hpp"
#include "../providers.hpp"
#include "../text_util.hpp"
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <nlohmann/json.hpp>
#include <sstream>

using namespace rimes::mail;
using Json = nlohmann::json;

namespace {
int failures = 0;
int checks = 0;

void Expect(bool condition, const std::string& name) {
    ++checks;
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << name << "\n";
    }
}

template <typename A, typename B>
void ExpectEqual(const A& actual, const B& expected, const std::string& name) {
    ++checks;
    if (!(actual == expected)) {
        ++failures;
        std::ostringstream detail;
        detail << "FAIL: " << name << "\n  actual:   " << Json(actual).dump() << "\n  expected: " << Json(expected).dump();
        std::cerr << detail.str() << "\n";
    }
}

void ExpectThrows(ErrorKind kind, const std::function<void()>& body, const std::string& name) {
    ++checks;
    try {
        body();
    } catch (const MailError& error) {
        if (error.kind() == kind) return;
        std::cerr << "FAIL: " << name << " threw another kind: " << error.what() << "\n";
        ++failures;
        return;
    }
    std::cerr << "FAIL: " << name << " did not throw\n";
    ++failures;
}

/// A scripted server: `respond` receives each complete client line (without CRLF)
/// and returns bytes for the client to read. Literal payloads announced with
/// `{n}` and SMTP DATA bodies are collected instead of being treated as lines.
class FakeTransport : public Transport {
  public:
    std::function<std::string(const std::string&)> respond;
    std::string greeting;
    std::vector<std::string> lines;
    std::vector<std::string> payloads;
    std::string connected;
    bool smtp_data = false;
    bool closed = false;

    void Connect(const std::string& host, std::uint16_t port, std::chrono::milliseconds) override {
        connected = host + ":" + std::to_string(port);
        inbound_ += greeting;
    }
    std::size_t Read(char* data, std::size_t size) override {
        if (inbound_.empty()) throw MailError(ErrorKind::Timeout, "读取");
        // Deliver in small pieces to exercise buffering across reads.
        const std::size_t count = std::min<std::size_t>({size, inbound_.size(), 7});
        inbound_.copy(data, count);
        inbound_.erase(0, count);
        return count;
    }
    void Write(std::string_view data) override {
        pending_.append(data);
        while (true) {
            if (literal_ > 0) {
                if (pending_.size() < literal_) return;
                payloads.push_back(pending_.substr(0, literal_));
                pending_.erase(0, literal_);
                literal_ = 0;
                continue;
            }
            if (smtp_data) {
                const auto end = pending_.find("\r\n.\r\n");
                if (end == std::string::npos) return;
                payloads.push_back(pending_.substr(0, end + 5));
                pending_.erase(0, end + 5);
                smtp_data = false;
                inbound_ += respond("<DATA>");
                continue;
            }
            const auto newline = pending_.find("\r\n");
            if (newline == std::string::npos) return;
            const std::string line = pending_.substr(0, newline);
            pending_.erase(0, newline + 2);
            lines.push_back(line);
            inbound_ += respond(line);
            if (line.size() > 3 && line.back() == '}') {
                const auto open = line.rfind('{');
                literal_ = static_cast<std::size_t>(std::stoul(line.substr(open + 1, line.size() - open - 2)));
            }
        }
    }
    void Close() override { closed = true; }

  private:
    std::string inbound_;
    std::string pending_;
    std::size_t literal_ = 0;
};

std::string Tag(const std::string& line) { return line.substr(0, line.find(' ')); }
std::string Verb(const std::string& line) {
    const auto first = line.find(' ');
    if (first == std::string::npos) return "";
    const auto second = line.find(' ', first + 1);
    return line.substr(first + 1, second == std::string::npos ? std::string::npos : second - first - 1);
}

std::string HeaderLiteral(const std::string& header) {
    return "{" + std::to_string(header.size()) + "}\r\n" + header;
}

Json LoadFixtures(const char* path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        std::cerr << "cannot read " << path << "\n";
        std::exit(2);
    }
    std::ostringstream text;
    text << stream.rdbuf();
    return Json::parse(text.str());
}

void FixtureTests(const Json& fixtures) {
    Expect(fixtures.at("purpose") == "public-mail-core-fixtures", "fixture purpose");
    for (const auto& item : fixtures.at("words"))
        ExpectEqual(DecodeWords(item.at("input").get<std::string>()), item.at("expected").get<std::string>(), item.at("name"));
    for (const auto& item : fixtures.at("displayNames")) {
        const Address address = DisplayName(item.at("input").get<std::string>());
        ExpectEqual(address.name, item.at("displayName").get<std::string>(), item.at("name").get<std::string>() + " name");
        ExpectEqual(address.address, item.at("address").get<std::string>(), item.at("name").get<std::string>() + " address");
    }
    for (const auto& item : fixtures.at("dates")) {
        const auto parsed = ParseDate(item.at("input").get<std::string>());
        if (item.at("unix").is_null()) Expect(!parsed, item.at("name"));
        else ExpectEqual(parsed.value_or(-1), item.at("unix").get<std::int64_t>(), item.at("name"));
    }
    for (const auto& item : fixtures.at("parameters")) {
        const Parameters parsed = ParseParameters(item.at("input").get<std::string>());
        ExpectEqual(parsed.main, item.at("main").get<std::string>(), item.at("name").get<std::string>() + " main");
        for (const auto& [key, value] : item.at("values").items())
            ExpectEqual(parsed.Get(key).value_or("<missing>"), value.get<std::string>(), item.at("name").get<std::string>() + " " + key);
    }
    for (const auto& item : fixtures.at("messages")) {
        const Decoded decoded = DecodeMessage(item.at("raw").get<std::string>());
        const std::string name = item.at("name");
        ExpectEqual(decoded.text, item.at("text").get<std::string>(), name + " text");
        ExpectEqual(decoded.attachments, item.at("attachments").get<std::vector<std::string>>(), name + " attachments");
        ExpectEqual(decoded.was_html, item.at("wasHTML").get<bool>(), name + " wasHTML");
    }
    for (const auto& item : fixtures.at("fetch")) {
        const auto envelope = ImapSession::Envelope(item.at("response").get<std::string>());
        const std::string name = item.at("name");
        Expect(envelope.has_value(), name + " parsed");
        if (!envelope) continue;
        ExpectEqual(envelope->uid, item.at("uid").get<std::uint32_t>(), name + " uid");
        ExpectEqual(envelope->size, item.at("size").get<std::int64_t>(), name + " size");
        ExpectEqual(envelope->flags, item.at("flags").get<std::vector<std::string>>(), name + " flags");
        ExpectEqual(envelope->internal_date.value_or(-1), item.at("internalDate").get<std::int64_t>(), name + " internal date");
        ExpectEqual(DecodeWords(ParseHeader(envelope->header).Value("Subject").value_or("")),
                    item.at("subject").get<std::string>(), name + " header literal");
    }
    for (const auto& item : fixtures.at("literals")) {
        const auto length = ImapSession::TrailingLiteralLength(item.at("line").get<std::string>());
        if (item.at("length").is_null()) Expect(!length, item.at("name"));
        else ExpectEqual(length.value_or(0), item.at("length").get<std::size_t>(), item.at("name"));
    }
    for (const auto& item : fixtures.at("quote"))
        ExpectEqual(ImapSession::Quote(item.at("input").get<std::string>()), item.at("expected").get<std::string>(), item.at("name"));
    for (const auto& item : fixtures.at("mx")) {
        const auto preset = MatchMxHosts(item.at("hosts").get<std::vector<std::string>>());
        ExpectEqual(preset ? preset->id : std::string("null"), item.at("provider").is_null() ? std::string("null") : item.at("provider").get<std::string>(), item.at("name"));
    }
    for (const auto& item : fixtures.at("addresses")) {
        const auto preset = MatchAddress(item.at("address").get<std::string>());
        ExpectEqual(preset ? preset->id : std::string("null"), item.at("provider").is_null() ? std::string("null") : item.at("provider").get<std::string>(), item.at("name"));
    }
    for (const auto& item : fixtures.at("dnsNames")) {
        std::vector<std::uint8_t> wire;
        for (const auto& label : item.at("labels")) {
            const std::string text = label.get<std::string>();
            wire.push_back(static_cast<std::uint8_t>(text.size()));
            wire.insert(wire.end(), text.begin(), text.end());
        }
        wire.push_back(0);
        ExpectEqual(DecodeDnsName(wire).value_or(""), item.at("expected").get<std::string>(), item.at("name"));
    }
    for (const auto& item : fixtures.at("utf7"))
        ExpectEqual(ImapSession::DecodeModifiedUtf7(item.at("input").get<std::string>()), item.at("expected").get<std::string>(), item.at("name"));
}

void CharsetTests() {
    ExpectEqual(NormalizeCharset("\"GB2312\""), std::string("gb18030"), "gb2312 maps to gb18030");
    ExpectEqual(NormalizeCharset("US-ASCII"), std::string("utf-8"), "ascii is utf-8");
    ExpectEqual(DecodeText("caf\xE9", "iso-8859-1"), std::string("café"), "latin1 built in");
    Expect(!IsValidUtf8("\xC0\x80"), "overlong utf-8 rejected");
    ExpectEqual(LossyUtf8("a\xFFz"), std::string("a\xEF\xBF\xBDz"), "lossy replacement");
    // Raw GBK bytes in a header (no RFC 2047) decode through GB18030.
    const Header header = ParseHeader("Subject: \xC4\xE3\xBA\xC3\r\nX-Folded: one\r\n two\r\n");
    ExpectEqual(header.Value("subject").value_or(""), std::string("你好"), "raw gbk header");
    ExpectEqual(header.Value("X-Folded").value_or(""), std::string("one two"), "folded header");
    ExpectEqual(HtmlToText("<div>a<br/>b</div><ul><li>x</li></ul>&#x4F60;&#22909;&unknown;"),
                std::string("a\nb\n• x\n你好&unknown;"), "html structure and entities");
    ExpectEqual(NormalizeText("\r\n\r\nA  \r\n\r\n\r\n\xC2\xA0\r\nB\t\n\n"), std::string("A\n\nB"), "normalize text");
    const auto parts = SplitMultipart("x\r\n--b\r\none\r\n--bx\r\nstill one\r\n--b\r\ntwo\r\n--b--\r\n", "b");
    ExpectEqual(parts.size(), std::size_t(3), "delimiter prefix lines split like macOS");
}

void ComposeTests() {
    OutgoingMessage message;
    message.from = {"犀术 测试", "me@qq.com"};
    message.to = {{"张三", "zhang@example.com"}, {"", "li@example.org"}};
    message.cc = {{"O'Brien, Pat", "pat@example.net"}};
    message.bcc = {{"", "hidden@example.com"}};
    message.subject = std::string("回复：") + std::string(40, 'x') + "关于下周例会的安排和材料准备，请大家提前阅读并在周五前反馈意见";
    message.body = "第一行\n.以点开头的一行\n\nlast";
    message.date = 1797301230;
    message.utc_offset_minutes = 480;
    message.message_id = MakeMessageId("ABC-123", "me@qq.com");
    message.in_reply_to = "<orig@example.com>";
    message.references = {"<root@example.com>", "<orig@example.com>"};
    ExpectEqual(message.message_id, std::string("<abc-123@qq.com>"), "message id");
    const std::string raw = BuildMessage(message);
    Expect(raw.find("Bcc") == std::string::npos && raw.find("hidden@") == std::string::npos, "bcc not in header");
    Expect(raw.find("Date: Tue, 15 Dec 2026 10:20:30 +0800\r\n") != std::string::npos, "date header");
    Expect(raw.find("\"O'Brien, Pat\" <pat@example.net>") != std::string::npos, "quoted ascii display name");
    Expect(raw.find("In-Reply-To: <orig@example.com>\r\n") != std::string::npos, "in-reply-to header");
    Expect(raw.find("References: <root@example.com>\r\n <orig@example.com>\r\n") != std::string::npos, "references folded");
    // Every physical header line stays within 78 characters.
    const auto [head, body] = SplitHeaderAndBody(raw);
    std::size_t start = 0;
    while (start < head.size()) {
        auto end = head.find("\r\n", start);
        if (end == std::string::npos) end = head.size();
        Expect(end - start <= 78, "header line length: " + head.substr(start, end - start));
        start = end + 2;
    }
    const Header parsed = ParseHeader(head);
    ExpectEqual(DecodeWords(parsed.Value("Subject").value_or("")), message.subject, "subject round trip");
    ExpectEqual(DisplayName(parsed.Value("From").value_or("")).name, std::string("犀术 测试"), "from round trip");
    const auto to = ParseAddressList(parsed.Value("To").value_or(""));
    ExpectEqual(to.size(), std::size_t(2), "to list size");
    if (to.size() == 2) {
        ExpectEqual(to[0].name, std::string("张三"), "to[0] name");
        ExpectEqual(to[1].address, std::string("li@example.org"), "to[1] address");
    }
    ExpectEqual(ParseAddressList(parsed.Value("Cc").value_or("")).front().address, std::string("pat@example.net"),
                "comma inside quotes does not split");
    ExpectEqual(DecodeMessage(raw).text, std::string("第一行\n.以点开头的一行\n\nlast"), "body round trip");

    ExpectEqual(DotStuff("a\n.b\r\n..c\rend"), std::string("a\r\n..b\r\n...c\r\nend\r\n.\r\n"), "dot stuffing");
    ExpectEqual(DotStuff(".\r\n"), std::string("..\r\n.\r\n"), "lone dot stuffed");
    Expect(IsPlausibleAddress("a.b+c@sub.example.cn"), "plausible address");
    Expect(!IsPlausibleAddress("a@b") && !IsPlausibleAddress("a b@c.d") && !IsPlausibleAddress("<a@b.c>"), "implausible addresses");

    const Header original = ParseHeader(
        "From: =?UTF-8?B?5byg5LiJ?= <zhang@example.com>\r\nTo: me@qq.com, li@example.org\r\nCc: Pat <pat@example.net>, ME@qq.com\r\n"
        "Subject: =?UTF-8?B?5L2g5aW9?=\r\nDate: Tue, 15 Dec 2026 10:20:30 +0800\r\nMessage-ID: <m2@example.com>\r\n"
        "References: <m0@example.com> <m1@example.com>\r\n");
    const ReplyDraft reply = BuildReply(original, "第一段\n\n第二段", "me@qq.com", false);
    ExpectEqual(reply.to.size(), std::size_t(1), "reply to sender only");
    ExpectEqual(reply.subject, std::string("Re: 你好"), "reply subject");
    ExpectEqual(reply.in_reply_to, std::string("<m2@example.com>"), "reply in-reply-to");
    ExpectEqual(reply.references, std::vector<std::string>{"<m0@example.com>", "<m1@example.com>", "<m2@example.com>"}, "reply references");
    Expect(reply.body.find("张三 <zhang@example.com> 写道：\n> 第一段\n>\n> 第二段\n") != std::string::npos, "reply quote");
    const ReplyDraft all = BuildReply(original, "x", "me@qq.com", true);
    std::vector<std::string> cc;
    for (const auto& address : all.cc) cc.push_back(address.address);
    ExpectEqual(cc, std::vector<std::string>{"li@example.org", "pat@example.net"}, "reply all drops own address");
    ExpectEqual(BuildReply(ParseHeader("Subject: Re: hi\r\nFrom: a@b.cn\r\n"), "", "me@qq.com", false).subject,
                std::string("Re: hi"), "no double Re");
}

// An IMAP server that records the order of commands.
std::string ImapServer(const std::string& line, int& exists_fetches, bool netease) {
    if (line.empty()) return "";  // end of a literal-bearing command; handled below via APPEND tag
    const std::string tag = Tag(line);
    const std::string verb = Verb(line);
    if (verb == "LOGIN") return tag + (netease ? " OK LOGIN completed\r\n" : " OK [CAPABILITY IMAP4rev1 ID UIDPLUS] done\r\n");
    if (verb == "CAPABILITY") return "* CAPABILITY IMAP4rev1 ID XLIST\r\n" + tag + " OK done\r\n";
    if (verb == "ID") return "* ID (\"name\" \"Coremail Imap\")\r\n" + tag + " OK ID completed\r\n";
    if (verb == "EXAMINE" || verb == "SELECT")
        return "* 3 EXISTS\r\n* 0 RECENT\r\n* OK [UIDVALIDITY 1700000000] UIDs valid\r\n* OK [UIDNEXT 104] next\r\n" + tag +
               " OK [READ-ONLY] done\r\n";
    if (verb == "FETCH") {
        ++exists_fetches;
        std::string out;
        const char* subjects[] = {"=?UTF-8?B?5rWL6K+V?=", "plain subject", "=?gb2312?B?xOO6ww==?="};
        for (int i = 0; i < 3; ++i) {
            const std::string header = std::string("From: =?UTF-8?B?5byg5LiJ?= <zhang@example.com>\r\nSubject: ") + subjects[i] +
                                       "\r\nDate: Tue, 15 Dec 2026 1" + std::to_string(i) + ":00:00 +0800\r\n" +
                                       (i == 0 ? "Content-Type: multipart/mixed; boundary=x\r\n" : "") + "\r\n";
            out += "* " + std::to_string(i + 1) + " FETCH (UID " + std::to_string(101 + i) + " FLAGS (" +
                   (i == 1 ? "\\Seen" : "") + ") INTERNALDATE \"15-Dec-2026 10:20:30 +0000\" RFC822.SIZE 2048 " +
                   "BODY[HEADER.FIELDS (FROM TO CC SUBJECT DATE MESSAGE-ID CONTENT-TYPE)] " + HeaderLiteral(header) + ")\r\n";
        }
        return out + tag + " OK FETCH done\r\n";
    }
    if (verb == "UID") {
        if (line.find("UID FETCH 103") != std::string::npos) {
            const std::string message = "From: a@b.cn\r\nMessage-ID: <m3@b.cn>\r\nContent-Type: text/plain; charset=gbk\r\n"
                                        "Content-Transfer-Encoding: base64\r\n\r\nxOO6ww==\r\n";
            return "* 3 FETCH (UID 103 RFC822.SIZE 99999 BODY[]<0> " + HeaderLiteral(message) + ")\r\n" + tag + " OK done\r\n";
        }
        if (line.find("UID STORE 103 +FLAGS.SILENT (\\Seen)") != std::string::npos) return tag + " OK STORE done\r\n";
        if (line.find("UID SEARCH HEADER Message-ID") != std::string::npos) return "* SEARCH\r\n" + tag + " OK SEARCH done\r\n";
    }
    if (verb == "LIST")
        return "* LIST (\\HasNoChildren) \"/\" \"INBOX\"\r\n* LIST (\\HasNoChildren \\Sent) \"/\" \"&XfJT0ZAB-\"\r\n"
               "* LIST () \"/\" {5}\r\nDraft\r\n" + tag + " OK LIST done\r\n";
    if (verb == "APPEND") return "+ Ready for literal data\r\n";
    if (verb == "LOGOUT") return "* BYE logging out\r\n" + tag + " OK done\r\n";
    return tag + " BAD unexpected\r\n";
}

void ImapTests() {
    Account account;
    account.id = NewUuid();
    account.address = "me@163.com";
    account.provider_id = "163";
    account.imap_host = "imap.163.com";
    int fetches = 0;
    {
        FakeTransport transport;
        transport.greeting = "* OK Coremail System IMap Server Ready\r\n";
        transport.respond = [&](const std::string& line) { return ImapServer(line, fetches, true); };
        const InboxResult inbox = FetchInbox(account, "pa\"ss\\word", transport);
        ExpectEqual(transport.connected, std::string("imap.163.com:993"), "imap connects to 993");
        ExpectEqual(transport.lines.at(0), std::string("X1 LOGIN \"me@163.com\" \"pa\\\"ss\\\\word\""), "login quoting");
        std::vector<std::string> verbs;
        for (const auto& line : transport.lines) verbs.push_back(Verb(line));
        ExpectEqual(verbs, std::vector<std::string>{"LOGIN", "CAPABILITY", "ID", "EXAMINE", "FETCH", "LOGOUT"},
                    "netease: CAPABILITY then ID before EXAMINE");
        ExpectEqual(inbox.status.exists, std::int64_t(3), "exists");
        ExpectEqual(inbox.status.uid_validity, std::uint32_t(1700000000), "uidvalidity");
        ExpectEqual(inbox.status.uid_next.value_or(0), std::uint32_t(104), "uidnext");
        ExpectEqual(inbox.messages.size(), std::size_t(3), "three summaries");
        if (inbox.messages.size() == 3) {
            ExpectEqual(inbox.messages[0].subject, std::string("测试"), "utf-8 subject");
            ExpectEqual(inbox.messages[2].subject, std::string("你好"), "gb2312 subject");
            ExpectEqual(inbox.messages[0].from_name, std::string("张三"), "from name");
            Expect(inbox.messages[0].has_attachments && !inbox.messages[1].has_attachments, "multipart/mixed marks attachments");
            Expect(!inbox.messages[0].seen && inbox.messages[1].seen, "seen flag");
            ExpectEqual(inbox.messages[0].date, std::int64_t(1797300000), "date from Date header");
        }
        Expect(transport.closed, "transport closed after logout");
    }
    {
        FakeTransport transport;
        transport.greeting = "* OK [CAPABILITY IMAP4rev1 ID] ready\r\n";
        transport.respond = [&](const std::string& line) { return ImapServer(line, fetches, false); };
        const MessageBody body = FetchBody(account, "secret", transport, 103, true);
        ExpectEqual(body.text, std::string("你好"), "gbk body");
        Expect(body.truncated, "truncated flag from RFC822.SIZE");
        Expect(body.header.find("Message-ID: <m3@b.cn>") != std::string::npos, "original header kept for reply");
        std::vector<std::string> verbs;
        for (const auto& line : transport.lines) verbs.push_back(Verb(line));
        ExpectEqual(verbs, std::vector<std::string>{"LOGIN", "ID", "SELECT", "UID", "UID", "LOGOUT"}, "select read-write when marking seen");
    }
    {
        FakeTransport transport;
        transport.greeting = "* OK ready\r\n";
        transport.respond = [](const std::string& line) {
            return Tag(line) + " NO [AUTHENTICATIONFAILED] Invalid credentials\r\n";
        };
        ExpectThrows(ErrorKind::Authentication, [&] { FetchInbox(account, "wrong", transport); }, "login failure is authentication");
        Expect(transport.lines.at(0).find("wrong") != std::string::npos, "password sent only in LOGIN");
    }
    {
        FakeTransport transport;
        transport.greeting = "* BYE too many connections\r\n";
        transport.respond = [](const std::string&) { return std::string(); };
        ExpectThrows(ErrorKind::Server, [&] { FetchInbox(account, "x", transport); }, "bye greeting rejected");
    }
    {
        FakeTransport transport;
        transport.greeting = "* OK ready\r\n";
        transport.respond = [](const std::string&) { return std::string(); };
        ExpectThrows(ErrorKind::Timeout, [&] { FetchInbox(account, "x", transport); }, "silent server times out");
    }
    ExpectThrows(ErrorKind::Input, [&] {
        FakeTransport transport;
        transport.greeting = "* OK\r\n";
        transport.respond = [](const std::string&) { return std::string(); };
        ImapSession session(transport);
        session.Connect("h", 993, std::chrono::seconds(1));
        session.Login("a@b.cn", "x\r\nX2 DELETE INBOX");
    }, "CRLF in password rejected");
}

std::string SmtpServer(const std::string& line, bool login_only, const std::string& expected_plain) {
    if (line == "<DATA>") return "250 Mail OK queued\r\n";
    if (line.rfind("EHLO", 0) == 0)
        return login_only ? "250-smtp.example\r\n250-AUTH=LOGIN\r\n250 8BITMIME\r\n"
                          : "250-smtp.example\r\n250-PIPELINING\r\n250-AUTH LOGIN PLAIN XOAUTH2\r\n250 8BITMIME\r\n";
    if (line.rfind("AUTH PLAIN ", 0) == 0) return line.substr(11) == expected_plain ? "235 Authentication successful\r\n" : "535 Error: authentication failed\r\n";
    if (line == "AUTH LOGIN") return "334 VXNlcm5hbWU6\r\n";
    if (line == EncodeBase64("me@qq.com")) return "334 UGFzc3dvcmQ6\r\n";
    if (line == EncodeBase64("code")) return "235 ok\r\n";
    if (line.rfind("MAIL FROM:", 0) == 0) return "250 OK\r\n";
    if (line.rfind("RCPT TO:<nobody@", 0) == 0) return "550 Mailbox not found\r\n";
    if (line.rfind("RCPT TO:", 0) == 0) return "250 OK\r\n";
    if (line == "DATA") return "354 End data with <CR><LF>.<CR><LF>\r\n";
    if (line == "QUIT") return "221 Bye\r\n";
    return "502 Command not implemented\r\n";
}

/// Lets a test keep the fake after SendMessage owns the transport.
class Forward : public Transport {
  public:
    explicit Forward(std::shared_ptr<FakeTransport> target) : target_(std::move(target)) {}
    void Connect(const std::string& host, std::uint16_t port, std::chrono::milliseconds timeout) override { target_->Connect(host, port, timeout); }
    std::size_t Read(char* data, std::size_t size) override { return target_->Read(data, size); }
    void Write(std::string_view data) override { target_->Write(data); }
    void Close() override { target_->Close(); }

  private:
    std::shared_ptr<FakeTransport> target_;
};

struct SendHarness {
    std::vector<std::shared_ptr<FakeTransport>> made;
    bool login_only = false;
    bool provider_saves = false;
    int fetches = 0;
    std::string expected_plain;

    TransportFactory Factory() {
        return [this]() -> std::unique_ptr<Transport> {
            auto fake = std::make_shared<FakeTransport>();
            FakeTransport* raw = fake.get();
            if (made.empty()) {
                raw->greeting = "220-smtp.qq.com Esmtp QQ Mail Server\r\n220 ready\r\n";
                raw->respond = [this, raw](const std::string& line) {
                    if (line == "DATA") raw->smtp_data = true;
                    return SmtpServer(line, login_only, expected_plain);
                };
            } else {
                raw->greeting = "* OK [CAPABILITY IMAP4rev1 ID] ready\r\n";
                raw->respond = [this, raw](const std::string& line) {
                    // The empty line ends the APPEND literal.
                    if (line.empty()) {
                        for (auto it = raw->lines.rbegin(); it != raw->lines.rend(); ++it)
                            if (Verb(*it) == "APPEND") return Tag(*it) + " OK [APPENDUID 1 9] APPEND completed\r\n";
                    }
                    return ImapServer(line, fetches, false);
                };
            }
            made.push_back(fake);
            return std::make_unique<Forward>(fake);
        };
    }
};

void SmtpTests() {
    Account account;
    account.id = NewUuid();
    account.address = "me@qq.com";
    account.provider_id = "qq";
    account.imap_host = "imap.qq.com";
    account.smtp_host = "smtp.qq.com";
    const std::string token("\0me@qq.com\0code", 15);

    OutgoingMessage message;
    message.from = {"我", ""};
    message.to = {{"张三", "zhang@example.com"}};
    message.bcc = {{"", "hidden@example.com"}};
    message.subject = "测试";
    message.body = ".leading dot\nsecond";
    message.date = 1797301230;
    message.utc_offset_minutes = 480;
    {
        SendHarness harness;
        harness.expected_plain = EncodeBase64(token);
        const SendResult result = SendMessage(account, "code", message, harness.Factory());
        ExpectEqual(harness.made.size(), std::size_t(2), "smtp then imap");
        const auto& smtp = *harness.made[0];
        ExpectEqual(smtp.connected, std::string("smtp.qq.com:465"), "smtp implicit tls port");
        ExpectEqual(smtp.lines, std::vector<std::string>{"EHLO localhost", "AUTH PLAIN " + harness.expected_plain,
                                                        "MAIL FROM:<me@qq.com>", "RCPT TO:<zhang@example.com>",
                                                        "RCPT TO:<hidden@example.com>", "DATA", "QUIT"},
                    "smtp command sequence");
        ExpectEqual(smtp.payloads.size(), std::size_t(1), "one DATA payload");
        if (!smtp.payloads.empty()) {
            const std::string& data = smtp.payloads[0];
            Expect(EndsWith(data, "\r\n.\r\n"), "DATA terminated");
            Expect(data.find("\r\n.\r\n") == data.size() - 5, "no early terminator");
            Expect(data.find("hidden@") == std::string::npos, "bcc only in envelope");
            Expect(data.find("From: =?UTF-8?B?5oiR?= <me@qq.com>") != std::string::npos, "from filled from account");
            ExpectEqual(DecodeMessage(data.substr(0, data.size() - 3)).text, std::string(".leading dot\nsecond"), "sent body decodes");
        }
        Expect(result.saved_to_sent, "copy saved to Sent");
        ExpectEqual(result.sent_mailbox, std::string("&XfJT0ZAB-"), "\\Sent special-use folder");
        const auto& imap = *harness.made[1];
        ExpectEqual(imap.payloads.size(), std::size_t(1), "APPEND literal sent");
        bool append_flags = false;
        for (const auto& line : imap.lines)
            if (line.find("APPEND \"&XfJT0ZAB-\" (\\Seen) {") != std::string::npos) append_flags = true;
        Expect(append_flags, "APPEND to Sent with \\Seen");
        if (!imap.payloads.empty() && !smtp.payloads.empty())
            ExpectEqual(imap.payloads[0] + ".\r\n", DotStuff(imap.payloads[0]), "appended copy is the sent message");
        Expect(!result.message_id.empty() && result.message_id.find("@qq.com>") != std::string::npos, "message id generated");
    }
    {
        SendHarness harness;
        harness.login_only = true;
        Account gmail = account;
        gmail.provider_id = "gmail";
        gmail.address = "me@qq.com";
        const SendResult result = SendMessage(gmail, "code", message, harness.Factory());
        ExpectEqual(harness.made.size(), std::size_t(1), "gmail files sent mail itself: no IMAP");
        Expect(result.saved_to_sent, "gmail counts as saved");
        const auto& lines = harness.made[0]->lines;
        Expect(lines.size() > 3 && lines[1] == "AUTH LOGIN" && lines[2] == EncodeBase64("me@qq.com") && lines[3] == EncodeBase64("code"),
               "AUTH LOGIN when PLAIN is not offered");
    }
    {
        SendHarness harness;
        harness.expected_plain = "wrong";
        ExpectThrows(ErrorKind::Authentication, [&] { SendMessage(account, "code", message, harness.Factory()); }, "smtp auth failure");
    }
    {
        SendHarness harness;
        harness.expected_plain = EncodeBase64(token);
        OutgoingMessage bad = message;
        bad.to = {{"", "nobody@example.com"}};
        bad.bcc.clear();
        ExpectThrows(ErrorKind::Server, [&] { SendMessage(account, "code", bad, harness.Factory()); }, "rejected recipient");
    }
    {
        SendHarness harness;
        OutgoingMessage none = message;
        none.to.clear();
        none.bcc.clear();
        ExpectThrows(ErrorKind::Input, [&] { SendMessage(account, "code", none, harness.Factory()); }, "no recipients");
        ExpectEqual(harness.made.size(), std::size_t(0), "nothing connected without recipients");
    }
}

void StoreTests() {
    const auto root = std::filesystem::temp_directory_path() / ("xsime-mailcore-" + NewUuid());
    {
        MailStore store(root);
        store.Load();
        Account account;
        account.id = NewUuid();
        account.address = "me@qq.com";
        account.provider_id = "qq";
        account.imap_host = "imap.qq.com";
        account.smtp_host = "smtp.qq.com";
        store.UpsertAccount(account);
        InboxResult inbox;
        inbox.status.uid_validity = 5;
        for (std::uint32_t uid = 1; uid <= 210; ++uid) {
            MessageSummary message;
            message.account_id = account.id;
            message.uid = uid;
            message.subject = "s" + std::to_string(uid);
            message.date = 1000 + uid;
            message.seen = uid % 2 == 0;
            inbox.messages.push_back(message);
        }
        store.ApplyInbox(account.id, inbox, 5000);
        ExpectEqual(store.AllMessages().size(), MailStore::kRetainedMessages, "retain newest 200");
        ExpectEqual(store.AllMessages().front().uid, std::uint32_t(210), "newest first");
        MessageBody body;
        body.text = "正文";
        body.header = "Message-ID: <x@y>";
        store.StoreBody(store.AllMessages().front(), body);
        store.StoreBody(store.AllMessages().at(1), body);
        ExpectEqual(store.UnreadCount(), 99, "opening marks seen");
    }
    {
        MailStore store(root);
        store.Load();
        ExpectEqual(store.Accounts().size(), std::size_t(1), "account reloaded");
        const auto messages = store.AllMessages();
        ExpectEqual(messages.size(), MailStore::kRetainedMessages, "cache reloaded");
        ExpectEqual(store.Body(messages.front()).value_or(MessageBody{}).text, std::string("正文"), "body reloaded");
        ExpectEqual(store.AccountIdForAddress(" ME@qq.com").value_or(""), store.Accounts().front().id, "address lookup ignores case");
        InboxResult changed;
        changed.status.uid_validity = 6;
        MessageSummary only;
        only.account_id = store.Accounts().front().id;
        only.uid = 1;
        changed.messages.push_back(only);
        store.ApplyInbox(only.account_id, changed, 6000);
        ExpectEqual(store.AllMessages().size(), std::size_t(1), "uidvalidity change drops old uids");
        Expect(!store.Body(store.AllMessages().front()), "bodies dropped with uidvalidity");
        const std::string text = [&] {
            std::ifstream stream(root / "accounts.json");
            std::ostringstream contents;
            contents << stream.rdbuf();
            return contents.str();
        }();
        Expect(text.find("\"imapHost\"") != std::string::npos && text.find("\"providerID\"") != std::string::npos,
               "macOS field names");
        store.RemoveAccount(only.account_id);
        Expect(store.Accounts().empty() && !std::filesystem::exists(root / "cache" / (only.account_id + ".json")), "remove account");
    }
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}

void ResolveTests() {
    auto resolver = [](const std::string& domain, std::chrono::milliseconds) {
        return domain == "scholay.com" ? std::vector<std::string>{"mxw.mxhichina.com."} : std::vector<std::string>{};
    };
    const Account hosted = ResolveAccount(" pm@scholay.com ", "", "", resolver);
    ExpectEqual(hosted.provider_id, std::string("aliyun-qiye"), "hosted domain by MX");
    ExpectEqual(hosted.smtp_host, std::string("smtp.qiye.aliyun.com"), "hosted smtp host");
    const Account custom = ResolveAccount("me@example.com", "imap.example.com", "", resolver);
    ExpectEqual(custom.smtp_host, std::string("smtp.example.com"), "smtp guessed from imap host");
    ExpectThrows(ErrorKind::Input, [&] { ResolveAccount("me@example.com", "", "", resolver); }, "unknown domain needs host");
    ExpectThrows(ErrorKind::Input, [&] { ResolveAccount("not-an-address", "", "", resolver); }, "invalid address");
    ExpectEqual(NewUuid().size(), std::size_t(36), "uuid shape");
}
} // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
    SetCharsetConverter(Win32CharsetConverter());
#else
    SetCharsetConverter(IconvCharsetConverter());
#endif
    if (argc < 2) {
        std::cerr << "usage: mail_core_tests <fixtures/mail-samples.json>\n";
        return 2;
    }
    const Json fixtures = LoadFixtures(argv[1]);
    FixtureTests(fixtures);
    CharsetTests();
    ComposeTests();
    ImapTests();
    SmtpTests();
    StoreTests();
    ResolveTests();
    if (failures) {
        std::cerr << "mail-core: " << failures << " of " << checks << " checks failed\n";
        return 1;
    }
    std::cout << "mail-core: ok (" << checks << " checks)\n";
    return 0;
}
