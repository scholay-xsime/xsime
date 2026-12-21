#include "smtp.hpp"
#include "compose.hpp"
#include "mime.hpp"
#include "text_util.hpp"

namespace rimes::mail {

std::string SmtpReply::Text() const {
    std::string text = std::to_string(code);
    for (std::size_t index = 0; index < lines.size(); ++index) text += (index == 0 ? " " : " / ") + lines[index];
    return text;
}

SmtpReply SmtpSession::ParseReply(const std::vector<std::string>& raw) {
    SmtpReply reply;
    for (const auto& line : raw) {
        std::string_view text = Trim(line, "\r\n");
        if (text.size() >= 3 && IsDigit(text[0]) && IsDigit(text[1]) && IsDigit(text[2])) {
            reply.code = (text[0] - '0') * 100 + (text[1] - '0') * 10 + (text[2] - '0');
            text = text.size() > 4 ? text.substr(4) : std::string_view();
        }
        reply.lines.emplace_back(Trim(text));
    }
    return reply;
}

SmtpReply SmtpSession::Read() {
    std::vector<std::string> lines;
    while (true) {
        std::string line = connection_.ReadLine(65536);
        const bool more = line.size() >= 4 && line[3] == '-';
        if (line.size() < 3 || !IsDigit(line[0]) || !IsDigit(line[1]) || !IsDigit(line[2]))
            throw MailError(ErrorKind::Protocol, "SMTP: " + std::string(Trim(line)));
        lines.push_back(std::move(line));
        if (!more) break;
        if (lines.size() > 512) throw MailError(ErrorKind::Protocol, "SMTP 响应过长");
    }
    return ParseReply(lines);
}

SmtpReply SmtpSession::Exchange(const std::string& line, const std::string&) {
    connection_.Write(line + "\r\n");
    return Read();
}

void SmtpSession::Expect(const SmtpReply& reply, int first_digit, const std::string& step, ErrorKind kind) {
    if (reply.code / 100 != first_digit) throw MailError(kind, step + ": " + reply.Text());
}

void SmtpSession::Connect(const std::string& host, std::uint16_t port, std::chrono::milliseconds timeout) {
    transport_.Connect(host, port, timeout);
    Expect(Read(), 2, "连接");
}

void SmtpSession::Ehlo(const std::string& client_name) {
    SmtpReply reply = Exchange("EHLO " + client_name);
    if (reply.code / 100 != 2) {
        reply = Exchange("HELO " + client_name);
        Expect(reply, 2, "HELO");
        return;
    }
    for (std::size_t index = 1; index < reply.lines.size(); ++index) {
        const auto words = SplitSpaces(reply.lines[index]);
        if (words.empty()) continue;
        const std::string keyword = Upper(words[0]);
        extensions_.insert(keyword);
        // `AUTH PLAIN LOGIN` and the old `AUTH=PLAIN LOGIN` form.
        if (keyword == "AUTH" || StartsWith(keyword, "AUTH=")) {
            if (keyword.size() > 5) auth_mechanisms_.insert(keyword.substr(5));
            for (std::size_t word = 1; word < words.size(); ++word) auth_mechanisms_.insert(Upper(words[word]));
        }
    }
}

void SmtpSession::Authenticate(const std::string& user, const std::string& password) {
    if (user.find_first_of("\r\n") != std::string::npos || password.find_first_of("\r\n") != std::string::npos)
        throw MailError(ErrorKind::Input, "邮箱地址或授权码含有换行符");
    const bool plain = auth_mechanisms_.empty() || auth_mechanisms_.count("PLAIN");
    if (plain) {
        std::string token;
        token.push_back('\0');
        token += user;
        token.push_back('\0');
        token += password;
        Expect(Exchange("AUTH PLAIN " + EncodeBase64(token), "AUTH PLAIN"), 2, "AUTH PLAIN", ErrorKind::Authentication);
        return;
    }
    if (!auth_mechanisms_.count("LOGIN")) throw MailError(ErrorKind::Server, "服务器不支持 PLAIN 或 LOGIN 登录");
    Expect(Exchange("AUTH LOGIN"), 3, "AUTH LOGIN", ErrorKind::Authentication);
    Expect(Exchange(EncodeBase64(user), "AUTH LOGIN"), 3, "AUTH LOGIN", ErrorKind::Authentication);
    Expect(Exchange(EncodeBase64(password), "AUTH LOGIN"), 2, "AUTH LOGIN", ErrorKind::Authentication);
}

void SmtpSession::Send(const std::string& from, const std::vector<std::string>& recipients, std::string_view message) {
    if (recipients.empty()) throw MailError(ErrorKind::Input, "请至少填写一个收件人");
    auto clean = [](const std::string& address) {
        if (!IsPlausibleAddress(address)) throw MailError(ErrorKind::Input, "邮箱地址无效：" + address);
        return address;
    };
    Expect(Exchange("MAIL FROM:<" + clean(from) + ">"), 2, "MAIL FROM");
    for (const auto& recipient : recipients) Expect(Exchange("RCPT TO:<" + clean(recipient) + ">"), 2, "RCPT TO " + recipient);
    Expect(Exchange("DATA"), 3, "DATA");
    connection_.Write(DotStuff(message));
    Expect(Read(), 2, "发送正文");
}

void SmtpSession::Quit() {
    try {
        Exchange("QUIT");
    } catch (const MailError&) {
    }
    transport_.Close();
}

} // namespace rimes::mail
