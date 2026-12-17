#include "imap.hpp"
#include "charset.hpp"
#include "mime.hpp"
#include "text_util.hpp"
#include <algorithm>
#include <limits>

namespace rimes::mail {
namespace {

class Parser {
  public:
    explicit Parser(std::string_view bytes) : bytes_(bytes) {}

    std::optional<ImapValue> Next() {
        SkipSpace();
        if (index_ >= bytes_.size()) return std::nullopt;
        switch (bytes_[index_]) {
        case '(': {
            ++index_;
            std::vector<ImapValue> items;
            while (true) {
                SkipSpace();
                if (index_ >= bytes_.size()) return ImapValue::List(std::move(items));
                if (bytes_[index_] == ')') { ++index_; return ImapValue::List(std::move(items)); }
                auto item = Next();
                if (!item) return ImapValue::List(std::move(items));
                items.push_back(std::move(*item));
            }
        }
        case ')':
            ++index_;
            return Next();
        case '"': {
            ++index_;
            std::string output;
            while (index_ < bytes_.size() && bytes_[index_] != '"') {
                if (bytes_[index_] == '\\' && index_ + 1 < bytes_.size()) ++index_;
                output.push_back(bytes_[index_]);
                ++index_;
            }
            ++index_;
            return ImapValue::String(std::move(output));
        }
        case '{': {
            std::size_t cursor = index_ + 1;
            std::string digits;
            while (cursor < bytes_.size() && IsDigit(bytes_[cursor])) digits.push_back(bytes_[cursor++]);
            if (cursor < bytes_.size() && bytes_[cursor] == '+') ++cursor; // {n+}
            if (digits.empty() || digits.size() > 10 || cursor >= bytes_.size() || bytes_[cursor] != '}') return ReadAtom();
            ++cursor;
            if (cursor < bytes_.size() && bytes_[cursor] == '\r') ++cursor;
            if (cursor < bytes_.size() && bytes_[cursor] == '\n') ++cursor;
            const std::size_t count = static_cast<std::size_t>(std::stoull(digits));
            const std::size_t end = std::min(bytes_.size(), cursor + std::min(count, bytes_.size()));
            index_ = end;
            return ImapValue::String(std::string(bytes_.substr(cursor, end - cursor)));
        }
        default:
            return ReadAtom();
        }
    }

  private:
    void SkipSpace() {
        while (index_ < bytes_.size() && (bytes_[index_] == ' ' || bytes_[index_] == '\r' || bytes_[index_] == '\n')) ++index_;
    }

    ImapValue ReadAtom() {
        std::string output;
        int bracket = 0;
        while (index_ < bytes_.size()) {
            const char byte = bytes_[index_];
            if (byte == '[') ++bracket;
            if (byte == ']') bracket = std::max(0, bracket - 1);
            // Spaces and parentheses inside `BODY[HEADER.FIELDS (...)]` belong to the atom.
            if (bracket == 0 && (byte == ' ' || byte == '(' || byte == ')' || byte == '\r' || byte == '\n')) break;
            output.push_back(byte);
            ++index_;
        }
        if (output.empty()) { ++index_; return ImapValue::Atom(""); }
        if (EqualsIgnoreCase(output, "NIL")) return ImapValue{};
        return ImapValue::Atom(std::move(output));
    }

    std::string_view bytes_;
    std::size_t index_ = 0;
};

bool IsAscii(std::string_view text) {
    return std::all_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; });
}

std::string ParseNumberText(const ImapValue& value) { return value.IsText() ? value.text : std::string(); }

template <typename T>
std::optional<T> ToNumber(const std::string& text) {
    if (text.empty() || text.size() > 19 || !std::all_of(text.begin(), text.end(), IsDigit)) return std::nullopt;
    const unsigned long long value = std::stoull(text);
    if (value > static_cast<unsigned long long>(std::numeric_limits<T>::max())) return std::nullopt;
    return static_cast<T>(value);
}

} // namespace

