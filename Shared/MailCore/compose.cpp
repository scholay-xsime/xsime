#include "compose.hpp"
#include "text_util.hpp"
#include <algorithm>

namespace rimes::mail {
namespace {

bool IsPrintableAscii(std::string_view text) {
    return std::all_of(text.begin(), text.end(), [](char c) {
        const auto byte = static_cast<unsigned char>(c);
        return byte >= 0x20 && byte <= 0x7E;
    });
}

std::size_t Utf8Length(unsigned char lead) {
    if (lead < 0x80) return 1;
    if ((lead & 0xE0) == 0xC0) return 2;
    if ((lead & 0xF0) == 0xE0) return 3;
    if ((lead & 0xF8) == 0xF0) return 4;
    return 1;
}

std::string NormalizeNewlines(std::string_view text) {
    std::string output;
    output.reserve(text.size() + text.size() / 32);
    for (std::size_t index = 0; index < text.size(); ++index) {
        const char c = text[index];
        if (c == '\r') {
            output += "\r\n";
            if (index + 1 < text.size() && text[index + 1] == '\n') ++index;
        } else if (c == '\n') {
            output += "\r\n";
        } else {
            output.push_back(c);
        }
    }
    return output;
}

std::string StripLineBreaks(std::string_view text) {
    std::string output;
    for (const char c : text) output.push_back(c == '\r' || c == '\n' ? ' ' : c);
    return output;
}

std::string HeaderLine(std::string_view name, std::string_view value) {
    return std::string(name) + ": " + std::string(value) + "\r\n";
}

std::vector<Address> WithoutAddresses(std::vector<Address> list, const std::vector<std::string>& excluded) {
    std::vector<Address> result;
    for (auto& address : list) {
        bool skip = false;
        for (const auto& other : excluded)
            if (EqualsIgnoreCase(address.address, other)) skip = true;
        for (const auto& kept : result)
            if (EqualsIgnoreCase(address.address, kept.address)) skip = true;
        if (!skip) result.push_back(std::move(address));
    }
    return result;
}

} // namespace

std::string EncodeHeaderText(std::string_view text, std::size_t header_name_length) {
    const std::string clean = StripLineBreaks(text);
    if (IsPrintableAscii(clean)) return clean;
    // 45 raw bytes -> 60 base64 characters; with `=?UTF-8?B?` and `?=` a word stays under 75.
    // The first word shares its line with `Name: `; keep every line within 76 columns.
    const std::size_t first_room = header_name_length + 2 + 12 < 76 ? (76 - header_name_length - 2 - 12) / 4 * 3 : 3;
    std::string output;
    std::size_t index = 0;
    bool first = true;
    while (index < clean.size()) {
        const std::size_t chunk = first ? std::max<std::size_t>(first_room, 3) : 45;
        std::size_t end = index;
        while (end < clean.size()) {
            const std::size_t length = Utf8Length(static_cast<unsigned char>(clean[end]));
            if (end + length - index > chunk && end > index) break;
            end += length;
        }
        if (end > clean.size()) end = clean.size();
        if (!first) output += "\r\n ";
        output += "=?UTF-8?B?" + EncodeBase64(std::string_view(clean).substr(index, end - index)) + "?=";
        first = false;
        index = end;
    }
    return output;
}

std::string FormatAddress(const Address& address) {
    const std::string mailbox = StripLineBreaks(address.address);
    const std::string name = std::string(Trim(StripLineBreaks(address.name)));
    if (name.empty() || name == mailbox) return mailbox;
    if (!IsPrintableAscii(name)) return EncodeHeaderText(name, 0) + " <" + mailbox + ">";
    if (name.find_first_of("()<>[]:;@\\,.\"") == std::string::npos) return name + " <" + mailbox + ">";
    std::string quoted = "\"";
    for (const char c : name) {
        if (c == '"' || c == '\\') quoted.push_back('\\');
        quoted.push_back(c);
    }
    return quoted + "\" <" + mailbox + ">";
}

std::string FormatAddressList(const std::vector<Address>& addresses, std::size_t header_name_length) {
    std::string output;
    std::size_t column = header_name_length + 2;
    for (std::size_t index = 0; index < addresses.size(); ++index) {
        const std::string formatted = FormatAddress(addresses[index]);
        if (index > 0) {
            if (column + formatted.size() + 2 > 76) { output += ",\r\n "; column = 1; }
            else { output += ", "; column += 2; }
        }
        output += formatted;
        const auto newline = formatted.rfind('\n');
        column = newline == std::string::npos ? column + formatted.size() : formatted.size() - newline - 1;
    }
    return output;
}

std::string MakeMessageId(std::string_view random_token, std::string_view from_address) {
    std::string domain = "xsime.local";
    if (const auto at = from_address.rfind('@'); at != std::string_view::npos && at + 1 < from_address.size()) {
        std::string candidate = Lower(Trim(from_address.substr(at + 1), " \t<>"));
        if (!candidate.empty() && candidate.find_first_of(" <>\"\r\n") == std::string::npos) domain = candidate;
    }
    std::string token;
    for (const char c : random_token)
        if (IsAlpha(c) || IsDigit(c) || c == '-' || c == '.') token.push_back(LowerAscii(c));
    if (token.empty()) token = "xsime";
    return "<" + token + "@" + domain + ">";
}

bool IsPlausibleAddress(std::string_view address) {
    const auto at = address.find('@');
    if (at == std::string_view::npos || at == 0 || at + 1 >= address.size()) return false;
    if (address.find('@', at + 1) != std::string_view::npos) return false;
    for (const char c : address) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte <= 0x20 || c == '<' || c == '>' || c == '"' || c == ',' || c == ';' || c == '(' || c == ')') return false;
    }
    const auto domain = address.substr(at + 1);
    return domain.find('.') != std::string_view::npos && domain.front() != '.' && domain.back() != '.';
}

