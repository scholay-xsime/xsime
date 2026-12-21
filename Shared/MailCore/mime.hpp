#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rimes::mail {

/// Minimal, bounded RFC 5322 / MIME decoder for reading mail as plain text.
/// It never loads remote content: HTML parts are reduced to text locally.
/// Behaviour follows Sources/RimeBuffer/Mailbox/Mail/MailMIME.swift.
constexpr int kMaximumMimeDepth = 12;
constexpr int kMaximumMimeParts = 200;

struct HeaderField {
    std::string name;
    std::string value;
};

struct Header {
    std::vector<HeaderField> fields;
    std::optional<std::string> Value(std::string_view name) const;
};

struct Address {
    std::string name;
    std::string address;
    bool operator==(const Address& other) const { return name == other.name && address == other.address; }
};

struct Parameters {
    std::string main;
    std::map<std::string, std::string> values;
    std::optional<std::string> Get(const std::string& key) const {
        const auto found = values.find(key);
        if (found == values.end()) return std::nullopt;
        return found->second;
    }
};

struct Decoded {
    std::string text;
    std::vector<std::string> attachments;
    bool was_html = false;
};

std::pair<std::string, std::string> SplitHeaderAndBody(std::string_view message);
Header ParseHeader(std::string_view header);
/// Some Chinese mailers send raw GBK bytes in headers instead of RFC 2047 words.
std::string DecodeRawHeaderBytes(std::string_view bytes);
/// Decodes RFC 2047 encoded words; whitespace between adjacent encoded words is dropped.
std::string DecodeWords(std::string_view value);
/// `"张三" <a@b.cn>` -> {张三, a@b.cn}; a bare address yields itself as the name.
Address DisplayName(std::string_view raw);
/// Splits an address list on commas outside quotes, comments and angle brackets.
std::vector<Address> ParseAddressList(std::string_view raw);
/// RFC 5322 and IMAP INTERNALDATE forms, as Unix seconds.
std::optional<std::int64_t> ParseDate(std::string_view raw);
/// RFC 5322 date, e.g. `Fri, 18 Dec 2026 10:20:30 +0800`.
std::string FormatDate(std::int64_t unix_seconds, int utc_offset_minutes);
Parameters ParseParameters(const std::optional<std::string>& value);

Decoded DecodeMessage(std::string_view message);
std::vector<std::string> SplitMultipart(std::string_view body, std::string_view boundary);
std::string DecodeTransfer(std::string_view body, const std::optional<std::string>& encoding);
std::string DecodeBase64(std::string_view data);
std::string EncodeBase64(std::string_view data, std::size_t line_length = 0);
std::string DecodeQuotedPrintable(std::string_view data, bool header);
std::string PercentDecode(std::string_view text);
std::optional<std::string> SniffHtmlCharset(std::string_view html);

std::string HtmlToText(std::string_view html);
std::string DecodeEntities(std::string_view text);
std::string NormalizeText(std::string_view text);

} // namespace rimes::mail
