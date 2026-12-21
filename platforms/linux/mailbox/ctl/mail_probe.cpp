// rimes-mail-probe: checks a real mailbox from a terminal without saving anything.
//
//   rimes-mail-probe receive   <address> [--imap HOST] [--show]
//   rimes-mail-probe roundtrip <address> [--imap HOST] [--smtp HOST] [--to ADDRESS]
//
// The authorization code is read without echo (or from RIMES_MAIL_PASSWORD) and
// only kept in memory. Default output carries no mail content; --show prints
// subjects and the start of the newest body.
#include "compose.hpp"
#include "mail_platform.hpp"
#include "mail_service.hpp"
#include "text_util.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <iostream>
#include <thread>
#include <unistd.h>

using namespace rimes::mail;
namespace platform = rimes::mailbox::mail;

namespace {
std::string Option(int argc, char** argv, const std::string& name) {
    for (int index = 2; index + 1 < argc; ++index)
        if (name == argv[index]) return argv[index + 1];
    return {};
}
bool Flag(int argc, char** argv, const std::string& name) {
    for (int index = 2; index < argc; ++index)
        if (name == argv[index]) return true;
    return false;
}
std::string Password(const Account& account) {
    if (const char* value = std::getenv("RIMES_MAIL_PASSWORD"); value && *value) return value;
    if (auto preset = FindPreset(account.provider_id)) std::cout << preset->password_help << "\n";
    const std::string prompt = account.address + " 的授权码（输入不显示）: ";
    const char* raw = getpass(prompt.c_str());
    if (!raw) return {};
    std::string password;
    for (const char* c = raw; *c; ++c)
        if (*c != ' ') password.push_back(*c);
    return password;
}
int UtcOffsetMinutes(std::time_t now) {
    std::tm local{};
    localtime_r(&now, &local);
    return static_cast<int>(local.tm_gmtoff / 60);
}
std::string When(std::int64_t seconds) {
    char buffer[32];
    const std::time_t time = static_cast<std::time_t>(seconds);
    std::tm local{};
    localtime_r(&time, &local);
    std::strftime(buffer, sizeof buffer, "%Y-%m-%d %H:%M", &local);
    return buffer;
}
double Since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

int Receive(const Account& account, const std::string& password, bool show) {
    auto transport = platform::MakeTransport();
    ImapSession session(*transport);
    const auto start = std::chrono::steady_clock::now();
    std::cout << "连接 " << account.imap_host << ":" << account.imap_port << " …\n";
    OpenImap(session, account, password);
    std::printf("✓ 登录成功（%.1f 秒），ID 扩展: %s\n", Since(start), session.Capabilities().count("ID") ? "有" : "无");
    const auto status = session.Select("INBOX", true);
    std::cout << "✓ 收件箱共 " << status.exists << " 封，UIDVALIDITY " << status.uid_validity << "\n";
    auto messages = Summaries(account, session.FetchRecentHeaders(20));
    std::sort(messages.begin(), messages.end(), [](const auto& a, const auto& b) { return a.date > b.date; });
    int undecoded = 0, unread = 0;
    for (const auto& message : messages) {
        undecoded += (message.subject.find("=?") != std::string::npos || message.from_name.find("=?") != std::string::npos) ? 1 : 0;
        unread += message.seen ? 0 : 1;
    }
    std::cout << "✓ 读取最近 " << messages.size() << " 封邮件头，未读 " << unread << " 封，主题未解码 " << undecoded << " 封\n";
    if (show)
        for (std::size_t index = 0; index < messages.size() && index < 10; ++index)
            std::cout << "  " << When(messages[index].date) << "  " << messages[index].from_name << "  " << messages[index].subject << "\n";
    if (!messages.empty()) {
        const auto body = session.FetchBody(messages.front().uid, kBodyLimit);
        const auto decoded = DecodeMessage(body.data);
        std::cout << "✓ 最新一封（" << When(messages.front().date) << "）正文解码 " << decoded.text.size() << " 字节"
                  << (decoded.was_html ? "（由 HTML 转出）" : "") << "，附件 " << decoded.attachments.size() << " 个"
                  << (body.truncated ? "，正文已截断" : "") << "\n";
        if (show) std::cout << decoded.text.substr(0, 600) << "\n";
    }
    try {
        const auto sent = session.FindSentMailbox();
        std::cout << "✓ 已发送文件夹: " << (sent ? ImapSession::DecodeModifiedUtf7(*sent) : std::string("未找到")) << "\n";
    } catch (const MailError& error) {
        std::cout << "  已发送文件夹查询失败: " << error.Describe() << "\n";
    }
    session.Logout();
    return 0;
}

int RoundTrip(const Account& account, const std::string& password, const std::string& to) {
    OutgoingMessage message;
    message.from = {"犀术IME 测试", account.address};
    message.to = {{"", to}};
    const auto now = std::time(nullptr);
    message.date = static_cast<std::int64_t>(now);
    message.utc_offset_minutes = UtcOffsetMinutes(now);
    message.subject = "XSIME 邮箱自检 " + When(message.date);
    message.body = "这是犀术IME Linux「邮箱」模块的收发自检邮件。\n\n第二段：中文、English 与 .开头的行。\n.leading dot\n";
    const auto start = std::chrono::steady_clock::now();
    std::cout << "发送到 " << to << "（" << account.smtp_host << ":" << account.smtp_port << "）…\n";
    const SendResult sent = SendMessage(account, password, message, platform::TransportFactory());
    std::printf("✓ SMTP 发送成功（%.1f 秒），Message-ID %s\n", Since(start), sent.message_id.c_str());
    if (sent.saved_to_sent)
        std::cout << "✓ 已存入已发送" << (sent.sent_mailbox.empty() ? "（服务器自动保存）" : "：" + ImapSession::DecodeModifiedUtf7(sent.sent_mailbox)) << "\n";
    else
        std::cout << "✗ 未存入已发送：" << sent.save_error << "\n";
    if (!EqualsIgnoreCase(to, account.address)) return sent.saved_to_sent ? 0 : 1;
    std::cout << "等待邮件回到收件箱 …\n";
    for (int attempt = 0; attempt < 12; ++attempt) {
        std::this_thread::sleep_for(std::chrono::seconds(5));
        auto transport = platform::MakeTransport();
        ImapSession session(*transport);
        OpenImap(session, account, password);
        session.Select("INBOX", true);
        const auto uids = session.SearchMessageId(sent.message_id);
        if (!uids.empty()) {
            const auto body = session.FetchBody(uids.back(), kBodyLimit);
            session.Logout();
            const auto decoded = DecodeMessage(body.data);
            const auto header = ParseHeader(SplitHeaderAndBody(body.data).first);
            const bool subject_ok = DecodeWords(header.Value("Subject").value_or("")) == message.subject;
            const bool body_ok = decoded.text == NormalizeText(message.body);
            std::printf("✓ 收到（%.0f 秒后），UID %u，主题%s，正文%s\n", Since(start), uids.back(), subject_ok ? "一致" : "不一致",
                        body_ok ? "一致" : "不一致");
            return subject_ok && body_ok && sent.saved_to_sent ? 0 : 1;
        }
        session.Logout();
    }
    std::cout << "✗ 60 秒内没有在收件箱找到这封邮件\n";
    return 1;
}
} // namespace

