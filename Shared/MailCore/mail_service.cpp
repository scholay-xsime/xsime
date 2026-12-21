#include "mail_service.hpp"
#include "text_util.hpp"
#include <cstdio>
#include <random>

namespace rimes::mail {

std::string Account::ProviderName() const {
    if (!provider_id.empty())
        if (auto preset = FindPreset(provider_id)) return preset->name;
    return imap_host;
}

std::string NewUuid() {
    std::random_device device;
    std::mt19937_64 generator((static_cast<std::uint64_t>(device()) << 32) ^ device());
    std::uniform_int_distribution<std::uint64_t> distribution;
    std::uint64_t high = distribution(generator);
    std::uint64_t low = distribution(generator);
    high = (high & 0xFFFFFFFFFFFF0FFFull) | 0x0000000000004000ull; // version 4
    low = (low & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull;   // variant 1
    char buffer[40];
    std::snprintf(buffer, sizeof buffer, "%08X-%04X-%04X-%04X-%012llX", static_cast<unsigned>(high >> 32),
                  static_cast<unsigned>((high >> 16) & 0xFFFF), static_cast<unsigned>(high & 0xFFFF),
                  static_cast<unsigned>(low >> 48), static_cast<unsigned long long>(low & 0xFFFFFFFFFFFFull));
    return buffer;
}

std::vector<MessageSummary> Summaries(const Account& account, const std::vector<ImapEnvelope>& envelopes) {
    std::vector<MessageSummary> summaries;
    for (const auto& envelope : envelopes) {
        const Header header = ParseHeader(envelope.header);
        const Address from = DisplayName(header.Value("From").value_or(""));
        MessageSummary summary;
        summary.account_id = account.id;
        summary.uid = envelope.uid;
        summary.from_name = from.name;
        summary.from_address = from.address;
        summary.to = DecodeWords(header.Value("To").value_or(""));
        summary.subject = std::string(Trim(DecodeWords(header.Value("Subject").value_or(""))));
        summary.date = ParseDate(header.Value("Date").value_or("")).value_or(envelope.internal_date.value_or(0));
        summary.size = envelope.size;
        for (const auto& flag : envelope.flags)
            if (EqualsIgnoreCase(flag, "\\Seen")) summary.seen = true;
        summary.has_attachments = ParseParameters(header.Value("Content-Type")).main == "multipart/mixed";
        summaries.push_back(std::move(summary));
    }
    return summaries;
}

Account ResolveAccount(const std::string& raw_address, const std::string& imap_host, const std::string& smtp_host,
                       const MxResolver& resolver) {
    const std::string address(Trim(raw_address));
    if (!IsPlausibleAddress(address)) throw MailError(ErrorKind::Input, "请填写完整的邮箱地址。");
    const auto preset = DetectPreset(address, resolver);
    Account account;
    account.address = address;
    account.provider_id = preset ? preset->id : "";
    account.imap_host = std::string(Trim(imap_host));
    if (account.imap_host.empty() && preset) account.imap_host = preset->imap_host;
    account.smtp_host = std::string(Trim(smtp_host));
    if (account.smtp_host.empty() && preset) account.smtp_host = preset->smtp_host;
    if (account.imap_host.empty()) throw MailError(ErrorKind::Input, "无法识别这个邮箱的服务器，请填写 IMAP 服务器地址。");
    if (account.smtp_host.empty()) {
        // imap.example.com -> smtp.example.com is the common convention.
        account.smtp_host = StartsWith(account.imap_host, "imap.") ? "smtp." + account.imap_host.substr(5) : account.imap_host;
    }
    if (preset) {
        account.imap_port = preset->imap_port;
        account.smtp_port = preset->smtp_port;
    }
    return account;
}

void OpenImap(ImapSession& session, const Account& account, const std::string& password, std::chrono::milliseconds timeout) {
    session.Connect(account.imap_host, account.imap_port, timeout);
    session.Login(account.address, password);
}

InboxResult FetchInbox(const Account& account, const std::string& password, Transport& transport, int limit,
                       std::chrono::milliseconds timeout) {
    ImapSession session(transport);
    OpenImap(session, account, password, timeout);
    InboxResult result;
    result.status = session.Select("INBOX", true);
    result.messages = Summaries(account, session.FetchRecentHeaders(limit));
    session.Logout();
    return result;
}

MessageBody FetchBody(const Account& account, const std::string& password, Transport& transport, std::uint32_t uid,
                      bool mark_seen, std::chrono::milliseconds timeout) {
    ImapSession session(transport);
    OpenImap(session, account, password, timeout);
    session.Select("INBOX", !mark_seen);
    const ImapBody fetched = session.FetchBody(uid, kBodyLimit);
    if (mark_seen) {
        try {
            session.MarkSeen(uid);
        } catch (const MailError& error) {
            if (error.kind() != ErrorKind::Server) throw;
        }
    }
    session.Logout();
    const Decoded decoded = DecodeMessage(fetched.data);
    MessageBody body;
    body.text = decoded.text;
    body.attachments = decoded.attachments;
    body.truncated = fetched.truncated;
    body.was_html = decoded.was_html;
    body.header = SplitHeaderAndBody(fetched.data).first;
    return body;
}

SendResult SendMessage(const Account& account, const std::string& password, OutgoingMessage message,
                       const TransportFactory& transports, std::chrono::milliseconds timeout) {
    if (account.smtp_host.empty()) throw MailError(ErrorKind::Input, "这个账户没有 SMTP 服务器，无法发信。");
    std::vector<std::string> recipients;
    for (const auto* list : {&message.to, &message.cc, &message.bcc})
        for (const auto& address : *list) {
            if (!IsPlausibleAddress(address.address)) throw MailError(ErrorKind::Input, "邮箱地址无效：" + address.address);
            recipients.push_back(address.address);
        }
    if (recipients.empty()) throw MailError(ErrorKind::Input, "请至少填写一个收件人。");
    if (message.from.address.empty()) message.from.address = account.address;
    if (message.message_id.empty()) message.message_id = MakeMessageId(NewUuid(), account.address);
    const std::string data = BuildMessage(message);

    {
        auto transport = transports();
        SmtpSession smtp(*transport);
        smtp.Connect(account.smtp_host, account.smtp_port, timeout);
        smtp.Ehlo();
        smtp.Authenticate(account.address, password);
        smtp.Send(account.address, recipients, data);
        smtp.Quit();
    }

    SendResult result;
    result.message_id = message.message_id;
    const auto preset = account.provider_id.empty() ? std::nullopt : FindPreset(account.provider_id);
    if (preset && preset->smtp_saves_sent) {
        result.saved_to_sent = true;
        return result;
    }
    try {
        auto transport = transports();
        ImapSession imap(*transport);
        OpenImap(imap, account, password, timeout);
        const auto sent = imap.FindSentMailbox();
        if (!sent) {
            result.save_error = "没有找到“已发送”文件夹";
        } else {
            result.sent_mailbox = *sent;
            imap.Select(*sent, true);
            // Some servers file SMTP submissions themselves; do not duplicate them.
            if (imap.SearchMessageId(message.message_id).empty()) imap.Append(*sent, data, "\\Seen");
            result.saved_to_sent = true;
        }
        imap.Logout();
    } catch (const MailError& error) {
        result.save_error = error.Describe();
    }
    return result;
}

} // namespace rimes::mail
