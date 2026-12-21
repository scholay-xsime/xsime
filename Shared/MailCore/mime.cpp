#include "mime.hpp"
#include "charset.hpp"
#include "text_util.hpp"
#include <algorithm>
#include <cstdio>

namespace rimes::mail {
namespace {

int HexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

int Base64Value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

// Unicode whitespace that Foundation's CharacterSet.whitespaces also strips.
std::size_t WhitespaceLength(std::string_view text, std::size_t index) {
    const auto byte = static_cast<unsigned char>(text[index]);
    if (byte == ' ' || byte == '\t') return 1;
    auto at = [&](std::size_t offset) {
        return index + offset < text.size() ? static_cast<unsigned char>(text[index + offset]) : 0;
    };
    if (byte == 0xC2 && at(1) == 0xA0) return 2;                     // U+00A0
    if (byte == 0xE3 && at(1) == 0x80 && at(2) == 0x80) return 3;     // U+3000
    if (byte == 0xE2 && at(1) == 0x80 && ((at(2) >= 0x80 && at(2) <= 0x8A) || at(2) == 0xAF)) return 3;
    if (byte == 0xE2 && at(1) == 0x81 && at(2) == 0x9F) return 3;     // U+205F
    if (byte == 0xE1 && at(1) == 0x9A && at(2) == 0x80) return 3;     // U+1680
    return 0;
}

bool IsBlank(std::string_view line) {
    for (std::size_t index = 0; index < line.size();) {
        const std::size_t length = WhitespaceLength(line, index);
        if (length == 0) return false;
        index += length;
    }
    return true;
}

std::string TrimWhitespace(std::string_view text) { return std::string(Trim(text, " \t")); }

struct WalkState {
    std::vector<std::string> plain;
    std::vector<std::string> html;
    std::vector<std::string> attachments;
    int parts = 0;
};

void Walk(const Header& header, std::string_view body, int depth, WalkState& state);

const char* const kMonths[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
const char* const kMonthNames[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
const char* const kWeekdays[] = {"Thu", "Fri", "Sat", "Sun", "Mon", "Tue", "Wed"}; // 1970-01-01 was a Thursday

std::int64_t DaysFromCivil(std::int64_t year, unsigned month, unsigned day) {
    year -= month <= 2;
    const std::int64_t era = (year >= 0 ? year : year - 399) / 400;
    const auto yoe = static_cast<unsigned>(year - era * 400);
    const unsigned doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

void CivilFromDays(std::int64_t days, std::int64_t& year, unsigned& month, unsigned& day) {
    days += 719468;
    const std::int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const auto doe = static_cast<unsigned>(days - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    day = doy - (153 * mp + 2) / 5 + 1;
    month = mp < 10 ? mp + 3 : mp - 9;
    year = static_cast<std::int64_t>(yoe) + era * 400 + (month <= 2);
}

bool AllDigits(std::string_view text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), IsDigit);
}

int ParseInt(std::string_view text) {
    int value = 0;
    for (const char c : text) value = value * 10 + (c - '0');
    return value;
}

} // namespace

std::optional<std::string> Header::Value(std::string_view name) const {
    for (const auto& field : fields)
        if (EqualsIgnoreCase(field.name, name)) return field.value;
    return std::nullopt;
}

std::pair<std::string, std::string> SplitHeaderAndBody(std::string_view data) {
    for (std::size_t index = 0; index < data.size(); ++index) {
        if (data[index] != '\n') continue;
        if (index + 1 < data.size() && data[index + 1] == '\n')
            return {std::string(data.substr(0, index)), std::string(data.substr(index + 2))};
        if (index + 2 < data.size() && data[index + 1] == '\r' && data[index + 2] == '\n')
            return {std::string(data.substr(0, index)), std::string(data.substr(index + 3))};
    }
    return {std::string(data), std::string()};
}

std::string DecodeRawHeaderBytes(std::string_view bytes) {
    if (IsValidUtf8(bytes)) return std::string(bytes);
    if (auto text = ConvertToUtf8(bytes, "gb18030")) return *text;
    return LossyUtf8(bytes);
}

Header ParseHeader(std::string_view data) {
    const std::string text = DecodeRawHeaderBytes(data);
    Header header;
    std::optional<HeaderField> current;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string_view line(text.data() + start, end - start);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        start = end + 1;
        if (line.empty()) continue;
        if (line.front() == ' ' || line.front() == '\t') {
            if (current) current->value += " " + TrimWhitespace(line);
            continue;
        }
        if (current) header.fields.push_back(*current);
        const auto colon = line.find(':');
        if (colon == std::string_view::npos) {
            current.reset();
            continue;
        }
        current = HeaderField{TrimWhitespace(line.substr(0, colon)), TrimWhitespace(line.substr(colon + 1))};
    }
    if (current) header.fields.push_back(*current);
    return header;
}

std::string DecodeWords(std::string_view value) {
    if (value.find("=?") == std::string_view::npos) return std::string(value);
    std::string result;
    std::size_t cursor = 0;
    std::size_t search = 0;
    bool previous_was_word = false;
    while (true) {
        const std::size_t start = value.find("=?", search);
        if (start == std::string_view::npos) break;
        // =?charset?mode?payload?=
        std::size_t index = start + 2;
        const std::size_t charset_start = index;
        while (index < value.size() && value[index] != '?' && !IsSpace(value[index])) ++index;
        if (index >= value.size() || value[index] != '?' || index == charset_start) { search = start + 1; continue; }
        std::string charset(value.substr(charset_start, index - charset_start));
        ++index;
        if (index + 1 >= value.size() || value[index + 1] != '?') { search = start + 1; continue; }
        const char mode = UpperAscii(value[index]);
        if (mode != 'B' && mode != 'Q') { search = start + 1; continue; }
        index += 2;
        const std::size_t payload_start = index;
        while (index < value.size() && value[index] != '?') ++index;
        if (index + 1 >= value.size() || value[index + 1] != '=') { search = start + 1; continue; }
        const std::string_view payload = value.substr(payload_start, index - payload_start);
        const std::size_t end = index + 2;

        const std::string_view between = value.substr(cursor, start - cursor);
        if (!(previous_was_word && Trim(between, " \t").empty())) result.append(between);
        if (const auto star = charset.find('*'); star != std::string::npos) charset.resize(star); // RFC 2231 language
        std::string bytes;
        if (mode == 'B') {
            bytes = DecodeBase64(payload);
        } else {
            std::string spaced(payload);
            std::replace(spaced.begin(), spaced.end(), '_', ' ');
            bytes = DecodeQuotedPrintable(spaced, true);
        }
        result += DecodeText(bytes, charset);
        cursor = end;
        search = end;
        previous_was_word = true;
    }
    result.append(value.substr(cursor));
    return result;
}

Address DisplayName(std::string_view raw) {
    const std::string decoded = std::string(Trim(DecodeWords(raw), " \t"));
    const auto open = decoded.rfind('<');
    const auto close = decoded.rfind('>');
    if (open != std::string::npos && close != std::string::npos && open < close) {
        std::string address = std::string(Trim(std::string_view(decoded).substr(open + 1, close - open - 1), " \t"));
        std::string name = std::string(Trim(Trim(std::string_view(decoded).substr(0, open), " \t"), "\"' "));
        return {name.empty() ? address : name, address};
    }
    return {decoded, decoded};
}

std::vector<Address> ParseAddressList(std::string_view raw) {
    std::vector<Address> result;
    std::string current;
    bool quoted = false;
    int angle = 0;
    int comment = 0;
    auto flush = [&] {
        const auto trimmed = Trim(current);
        if (!trimmed.empty()) {
            Address address = DisplayName(trimmed);
            // Group syntax `name: a@b, c@d;` — keep only real addresses.
            if (const auto colon = address.address.find(':');
                colon != std::string::npos && address.address.find('@') != std::string::npos) {
                address.address = std::string(Trim(std::string_view(address.address).substr(colon + 1), " \t"));
                if (address.name.find(':') != std::string::npos) address.name = address.address;
            }
            while (!address.address.empty() && address.address.back() == ';') address.address.pop_back();
            if (address.address.find('@') != std::string::npos) result.push_back(address);
        }
        current.clear();
    };
    for (std::size_t index = 0; index < raw.size(); ++index) {
        const char c = raw[index];
        if (c == '\\' && quoted && index + 1 < raw.size()) {
            current.push_back(c);
            current.push_back(raw[++index]);
            continue;
        }
        if (c == '"' && comment == 0) quoted = !quoted;
        else if (!quoted && c == '<') ++angle;
        else if (!quoted && c == '>' && angle > 0) --angle;
        else if (!quoted && c == '(') ++comment;
        else if (!quoted && c == ')' && comment > 0) --comment;
        if ((c == ',' || c == ';') && !quoted && angle == 0 && comment == 0) {
            flush();
            continue;
        }
        current.push_back(c);
    }
    flush();
    return result;
}

std::optional<std::int64_t> ParseDate(std::string_view raw) {
    std::string text(Trim(raw));
    if (text.empty()) return std::nullopt;
    if (const auto paren = text.find('('); paren != std::string::npos) text = std::string(Trim(std::string_view(text).substr(0, paren)));
    // `Tue,15 Dec` and `Tue, 15 Dec` both occur.
    if (const auto comma = text.find(','); comma != std::string::npos && comma < 12) text = text.substr(comma + 1);
    std::vector<std::string> tokens;
    for (auto part : SplitSpaces(text)) tokens.emplace_back(part);
    if (!tokens.empty() && tokens[0].size() >= 3 && IsAlpha(tokens[0][0]) && !AllDigits(tokens[0])) {
        // A weekday without a comma, or a leading month name is not supported.
        bool month = false;
        for (const auto* name : kMonths)
            if (StartsWithIgnoreCase(tokens[0], name)) month = true;
        if (!month) tokens.erase(tokens.begin());
    }
    if (!tokens.empty() && std::count(tokens[0].begin(), tokens[0].end(), '-') == 2) { // INTERNALDATE 15-Dec-2026
        const std::string first = tokens[0];
        const auto a = first.find('-');
        const auto b = first.find('-', a + 1);
        tokens.erase(tokens.begin());
        tokens.insert(tokens.begin(), {first.substr(0, a), first.substr(a + 1, b - a - 1), first.substr(b + 1)});
    }
    if (tokens.size() < 5) return std::nullopt;
    const std::string& day_text = tokens[0];
    const std::string& month_text = tokens[1];
    const std::string& year_text = tokens[2];
    const std::string& time_text = tokens[3];
    const std::string& zone_text = tokens[4];
    if (!AllDigits(day_text) || day_text.size() > 2 || !AllDigits(year_text) || year_text.size() < 2 || year_text.size() > 4)
        return std::nullopt;
    int month = 0;
    for (int index = 0; index < 12; ++index)
        if (month_text.size() >= 3 && EqualsIgnoreCase(std::string_view(month_text).substr(0, 3), kMonths[index])) month = index + 1;
    if (month == 0) return std::nullopt;
    int year = ParseInt(year_text);
    if (year_text.size() == 2) year += year < 50 ? 2000 : 1900;
    const int day = ParseInt(day_text);
    // HH:MM or HH:MM:SS
    int hour = 0, minute = 0, second = 0;
    {
        std::vector<std::string> parts;
        std::size_t start = 0;
        while (true) {
            const auto colon = time_text.find(':', start);
            parts.push_back(time_text.substr(start, colon == std::string::npos ? std::string::npos : colon - start));
            if (colon == std::string::npos) break;
            start = colon + 1;
        }
        if (parts.size() < 2 || parts.size() > 3) return std::nullopt;
        for (const auto& part : parts)
            if (!AllDigits(part) || part.size() > 2) return std::nullopt;
        hour = ParseInt(parts[0]);
        minute = ParseInt(parts[1]);
        if (parts.size() == 3) second = ParseInt(parts[2]);
    }
    if (day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60) return std::nullopt;
    int offset = 0;
    if ((zone_text[0] == '+' || zone_text[0] == '-') && zone_text.size() == 5 && AllDigits(zone_text.substr(1))) {
        offset = ParseInt(zone_text.substr(1, 2)) * 60 + ParseInt(zone_text.substr(3, 2));
        if (zone_text[0] == '-') offset = -offset;
    } else {
        static const std::pair<const char*, int> zones[] = {
            {"gmt", 0}, {"ut", 0}, {"utc", 0}, {"z", 0}, {"est", -300}, {"edt", -240}, {"cst", -360},
            {"cdt", -300}, {"mst", -420}, {"mdt", -360}, {"pst", -480}, {"pdt", -420}};
        bool found = false;
        for (const auto& zone : zones)
            if (EqualsIgnoreCase(zone_text, zone.first)) { offset = zone.second; found = true; }
        if (!found) {
            if (!std::all_of(zone_text.begin(), zone_text.end(), IsAlpha)) return std::nullopt;
            offset = 0; // RFC 5322: unknown zones are treated as -0000
        }
    }
    const std::int64_t days = DaysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
    return days * 86400 + hour * 3600 + minute * 60 + second - static_cast<std::int64_t>(offset) * 60;
}

std::string FormatDate(std::int64_t unix_seconds, int utc_offset_minutes) {
    const std::int64_t local = unix_seconds + static_cast<std::int64_t>(utc_offset_minutes) * 60;
    std::int64_t days = local / 86400;
    std::int64_t seconds = local % 86400;
    if (seconds < 0) { seconds += 86400; --days; }
    std::int64_t year = 0;
    unsigned month = 0, day = 0;
    CivilFromDays(days, year, month, day);
    const auto weekday = static_cast<std::size_t>(((days % 7) + 7) % 7);
    const int absolute = utc_offset_minutes < 0 ? -utc_offset_minutes : utc_offset_minutes;
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, "%s, %u %s %lld %02d:%02d:%02d %c%02d%02d", kWeekdays[weekday], day,
                  kMonthNames[month - 1], static_cast<long long>(year), static_cast<int>(seconds / 3600),
                  static_cast<int>((seconds / 60) % 60), static_cast<int>(seconds % 60),
                  utc_offset_minutes < 0 ? '-' : '+', absolute / 60, absolute % 60);
    return buffer;
}

Parameters ParseParameters(const std::optional<std::string>& value) {
    Parameters result;
    if (!value) return result;
    std::vector<std::string> parts;
    std::string current;
    bool quoted = false;
    for (const char c : *value) {
        if (c == '"') { quoted = !quoted; current.push_back(c); continue; }
        if (c == ';' && !quoted) { parts.push_back(current); current.clear(); continue; }
        current.push_back(c);
    }
    parts.push_back(current);
    result.main = Lower(Trim(parts.front(), " \t"));
    struct Piece { int index; std::string text; bool extended; };
    std::map<std::string, std::vector<Piece>> continuations;
    for (std::size_t index = 1; index < parts.size(); ++index) {
        const std::string& part = parts[index];
        const auto equals = part.find('=');
        if (equals == std::string::npos) continue;
        std::string name = Lower(Trim(std::string_view(part).substr(0, equals), " \t"));
        std::string raw(Trim(std::string_view(part).substr(equals + 1), " \t"));
        if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"') raw = raw.substr(1, raw.size() - 2);
        if (const auto star = name.find('*'); star != std::string::npos) { // RFC 2231
            const std::string base = name.substr(0, star);
            const std::string rest = name.substr(star + 1);
            const bool extended = rest.empty() || rest.back() == '*';
            const std::string digits(Trim(rest, "*"));
            const int position = AllDigits(digits) && digits.size() < 6 ? ParseInt(digits) : 0;
            continuations[base].push_back({position, raw, extended});
            continue;
        }
        result.values[name] = raw;
    }
    for (auto& [name, pieces] : continuations) {
        std::stable_sort(pieces.begin(), pieces.end(), [](const Piece& a, const Piece& b) { return a.index < b.index; });
        std::string charset = "utf-8";
        std::string bytes;
        for (std::size_t offset = 0; offset < pieces.size(); ++offset) {
            std::string text = pieces[offset].text;
            if (pieces[offset].extended) {
                if (offset == 0) {
                    const auto first = text.find('\'');
                    const auto second = first == std::string::npos ? std::string::npos : text.find('\'', first + 1);
                    if (second != std::string::npos) {
                        const std::string declared = text.substr(0, first);
                        if (!declared.empty()) charset = declared;
                        text = text.substr(second + 1);
                    }
                }
                bytes += PercentDecode(text);
            } else {
                bytes += text;
            }
        }
        result.values[name] = DecodeText(bytes, charset);
    }
    return result;
}

std::string PercentDecode(std::string_view text) {
    std::string output;
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text[index] == '%' && index + 2 < text.size() && HexValue(text[index + 1]) >= 0 && HexValue(text[index + 2]) >= 0) {
            output.push_back(static_cast<char>(HexValue(text[index + 1]) * 16 + HexValue(text[index + 2])));
            index += 2;
        } else {
            output.push_back(text[index]);
        }
    }
    return output;
}