std::vector<ImapValue> ParseImap(std::string_view response) {
    Parser parser(response);
    std::vector<ImapValue> values;
    while (auto value = parser.Next()) values.push_back(std::move(*value));
    return values;
}

void ImapSession::Connect(const std::string& host, std::uint16_t port, std::chrono::milliseconds timeout) {
    transport_.Connect(host, port, timeout);
    const std::string greeting = ReadResponse();
    if (!StartsWith(greeting, "* OK") && !StartsWith(greeting, "* PREAUTH"))
        throw MailError(ErrorKind::Server, std::string(Trim(greeting)));
    CaptureCapabilities(greeting);
}

void ImapSession::Login(const std::string& user, const std::string& password) {
    if (user.find_first_of("\r\n") != std::string::npos || password.find_first_of("\r\n") != std::string::npos ||
        password.find('\0') != std::string::npos)
        throw MailError(ErrorKind::Input, "邮箱地址或授权码含有换行符");
    try {
        std::vector<std::string> lines;
        if (IsAscii(user) && IsAscii(password)) {
            lines = Command("LOGIN " + Quote(user) + " " + Quote(password), "LOGIN");
        } else {
            // Non-ASCII credentials must travel as literals.
            const std::string tag = NextTag();
            auto literal = [&](const std::string& prefix, const std::string& value) {
                connection_.Write(prefix + "{" + std::to_string(value.size()) + "}\r\n");
                const std::string reply = ReadResponse();
                if (!StartsWith(reply, "+")) throw MailError(ErrorKind::Server, "LOGIN: " + std::string(Trim(reply)));
            };
            literal(tag + " LOGIN ", user);
            literal(user + " ", password);
            connection_.Write(password + "\r\n");
            while (true) {
                const std::string response = ReadResponse();
                if (StartsWith(response, tag + " ")) {
                    const auto rest = Trim(std::string_view(response).substr(tag.size() + 1));
                    if (!StartsWithIgnoreCase(rest, "OK")) throw MailError(ErrorKind::Server, "LOGIN: " + std::string(rest));
                    lines.push_back(response);
                    break;
                }
                lines.push_back(response);
            }
        }
        for (const auto& line : lines) CaptureCapabilities(line);
    } catch (const MailError& error) {
        if (error.kind() == ErrorKind::Server) throw MailError(ErrorKind::Authentication, error.detail());
        throw;
    }
    if (capabilities_.empty() || !capabilities_.count("ID")) {
        try {
            for (const auto& line : Command("CAPABILITY")) CaptureCapabilities(line);
        } catch (const MailError& error) {
            if (error.kind() != ErrorKind::Server) throw;
        }
    }
    // NetEase (163/126/yeah) refuses SELECT with "Unsafe Login" unless the client identifies itself.
    if (capabilities_.count("ID")) {
        try {
            Command(R"(ID ("name" "XSIME" "version" "1.0" "vendor" "scholay"))");
        } catch (const MailError& error) {
            if (error.kind() != ErrorKind::Server) throw;
        }
    }
}

ImapMailboxStatus ImapSession::Select(const std::string& mailbox, bool read_only) {
    const auto lines = Command(std::string(read_only ? "EXAMINE " : "SELECT ") + Quote(mailbox));
    ImapMailboxStatus status;
    for (const auto& line : lines) {
        const auto parts = SplitSpaces(line);
        if (parts.size() >= 3 && StartsWithIgnoreCase(parts[2], "EXISTS"))
            if (auto count = ToNumber<std::int64_t>(std::string(parts[1]))) status.exists = *count;
        if (auto value = BracketNumber("UIDVALIDITY", line)) status.uid_validity = *value;
        if (auto value = BracketNumber("UIDNEXT", line)) status.uid_next = *value;
    }
    selected_ = status;
    return status;
}