int main(int argc, char** argv) {
    platform::InitializeMailCore();
    const std::string command = argc > 1 ? argv[1] : "";
    if (argc < 3 || (command != "receive" && command != "roundtrip")) {
        std::cerr << "用法:\n  rimes-mail-probe receive <邮箱地址> [--imap 服务器] [--show]\n"
                     "  rimes-mail-probe roundtrip <邮箱地址> [--imap 服务器] [--smtp 服务器] [--to 收件人]\n";
        return 2;
    }
    try {
        const Account account = [&] {
            Account resolved = ResolveAccount(argv[2], Option(argc, argv, "--imap"), Option(argc, argv, "--smtp"),
                                              platform::SystemMxResolver());
            resolved.id = NewUuid();
            return resolved;
        }();
        if (!account.provider_id.empty() && !MatchAddress(account.address))
            std::cout << "按 MX 记录识别为：" << account.ProviderName() << "\n";
        const std::string password = Password(account);
        if (password.empty()) return 2;
        if (command == "receive") return Receive(account, password, Flag(argc, argv, "--show"));
        const std::string to = Option(argc, argv, "--to").empty() ? account.address : Option(argc, argv, "--to");
        return RoundTrip(account, password, to);
    } catch (const MailError& error) {
        std::cout << "✗ " << error.Describe() << "\n";
        return 1;
    }
}