namespace {
Parameters ContentType(const Header& header) {
    Parameters parsed = ParseParameters(header.Value("Content-Type"));
    if (parsed.main.empty()) parsed.main = "text/plain";
    return parsed;
}

void Walk(const Header& header, std::string_view body, int depth, WalkState& state) {
    state.parts += 1;
    if (depth > kMaximumMimeDepth || state.parts > kMaximumMimeParts) return;
    const Parameters type = ContentType(header);
    const Parameters disposition = ParseParameters(header.Value("Content-Disposition"));
    std::optional<std::string> filename = disposition.Get("filename");
    if (!filename) filename = type.Get("name");
    if (StartsWith(type.main, "multipart/")) {
        const auto boundary = type.Get("boundary");
        if (boundary && !boundary->empty()) {
            // text/plain wins over text/html at decode time; HTML stays as a fallback.
            for (const auto& part : SplitMultipart(body, *boundary)) {
                const auto [part_header, part_body] = SplitHeaderAndBody(part);
                Walk(ParseHeader(part_header), part_body, depth + 1, state);
            }
            return;
        }
    }
    if (type.main == "message/rfc822") {
        const std::string inner = DecodeTransfer(body, header.Value("Content-Transfer-Encoding"));
        const auto [inner_header, inner_body] = SplitHeaderAndBody(inner);
        Walk(ParseHeader(inner_header), inner_body, depth + 1, state);
        return;
    }
    const bool is_text = type.main == "text/plain" || type.main == "text/html";
    const bool is_attachment = disposition.main == "attachment" || (filename && !StartsWith(type.main, "text/"));
    if (is_attachment || !is_text) {
        if (filename) state.attachments.push_back(DecodeWords(*filename));
        else if (!StartsWith(type.main, "multipart/") && !is_text) state.attachments.push_back(type.main);
        return;
    }
    const std::string bytes = DecodeTransfer(body, header.Value("Content-Transfer-Encoding"));
    std::string charset = type.Get("charset").value_or("");
    if (charset.empty() && type.main == "text/html") charset = SniffHtmlCharset(bytes).value_or("");
    std::string text = DecodeText(bytes, charset);
    if (type.main == "text/html") state.html.push_back(std::move(text));
    else state.plain.push_back(std::move(text));
}
} // namespace