std::vector<ImapEnvelope> ImapSession::FetchRecentHeaders(int limit) {
    if (!selected_ || selected_->exists <= 0 || limit <= 0) return {};
    const std::int64_t first = std::max<std::int64_t>(1, selected_->exists - limit + 1);
    const auto lines = Command("FETCH " + std::to_string(first) + ":" + std::to_string(selected_->exists) +
                               " (UID FLAGS INTERNALDATE RFC822.SIZE BODY.PEEK[HEADER.FIELDS (FROM TO CC SUBJECT DATE "
                               "MESSAGE-ID CONTENT-TYPE)])");
    std::vector<ImapEnvelope> envelopes;
    for (const auto& line : lines)
        if (auto envelope = Envelope(line)) envelopes.push_back(std::move(*envelope));
    return envelopes;
}

ImapBody ImapSession::FetchBody(std::uint32_t uid, std::size_t maximum_bytes) {
    const auto lines = Command("UID FETCH " + std::to_string(uid) + " (UID RFC822.SIZE BODY.PEEK[]<0." +
                               std::to_string(maximum_bytes) + ">)");
    for (const auto& line : lines) {
        const auto attributes = FetchAttributes(line);
        if (!attributes) continue;
        std::optional<std::string> data;
        std::int64_t size = 0;
        std::uint32_t found_uid = 0;
        for (const auto& [key, value] : *attributes) {
            if (StartsWith(key, "BODY[") && value.kind != ImapValue::Kind::List) data = value.text;
            if (key == "RFC822.SIZE") size = ToNumber<std::int64_t>(ParseNumberText(value)).value_or(0);
            if (key == "UID") found_uid = ToNumber<std::uint32_t>(ParseNumberText(value)).value_or(0);
        }
        if (data && (found_uid == 0 || found_uid == uid))
            return {*data, size > static_cast<std::int64_t>(data->size())};
    }
    throw MailError(ErrorKind::Server, "邮件已不在服务器上");
}

void ImapSession::MarkSeen(std::uint32_t uid) {
    Command("UID STORE " + std::to_string(uid) + " +FLAGS.SILENT (\\Seen)");
}

std::vector<ImapListEntry> ImapSession::List() {
    std::vector<ImapListEntry> entries;
    for (const auto& line : Command(R"(LIST "" "*")"))
        if (auto entry = ListEntry(line)) entries.push_back(std::move(*entry));
    return entries;
}

std::optional<std::string> ImapSession::FindSentMailbox() {
    const auto entries = List();
    for (const auto& entry : entries)
        for (const auto& flag : entry.flags)
            if (EqualsIgnoreCase(flag, "\\Sent")) return entry.name;
    static const char* const known[] = {"Sent Messages", "Sent", "Sent Items", "Sent Mail", "[Gmail]/Sent Mail",
                                        "INBOX.Sent", "INBOX/Sent", "已发送", "已发送邮件", "已发邮件"};
    for (const char* name : known)
        for (const auto& entry : entries)
            if (EqualsIgnoreCase(entry.name, name) || DecodeModifiedUtf7(entry.name) == name) return entry.name;
    return std::nullopt;
}

void ImapSession::Append(const std::string& mailbox, std::string_view message, const std::string& flags) {
    const std::string tag = NextTag();
    std::string command = tag + " APPEND " + Quote(mailbox);
    if (!flags.empty()) command += " (" + flags + ")";
    command += " {" + std::to_string(message.size()) + "}\r\n";
    connection_.Write(command);
    while (true) {
        const std::string response = ReadResponse();
        if (StartsWith(response, "+")) break;
        if (StartsWith(response, tag + " "))
            throw MailError(ErrorKind::Server, "APPEND: " + std::string(Trim(std::string_view(response).substr(tag.size() + 1))));
    }
    connection_.Write(message);
    connection_.Write("\r\n");
    while (true) {
        const std::string response = ReadResponse();
        if (!StartsWith(response, tag + " ")) continue;
        const auto rest = Trim(std::string_view(response).substr(tag.size() + 1));
        if (StartsWithIgnoreCase(rest, "OK")) return;
        throw MailError(ErrorKind::Server, "APPEND: " + std::string(rest));
    }
}

