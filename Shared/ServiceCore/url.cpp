#include "url.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace xsime::service {
namespace {
bool IsLetter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool IsDigit(char c) { return c >= '0' && c <= '9'; }

int HexValue(char c) {
    if (IsDigit(c)) return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string Lowercase(std::string text) {
    for (char& c : text)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return text;
}

bool IsAddressText(std::string_view text) {
    for (std::size_t index = 0; index < text.size(); ++index) {
        const char c = text[index];
        if (c == '%') {
            if (index + 2 >= text.size() || HexValue(text[index + 1]) < 0 || HexValue(text[index + 2]) < 0) return false;
        } else if (!IsLetter(c) && !IsDigit(c) && std::string_view("-._~:/?#[]@!$&'()*+,;=").find(c) == std::string_view::npos) {
            return false;
        }
    }
    return true;
}

std::string PercentDecode(std::string_view text) {
    std::string out;
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text[index] == '%' && index + 2 < text.size()) {
            const int high = HexValue(text[index + 1]), low = HexValue(text[index + 2]);
            if (high >= 0 && low >= 0) {
                out.push_back(static_cast<char>(static_cast<std::uint8_t>(high * 16 + low)));
                index += 2;
                continue;
            }
        }
        out.push_back(text[index]);
    }
    return out;
}
} // namespace

std::optional<Url> Url::Parse(std::string_view text) {
    if (!IsAddressText(text)) return std::nullopt;
    Url url;
    const auto colon = text.find(':');
    if (colon == std::string_view::npos || colon == 0 || !IsLetter(text[0])) return std::nullopt;
    for (const char c : text.substr(0, colon))
        if (!IsLetter(c) && !IsDigit(c) && c != '+' && c != '-' && c != '.') return std::nullopt;
    url.scheme = std::string(text.substr(0, colon));
    std::string_view rest = text.substr(colon + 1);
    if (const auto hash = rest.find('#'); hash != std::string_view::npos) {
        url.fragment = std::string(rest.substr(hash + 1));
        rest = rest.substr(0, hash);
    }
    if (const auto mark = rest.find('?'); mark != std::string_view::npos) {
        url.query = std::string(rest.substr(mark + 1));
        rest = rest.substr(0, mark);
    }
    if (rest.substr(0, 2) != "//") {
        url.path = std::string(rest);
        return url;
    }
    rest = rest.substr(2);
    const auto slash = std::min(rest.find('/'), rest.size());
    url.path = std::string(rest.substr(slash));
    std::string_view authority = rest.substr(0, slash);
    if (const auto at = authority.rfind('@'); at != std::string_view::npos) {
        url.has_user = true;
        authority = authority.substr(at + 1);
    }
    std::string_view port;
    if (!authority.empty() && authority[0] == '[') {
        const auto close = authority.find(']');
        if (close == std::string_view::npos) return std::nullopt;
        url.host = std::string(authority.substr(1, close - 1));
        const std::string_view after = authority.substr(close + 1);
        if (!after.empty() && after[0] != ':') return std::nullopt;
        if (!after.empty()) port = after.substr(1);
    } else {
        const auto last = authority.find(':');
        url.host = std::string(authority.substr(0, last));
        if (last != std::string_view::npos) port = authority.substr(last + 1);
        if (url.host.find_first_of("[]") != std::string::npos) return std::nullopt;
    }
    if (port.size() > 5 || !std::all_of(port.begin(), port.end(), IsDigit)) return std::nullopt;
    if (!port.empty() && std::stoi(std::string(port)) > 65535) return std::nullopt;
    url.port = std::string(port);
    return url;
}

std::string Url::Origin() const {
    const std::string name = Lowercase(host);
    std::string out = Lowercase(scheme) + "://" + (name.find(':') == std::string::npos ? name : "[" + name + "]");
    if (!port.empty()) out += ":" + port;
    return out;
}

std::vector<std::pair<std::string, std::string>> Url::QueryItems() const {
    std::vector<std::pair<std::string, std::string>> items;
    std::string_view rest = query ? std::string_view(*query) : std::string_view();
    while (!rest.empty()) {
        const auto end = std::min(rest.find('&'), rest.size());
        const std::string_view item = rest.substr(0, end);
        rest = rest.substr(std::min(end + 1, rest.size()));
        const auto equals = std::min(item.find('='), item.size());
        std::string name = PercentDecode(item.substr(0, equals));
        const bool is_known = std::any_of(items.begin(), items.end(), [&](const auto& known) { return known.first == name; });
        if (!is_known) items.emplace_back(std::move(name), PercentDecode(item.substr(std::min(equals + 1, item.size()))));
    }
    return items;
}

std::string PercentEncode(std::string_view text) {
    static constexpr char kDigits[] = "0123456789ABCDEF";
    std::string out;
    for (const char c : text) {
        if (IsLetter(c) || IsDigit(c) || c == '-' || c == '.' || c == '_' || c == '~') {
            out.push_back(c);
        } else {
            const auto byte = static_cast<std::uint8_t>(c);
            out.push_back('%');
            out.push_back(kDigits[byte >> 4]);
            out.push_back(kDigits[byte & 15]);
        }
    }
    return out;
}

} // namespace xsime::service