Decoded DecodeMessage(std::string_view message) {
    const auto [header, body] = SplitHeaderAndBody(message);
    WalkState state;
    Walk(ParseHeader(header), body, 0, state);
    Decoded decoded;
    std::string text;
    const auto plain = std::find_if(state.plain.begin(), state.plain.end(),
                                    [](const std::string& part) { return !Trim(part).empty(); });
    if (plain != state.plain.end()) {
        text = *plain;
    } else if (!state.html.empty()) {
        text = HtmlToText(state.html.front());
        decoded.was_html = true;
    } else if (!state.plain.empty()) {
        text = state.plain.front();
    }
    decoded.text = NormalizeText(text);
    decoded.attachments = std::move(state.attachments);
    return decoded;
}

std::vector<std::string> SplitMultipart(std::string_view body, std::string_view boundary) {
    const std::string delimiter = "--" + std::string(boundary);
    std::vector<std::string> parts;
    std::size_t search = 0;
    std::optional<std::size_t> part_start;
    while (true) {
        const std::size_t found = body.find(delimiter, search);
        if (found == std::string_view::npos) break;
        // Delimiters must start a line.
        if (found != 0 && body[found - 1] != '\n') { search = found + delimiter.size(); continue; }
        if (part_start) {
            std::size_t end = found;
            if (end > *part_start && body[end - 1] == '\n') --end;
            if (end > *part_start && body[end - 1] == '\r') --end;
            parts.emplace_back(body.substr(*part_start, std::max(*part_start, end) - *part_start));
        }
        std::size_t after = found + delimiter.size();
        if (after + 1 < body.size() && body[after] == '-' && body[after + 1] == '-') return parts; // closing --
        while (after < body.size() && body[after] != '\n') ++after;
        if (after < body.size()) ++after;
        part_start = after;
        search = after;
        if (parts.size() >= static_cast<std::size_t>(kMaximumMimeParts)) break;
    }
    if (part_start && *part_start < body.size()) parts.emplace_back(body.substr(*part_start)); // truncated body
    return parts;
}