std::vector<std::uint32_t> ImapSession::SearchMessageId(const std::string& message_id) {
    std::vector<std::uint32_t> uids;
    for (const auto& line : Command("UID SEARCH HEADER Message-ID " + Quote(message_id))) {
        const auto parts = SplitSpaces(line);
        if (parts.size() < 2 || parts[0] != "*" || !EqualsIgnoreCase(parts[1], "SEARCH")) continue;
        for (std::size_t index = 2; index < parts.size(); ++index)
            if (auto uid = ToNumber<std::uint32_t>(std::string(parts[index]))) uids.push_back(*uid);
    }
    return uids;
}

void ImapSession::Logout() {
    try {
        Command("LOGOUT");
    } catch (const MailError&) {
    }
    transport_.Close();
}

std::string ImapSession::NextTag() { return "X" + std::to_string(++tag_counter_); }

std::vector<std::string> ImapSession::Command(const std::string& text, const std::string& redacted) {
    const std::string tag = NextTag();
    connection_.Write(tag + " " + text + "\r\n");
    std::vector<std::string> untagged;
    while (true) {
        std::string response = ReadResponse();
        const std::string_view head = std::string_view(response).substr(0, std::min<std::size_t>(response.size(), 256));
        if (StartsWith(head, tag + " ")) {
            const auto rest = Trim(std::string_view(response).substr(tag.size() + 1));
            if (StartsWithIgnoreCase(rest, "OK")) {
                untagged.push_back(std::move(response)); // tagged OK may carry [CAPABILITY ...]
                return untagged;
            }
            const std::string label = redacted.empty() ? text.substr(0, std::min<std::size_t>(text.size(), 24)) : redacted;
            throw MailError(ErrorKind::Server, label + ": " + std::string(rest));
        }
        if (StartsWith(head, "+")) throw MailError(ErrorKind::Protocol, "意外的继续请求");
        untagged.push_back(std::move(response));
    }
}

std::string ImapSession::ReadResponse() {
    std::string response;
    while (true) {
        const std::string line = connection_.ReadLine();
        response += line;
        const auto count = TrailingLiteralLength(line);
        if (!count) return response;
        response += connection_.ReadBytes(*count);
    }
}

std::optional<std::size_t> ImapSession::TrailingLiteralLength(std::string_view line) {
    std::size_t end = line.size();
    while (end > 0 && (line[end - 1] == '\n' || line[end - 1] == '\r')) --end;
    if (end == 0 || line[end - 1] != '}') return std::nullopt;
    std::size_t start = end - 1;
    while (start > 0 && line[start - 1] != '{') --start;
    if (start == 0) return std::nullopt;
    std::string digits;
    for (const char c : line.substr(start, end - 1 - start))
        if (c != '+') digits.push_back(c);
    return ToNumber<std::size_t>(digits);
}

std::string ImapSession::Quote(std::string_view value) {
    std::string output = "\"";
    for (const char c : value) {
        if (c == '\\' || c == '"') output.push_back('\\');
        output.push_back(c);
    }
    output.push_back('"');
    return output;
}

std::optional<std::uint32_t> ImapSession::BracketNumber(std::string_view key, std::string_view text) {
    const std::string needle = "[" + std::string(key) + " ";
    const auto found = text.find(needle);
    if (found == std::string_view::npos) return std::nullopt;
    std::string digits;
    for (std::size_t index = found + needle.size(); index < text.size() && IsDigit(text[index]); ++index) digits.push_back(text[index]);
    return ToNumber<std::uint32_t>(digits);
}

void ImapSession::CaptureCapabilities(std::string_view text) {
    const std::string upper = Upper(text.substr(0, std::min<std::size_t>(text.size(), 4096)));
    const auto found = upper.find("CAPABILITY ");
    if (found == std::string::npos) return;
    std::size_t end = found + 11;
    while (end < upper.size() && upper[end] != ']' && upper[end] != '\r' && upper[end] != '\n') ++end;
    for (auto part : SplitSpaces(std::string_view(upper).substr(found + 11, end - found - 11))) capabilities_.emplace(part);
}

