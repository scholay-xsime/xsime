#pragma once
#include "compose.hpp"
#include "imap.hpp"
#include "providers.hpp"
#include "smtp.hpp"
#include <chrono>
#include <optional>
#include <string>
#include <vector>

namespace rimes::mail {

constexpr int kRecentLimit = 50;
constexpr std::size_t kBodyLimit = 2u * 1048576u;
constexpr auto kDefaultTimeout = std::chrono::seconds(30);

struct Account {
    std::string id;           // uppercase UUID, as macOS stores it
    std::string address;
    std::string provider_id;  // empty when unknown
    std::string imap_host;
    std::uint16_t imap_port = 993;
    std::string smtp_host;
    std::uint16_t smtp_port = 465;
    std::string ProviderName() const;
};

struct MessageSummary {
    std::string account_id;
    std::uint32_t uid = 0;
    std::string from_name;
    std::string from_address;
    std::string to;
    std::string subject;
    std::int64_t date = 0;
    std::int64_t size = 0;
    bool seen = false;
    bool has_attachments = false;
    std::string Id() const { return account_id + "/" + std::to_string(uid); }
};

struct MessageBody {
    std::string text;
    std::vector<std::string> attachments;
    bool truncated = false;
    bool was_html = false;
    /// The original header, kept for replies (Message-ID, References, Reply-To, Cc).
    std::string header;
};

struct InboxResult {
    ImapMailboxStatus status;
    std::vector<MessageSummary> messages;
};

struct SendResult {
    std::string message_id;
    bool saved_to_sent = false;
    std::string sent_mailbox;
    std::string save_error;  // the message was sent; only the Sent copy failed
};

/// Stores authorization codes in the OS credential store (libsecret,
/// Windows Credential Manager, Keychain). Never writes them to disk itself.
class SecretStore {
  public:
    virtual ~SecretStore() = default;
    virtual void Save(const std::string& account_id, const std::string& address, const std::string& secret) = 0;
    virtual std::optional<std::string> Load(const std::string& account_id) = 0;
    virtual void Remove(const std::string& account_id) = 0;
};

std::string NewUuid();
std::vector<MessageSummary> Summaries(const Account& account, const std::vector<ImapEnvelope>& envelopes);
/// Builds an account from an address and optional host overrides; throws Input when unknown.
Account ResolveAccount(const std::string& address, const std::string& imap_host, const std::string& smtp_host,
                       const MxResolver& resolver);

/// Connects and logs in. Each operation below is one short connection.
void OpenImap(ImapSession& session, const Account& account, const std::string& password,
              std::chrono::milliseconds timeout = kDefaultTimeout);
InboxResult FetchInbox(const Account& account, const std::string& password, Transport& transport,
                       int limit = kRecentLimit, std::chrono::milliseconds timeout = kDefaultTimeout);
MessageBody FetchBody(const Account& account, const std::string& password, Transport& transport, std::uint32_t uid,
                      bool mark_seen, std::chrono::milliseconds timeout = kDefaultTimeout);
/// Sends over SMTP, then files a copy in the IMAP Sent mailbox unless the
/// provider does that itself or the copy is already there.
SendResult SendMessage(const Account& account, const std::string& password, OutgoingMessage message,
                       const TransportFactory& transports, std::chrono::milliseconds timeout = kDefaultTimeout);

} // namespace rimes::mail