std::string DecodeTransfer(std::string_view body, const std::optional<std::string>& encoding) {
    const std::string name = encoding ? Lower(Trim(*encoding, " \t")) : "";
    if (name == "base64") return DecodeBase64(body);
    if (name == "quoted-printable") return DecodeQuotedPrintable(body, false);
    return std::string(body);
}

std::string DecodeBase64(std::string_view data) {
    std::string cleaned;
    cleaned.reserve(data.size());
    for (const char c : data)
        if (Base64Value(c) >= 0) cleaned.push_back(c);
    // Truncated partial fetches may end mid-quantum; drop the incomplete tail.
    if (cleaned.size() % 4 == 1) cleaned.pop_back();
    std::string output;
    output.reserve(cleaned.size() / 4 * 3 + 3);
    std::uint32_t accumulator = 0;
    int bits = 0;
    for (const char c : cleaned) {
        accumulator = (accumulator << 6) | static_cast<std::uint32_t>(Base64Value(c));
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            output.push_back(static_cast<char>((accumulator >> bits) & 0xFF));
        }
    }
    return output;
}

std::string EncodeBase64(std::string_view data, std::size_t line_length) {
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string output;
    output.reserve((data.size() + 2) / 3 * 4 + (line_length ? data.size() / line_length * 2 + 2 : 0));
    std::size_t column = 0;
    auto put = [&](char c) {
        if (line_length && column == line_length) { output += "\r\n"; column = 0; }
        output.push_back(c);
        ++column;
    };
    std::size_t index = 0;
    for (; index + 2 < data.size(); index += 3) {
        const std::uint32_t value = (static_cast<unsigned char>(data[index]) << 16) |
                                    (static_cast<unsigned char>(data[index + 1]) << 8) |
                                    static_cast<unsigned char>(data[index + 2]);
        put(alphabet[(value >> 18) & 63]); put(alphabet[(value >> 12) & 63]);
        put(alphabet[(value >> 6) & 63]); put(alphabet[value & 63]);
    }
    if (index < data.size()) {
        std::uint32_t value = static_cast<std::uint32_t>(static_cast<unsigned char>(data[index])) << 16;
        const bool two = index + 1 < data.size();
        if (two) value |= static_cast<std::uint32_t>(static_cast<unsigned char>(data[index + 1])) << 8;
        put(alphabet[(value >> 18) & 63]); put(alphabet[(value >> 12) & 63]);
        put(two ? alphabet[(value >> 6) & 63] : '='); put('=');
    }
    return output;
}

