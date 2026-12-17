#pragma once
#include "transport.hpp"
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace rimes::mail {

struct ImapValue {
    enum class Kind { Atom, String, List, Nil };
    Kind kind = Kind::Nil;
    std::string text;               // atom or string bytes
    std::vector<ImapValue> items;   // list
    static ImapValue Atom(std::string value) { return {Kind::Atom, std::move(value), {}}; }
    static ImapValue String(std::string value) { return {Kind::String, std::move(value), {}}; }
    static ImapValue List(std::vector<ImapValue> values) { return {Kind::List, {}, std::move(values)}; }
    bool IsText() const { return kind == Kind::Atom || kind == Kind::String; }
};

/// Tokenizes one logical IMAP response whose literals (`{n}\r\n` + n bytes) are inline.
std::vector<ImapValue> ParseImap(std::string_view response);

struct ImapEnvelope {
    std::uint32_t uid = 0;
    std::vector<std::string> flags;
    std::int64_t size = 0;
    std::optional<std::int64_t> internal_date;
    std::string header;
};

struct ImapMailboxStatus {
    std::int64_t exists = 0;
    std::uint32_t uid_validity = 0;
    std::optional<std::uint32_t> uid_next;
};

struct ImapListEntry {
    std::vector<std::string> flags;
    std::string delimiter;
    std::string name;  // as sent by the server (modified UTF-7)
};

struct ImapBody {
    std::string data;
    bool truncated = false;
};

/// One IMAP conversation over an implicit-TLS Transport. Mirrors IMAPSession
/// in MailIMAPClient.swift; adds LIST and APPEND for saving sent mail.
class ImapSession {
  public:
    explicit ImapSession(Transport& transport) : transport_(transport), connection_(transport) {}

    void Connect(const std::string& host, std::uint16_t port, std::chrono::milliseconds timeout);
    void Login(const std::string& user, const std::string& password);
    ImapMailboxStatus Select(const std::string& mailbox = "INBOX", bool read_only = true);
    /// Flags, size and selected headers of the newest `limit` messages.
    std::vector<ImapEnvelope> FetchRecentHeaders(int limit);
    /// At most `maximum_bytes` of the full RFC 822 message without setting \Seen.
    ImapBody FetchBody(std::uint32_t uid, std::size_t maximum_bytes);
    void MarkSeen(std::uint32_t uid);
    std::vector<ImapListEntry> List();
    /// The mailbox flagged `\Sent` (RFC 6154), else a well-known name.
    std::optional<std::string> FindSentMailbox();
    void Append(const std::string& mailbox, std::string_view message, const std::string& flags = "\\Seen");
    /// UIDs in the selected mailbox whose Message-ID header contains `message_id`.
    std::vector<std::uint32_t> SearchMessageId(const std::string& message_id);
    void Logout();

    const std::set<std::string>& Capabilities() const { return capabilities_; }
    const std::optional<ImapMailboxStatus>& Selected() const { return selected_; }

    static std::optional<std::size_t> TrailingLiteralLength(std::string_view line);
    static std::string Quote(std::string_view value);
    static std::optional<std::uint32_t> BracketNumber(std::string_view key, std::string_view text);
    static std::optional<std::vector<std::pair<std::string, ImapValue>>> FetchAttributes(std::string_view response);
    static std::optional<ImapEnvelope> Envelope(std::string_view response);
    static std::optional<ImapListEntry> ListEntry(std::string_view response);
    static std::string DecodeModifiedUtf7(std::string_view name);

  private:
    std::vector<std::string> Command(const std::string& text, const std::string& redacted = "");
    std::string ReadResponse();
    void CaptureCapabilities(std::string_view text);
    std::string NextTag();

    Transport& transport_;
    Connection connection_;
    int tag_counter_ = 0;
    std::set<std::string> capabilities_;
    std::optional<ImapMailboxStatus> selected_;
};

} // namespace rimes::mail