std::string BuildMessage(const OutgoingMessage& message) {
    std::string header;
    header += HeaderLine("Date", FormatDate(message.date, message.utc_offset_minutes));
    header += HeaderLine("From", FormatAddress(message.from));
    if (!message.to.empty()) header += HeaderLine("To", FormatAddressList(message.to, 2));
    if (!message.cc.empty()) header += HeaderLine("Cc", FormatAddressList(message.cc, 2));
    header += HeaderLine("Subject", EncodeHeaderText(message.subject, 7));
    if (!message.message_id.empty()) header += HeaderLine("Message-ID", StripLineBreaks(message.message_id));
    if (!message.in_reply_to.empty()) header += HeaderLine("In-Reply-To", StripLineBreaks(message.in_reply_to));
    if (!message.references.empty()) {
        std::string references;
        for (std::size_t index = 0; index < message.references.size(); ++index) {
            if (index > 0) references += "\r\n ";
            references += StripLineBreaks(message.references[index]);
        }
        header += HeaderLine("References", references);
    }
    header += "MIME-Version: 1.0\r\n";
    header += "Content-Type: text/plain; charset=UTF-8\r\n";
    header += "Content-Transfer-Encoding: base64\r\n";
    header += "X-Mailer: XSIME\r\n";
    std::string body = NormalizeNewlines(message.body);
    if (body.size() < 2 || body.compare(body.size() - 2, 2, "\r\n") != 0) body += "\r\n";
    return header + "\r\n" + EncodeBase64(body, 76) + "\r\n";
}

std::string DotStuff(std::string_view message) {
    const std::string normalized = NormalizeNewlines(message);
    std::string output;
    output.reserve(normalized.size() + 16);
    bool line_start = true;
    for (const char c : normalized) {
        if (line_start && c == '.') output.push_back('.');
        output.push_back(c);
        line_start = c == '\n';
    }
    if (!line_start) output += "\r\n";
    output += ".\r\n";
    return output;
}

std::vector<std::string> ParseMessageIds(std::string_view raw) {
    std::vector<std::string> ids;
    std::size_t index = 0;
    while (true) {
        const auto open = raw.find('<', index);
        if (open == std::string_view::npos) break;
        const auto close = raw.find('>', open + 1);
        if (close == std::string_view::npos) break;
        const auto id = raw.substr(open, close - open + 1);
        if (id.find_first_of(" \t\r\n", 0) == std::string_view::npos && id.size() > 2) ids.emplace_back(id);
        index = close + 1;
    }
    return ids;
}

ReplyDraft BuildReply(const Header& original, std::string_view original_text, std::string_view own_address,
                      bool reply_all) {
    ReplyDraft draft;
    const auto from = ParseAddressList(original.Value("From").value_or(""));
    auto reply_to = ParseAddressList(original.Value("Reply-To").value_or(""));
    draft.to = reply_to.empty() ? from : reply_to;
    const std::vector<std::string> own{std::string(own_address)};
    if (reply_all) {
        auto others = ParseAddressList(original.Value("To").value_or(""));
        auto cc = ParseAddressList(original.Value("Cc").value_or(""));
        others.insert(others.end(), cc.begin(), cc.end());
        std::vector<std::string> excluded = own;
        for (const auto& address : draft.to) excluded.push_back(address.address);
        draft.cc = WithoutAddresses(std::move(others), excluded);
        // Replying to one's own message keeps its recipients.
        auto to = WithoutAddresses(draft.to, own);
        if (to.empty() && !draft.cc.empty()) { to = draft.cc; draft.cc.clear(); }
        if (!to.empty()) draft.to = std::move(to);
    }
    draft.to = WithoutAddresses(std::move(draft.to), {});

    const std::string subject = std::string(Trim(DecodeWords(original.Value("Subject").value_or(""))));
    const bool already = StartsWithIgnoreCase(subject, "re:") || StartsWithIgnoreCase(subject, "re：") ||
                         StartsWith(subject, "回复：") || StartsWith(subject, "回复:") || StartsWith(subject, "答复：");
    draft.subject = already ? subject : "Re: " + subject;

    const auto message_id = ParseMessageIds(original.Value("Message-ID").value_or(""));
    if (!message_id.empty()) draft.in_reply_to = message_id.front();
    draft.references = ParseMessageIds(original.Value("References").value_or(""));
    if (draft.references.empty()) draft.references = ParseMessageIds(original.Value("In-Reply-To").value_or(""));
    if (!draft.in_reply_to.empty()) draft.references.push_back(draft.in_reply_to);
    if (draft.references.size() > 20) draft.references.erase(draft.references.begin(), draft.references.end() - 20);

    const Address sender = DisplayName(original.Value("From").value_or(""));
    std::string attribution = "在 " + std::string(Trim(original.Value("Date").value_or(""))) + "，";
    attribution += sender.name == sender.address ? sender.address : sender.name + " <" + sender.address + ">";
    attribution += " 写道：";
    std::string quoted;
    std::size_t start = 0;
    const std::string text = NormalizeText(original_text);
    while (start <= text.size()) {
        const auto end = text.find('\n', start);
        const std::string_view line(text.data() + start, (end == std::string::npos ? text.size() : end) - start);
        quoted += line.empty() ? ">" : "> " + std::string(line);
        quoted += "\n";
        if (end == std::string::npos) break;
        start = end + 1;
    }
    draft.body = "\n\n" + attribution + "\n" + quoted;
    return draft;
}

} // namespace rimes::mail