std::string DecodeQuotedPrintable(std::string_view data, bool) {
    std::string output;
    output.reserve(data.size());
    for (std::size_t index = 0; index < data.size();) {
        const char byte = data[index];
        if (byte == '=') {
            if (index + 1 < data.size() && data[index + 1] == '\n') { index += 2; continue; }
            if (index + 2 < data.size() && data[index + 1] == '\r' && data[index + 2] == '\n') { index += 3; continue; }
            if (index + 2 < data.size() && HexValue(data[index + 1]) >= 0 && HexValue(data[index + 2]) >= 0) {
                output.push_back(static_cast<char>(HexValue(data[index + 1]) << 4 | HexValue(data[index + 2])));
                index += 3;
                continue;
            }
        }
        output.push_back(byte);
        ++index;
    }
    return output;
}

std::optional<std::string> SniffHtmlCharset(std::string_view html) {
    const std::string head = Lower(html.substr(0, std::min<std::size_t>(html.size(), 2048)));
    std::size_t search = 0;
    while (true) {
        const std::size_t found = head.find("charset", search);
        if (found == std::string::npos) return std::nullopt;
        std::size_t index = found + 7;
        while (index < head.size() && IsSpace(head[index])) ++index;
        if (index < head.size() && head[index] == '=') {
            ++index;
            while (index < head.size() && IsSpace(head[index])) ++index;
            if (index < head.size() && (head[index] == '"' || head[index] == '\'')) ++index;
            const std::size_t start = index;
            while (index < head.size() && (IsAlpha(head[index]) || IsDigit(head[index]) || head[index] == '_' || head[index] == '-')) ++index;
            if (index > start) return head.substr(start, index - start);
        }
        search = found + 1;
    }
}

