#pragma once
#include "mime.hpp"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rimes::mail {

struct OutgoingMessage {
    Address from;
    std::vector<Address> to;
    std::vector<Address> cc;
    std::vector<Address> bcc;  // envelope only, never written to the header
    std::string subject;
    std::string body;          // UTF-8 plain text, any line ending
    std::string in_reply_to;   // `<id@host>` or empty
    std::vector<std::string> references;
    std::int64_t date = 0;     // Unix seconds
    int utc_offset_minutes = 0;
    std::string message_id;    // `<id@host>`; see MakeMessageId
};

/// RFC 2047 `B` encoding of `text` when it is not plain printable ASCII.
/// Long values become several encoded words folded with CRLF SP, split on
/// UTF-8 character boundaries so every word decodes on its own.
std::string EncodeHeaderText(std::string_view text, std::size_t header_name_length);
std::string FormatAddress(const Address& address);
std::string FormatAddressList(const std::vector<Address>& addresses, std::size_t header_name_length);
/// `<token@domain-of-from>`; `random_token` must be unique (e.g. a UUID).
std::string MakeMessageId(std::string_view random_token, std::string_view from_address);
bool IsPlausibleAddress(std::string_view address);
/// The complete RFC 5322 message with CRLF line endings: UTF-8 text/plain in base64.
std::string BuildMessage(const OutgoingMessage& message);
/// CRLF-normalized, dot-stuffed DATA payload including the final `.` line.
std::string DotStuff(std::string_view message);

struct ReplyDraft {
    std::vector<Address> to;
    std::vector<Address> cc;
    std::string subject;
    std::string body;
    std::string in_reply_to;
    std::vector<std::string> references;
};

/// Reply (or reply-all) to `original` whose decoded text is `original_text`.
/// `own_address` is removed from the recipients.
ReplyDraft BuildReply(const Header& original, std::string_view original_text, std::string_view own_address,
                      bool reply_all);
/// `<a@b> <c@d>` -> {"<a@b>", "<c@d>"}.
std::vector<std::string> ParseMessageIds(std::string_view raw);

} // namespace rimes::mail