std::optional<std::vector<std::pair<std::string, ImapValue>>> ImapSession::FetchAttributes(std::string_view response) {
    const auto values = ParseImap(response);
    if (values.size() < 4 || values[0].kind != ImapValue::Kind::Atom || values[0].text != "*" || !values[2].IsText() ||
        Upper(values[2].text) != "FETCH" || values[3].kind != ImapValue::Kind::List)
        return std::nullopt;
    const auto& items = values[3].items;
    std::vector<std::pair<std::string, ImapValue>> pairs;
    for (std::size_t index = 0; index + 1 < items.size(); index += 2)
        pairs.emplace_back(Upper(items[index].IsText() ? items[index].text : ""), items[index + 1]);
    return pairs;
}

std::optional<ImapEnvelope> ImapSession::Envelope(std::string_view response) {
    const auto attributes = FetchAttributes(response);
    if (!attributes) return std::nullopt;
    ImapEnvelope result;
    for (const auto& [key, value] : *attributes) {
        if (key == "UID") result.uid = ToNumber<std::uint32_t>(ParseNumberText(value)).value_or(0);
        else if (key == "FLAGS") {
            if (value.kind == ImapValue::Kind::List)
                for (const auto& flag : value.items)
                    if (flag.IsText()) result.flags.push_back(flag.text);
        } else if (key == "RFC822.SIZE") result.size = ToNumber<std::int64_t>(ParseNumberText(value)).value_or(0);
        else if (key == "INTERNALDATE") result.internal_date = ParseDate(ParseNumberText(value));
        else if (StartsWith(key, "BODY[")) result.header = value.IsText() ? value.text : std::string();
    }
    if (result.uid == 0) return std::nullopt;
    return result;
}

std::optional<ImapListEntry> ImapSession::ListEntry(std::string_view response) {
    const auto values = ParseImap(response);
    if (values.size() < 5 || values[0].text != "*" || !EqualsIgnoreCase(values[1].text, "LIST") ||
        values[2].kind != ImapValue::Kind::List)
        return std::nullopt;
    ImapListEntry entry;
    for (const auto& flag : values[2].items)
        if (flag.IsText()) entry.flags.push_back(flag.text);
    entry.delimiter = values[3].IsText() ? values[3].text : "";
    if (!values[4].IsText()) return std::nullopt;
    entry.name = values[4].text;
    return entry;
}

std::string ImapSession::DecodeModifiedUtf7(std::string_view name) {
    std::string output;
    for (std::size_t index = 0; index < name.size(); ++index) {
        if (name[index] != '&') { output.push_back(name[index]); continue; }
        const auto end = name.find('-', index + 1);
        if (end == std::string_view::npos) { output.append(name.substr(index)); break; }
        if (end == index + 1) { output.push_back('&'); index = end; continue; }
        std::string encoded(name.substr(index + 1, end - index - 1));
        std::replace(encoded.begin(), encoded.end(), ',', '/');
        const std::string bytes = DecodeBase64(encoded);
        for (std::size_t offset = 0; offset + 1 < bytes.size(); offset += 2) {
            char32_t unit = (static_cast<unsigned char>(bytes[offset]) << 8) | static_cast<unsigned char>(bytes[offset + 1]);
            if (unit >= 0xD800 && unit <= 0xDBFF && offset + 3 < bytes.size()) {
                const char32_t low = (static_cast<unsigned char>(bytes[offset + 2]) << 8) | static_cast<unsigned char>(bytes[offset + 3]);
                if (low >= 0xDC00 && low <= 0xDFFF) {
                    unit = 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
                    offset += 2;
                }
            }
            AppendUtf8(output, unit);
        }
        index = end;
    }
    return output;
}

} // namespace rimes::mail