std::string HtmlToText(std::string_view html) {
    auto is_word = [](char c) { return IsAlpha(c) || IsDigit(c) || c == '_'; };
    std::string text;
    text.reserve(html.size());
    std::size_t index = 0;
    while (index < html.size()) {
        const char c = html[index];
        if (c != '<') { text.push_back(c); ++index; continue; }
        if (html.compare(index, 4, "<!--") == 0) {
            const std::size_t end = html.find("-->", index + 4);
            if (end != std::string_view::npos) { index = end + 3; continue; }
        }
        std::size_t cursor = index + 1;
        const bool closing = cursor < html.size() && html[cursor] == '/';
        if (closing) ++cursor;
        const std::size_t name_start = cursor;
        while (cursor < html.size() && (IsAlpha(html[cursor]) || IsDigit(html[cursor]))) ++cursor;
        const std::string name = Lower(html.substr(name_start, cursor - name_start));
        const std::size_t tag_end = html.find('>', index + 1);
        if (tag_end == std::string_view::npos || tag_end == index + 1) { text.push_back(c); ++index; continue; }
        const std::string_view rest = html.substr(cursor, tag_end - cursor);
        const bool boundary = cursor >= html.size() || !is_word(html[cursor]);
        if (!closing && boundary && (name == "script" || name == "style" || name == "head" || name == "title")) {
            // Skip through the matching </name\s*>.
            std::size_t search = tag_end + 1;
            std::size_t skip_to = std::string_view::npos;
            while (true) {
                const std::size_t close = FindIgnoreCase(html, "</" + name, search);
                if (close == std::string_view::npos) break;
                std::size_t after = close + 2 + name.size();
                while (after < html.size() && IsSpace(html[after])) ++after;
                if (after < html.size() && html[after] == '>') { skip_to = after + 1; break; }
                search = close + 1;
            }
            if (skip_to != std::string_view::npos) { index = skip_to; continue; }
        }
        const bool rest_blank = Trim(rest).empty();
        if (!closing && name == "br" && (rest_blank || Trim(rest) == "/")) text.push_back('\n');
        else if (closing && rest_blank &&
                 (name == "p" || name == "div" || name == "tr" || name == "li" || name == "blockquote" ||
                  name == "table" || name == "section" || name == "article" ||
                  (name.size() == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '6')))
            text.push_back('\n');
        else if (!closing && name == "li" && boundary) text += "• ";
        else if (closing && rest_blank && (name == "td" || name == "th")) text.push_back('\t');
        index = tag_end + 1;
    }
    return DecodeEntities(text);
}

std::string DecodeEntities(std::string_view text) {
    if (text.find('&') == std::string_view::npos) return std::string(text);
    static const std::map<std::string, std::string> named = {
        {"nbsp", " "}, {"amp", "&"}, {"lt", "<"}, {"gt", ">"}, {"quot", "\""}, {"apos", "'"}, {"#39", "'"},
        {"mdash", "—"}, {"ndash", "–"}, {"hellip", "…"}, {"copy", "©"}, {"reg", "®"}, {"middot", "·"},
        {"ldquo", "“"}, {"rdquo", "”"}, {"lsquo", "‘"}, {"rsquo", "’"}, {"yen", "¥"}, {"times", "×"},
        {"zwnj", ""}, {"zwj", ""}};
    std::string result;
    result.reserve(text.size());
    std::size_t index = 0;
    while (index < text.size()) {
        if (text[index] != '&') { result.push_back(text[index++]); continue; }
        const std::size_t semicolon = text.find(';', index + 1);
        if (semicolon == std::string_view::npos || semicolon - index > 9) { result.push_back(text[index++]); continue; }
        const std::string_view entity = text.substr(index + 1, semicolon - index - 1);
        std::optional<std::string> replacement;
        bool valid = false;
        if (entity.size() >= 2 && entity[0] == '#' && (entity[1] == 'x' || entity[1] == 'X')) {
            const auto digits = entity.substr(2);
            valid = !digits.empty() && digits.size() <= 6 &&
                    std::all_of(digits.begin(), digits.end(), [](char c) { return HexValue(c) >= 0; });
            if (valid) {
                char32_t value = 0;
                for (const char c : digits) value = value * 16 + static_cast<char32_t>(HexValue(c));
                if (value <= 0x10FFFF && !(value >= 0xD800 && value <= 0xDFFF)) { std::string s; AppendUtf8(s, value); replacement = s; }
            }
        } else if (!entity.empty() && entity[0] == '#') {
            const auto digits = entity.substr(1);
            valid = AllDigits(digits) && digits.size() <= 7;
            if (valid) {
                char32_t value = 0;
                for (const char c : digits) value = value * 10 + static_cast<char32_t>(c - '0');
                if (value <= 0x10FFFF && !(value >= 0xD800 && value <= 0xDFFF)) { std::string s; AppendUtf8(s, value); replacement = s; }
            }
        } else {
            valid = entity.size() >= 2 && entity.size() <= 8 && std::all_of(entity.begin(), entity.end(), IsAlpha);
        }
        if (!valid) { result.push_back(text[index++]); continue; }
        if (!replacement) {
            const auto found = named.find(Lower(entity));
            if (found != named.end()) replacement = found->second;
        }
        result += replacement ? *replacement : std::string(text.substr(index, semicolon - index + 1));
        index = semicolon + 1;
    }
    return result;
}

std::string NormalizeText(std::string_view input) {
    std::string text = ReplaceAll(std::string(input), "\r\n", "\n");
    std::replace(text.begin(), text.end(), '\r', '\n');
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (true) {
        const std::size_t end = text.find('\n', start);
        std::string line = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
        while (!line.empty()) {
            if (line.back() == ' ' || line.back() == '\t') line.pop_back();
            else if (line.size() >= 2 && static_cast<unsigned char>(line[line.size() - 2]) == 0xC2 &&
                     static_cast<unsigned char>(line.back()) == 0xA0) line.resize(line.size() - 2);
            else break;
        }
        lines.push_back(std::move(line));
        if (end == std::string::npos) break;
        start = end + 1;
    }
    std::vector<std::string> collapsed;
    int blank = 0;
    for (auto& line : lines) {
        if (IsBlank(line)) {
            if (++blank > 1) continue;
            collapsed.emplace_back();
            continue;
        }
        blank = 0;
        collapsed.push_back(std::move(line));
    }
    std::size_t first = 0;
    while (first < collapsed.size() && collapsed[first].empty()) ++first;
    std::size_t last = collapsed.size();
    while (last > first && collapsed[last - 1].empty()) --last;
    std::string output;
    for (std::size_t index = first; index < last; ++index) {
        if (index > first) output.push_back('\n');
        output += collapsed[index];
    }
    return output;
}

} // namespace rimes::mail
