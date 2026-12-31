#include "service_address.hpp"
#include "service_error.hpp"
#include <algorithm>
#include <vector>

namespace xsime::service::service_address {
namespace {
bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsHex(char c) { return IsDigit(c) || (c >= 'a' && c <= 'f'); }
bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

std::string Lowercase(std::string_view text) {
    std::string out(text);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

std::vector<std::string_view> Labels(std::string_view host) {
    std::vector<std::string_view> labels;
    for (;;) {
        const auto dot = host.find('.');
        labels.push_back(host.substr(0, dot));
        if (dot == std::string_view::npos) return labels;
        host = host.substr(dot + 1);
    }
}

/// Labels of letters, digits and hyphens, joined by single dots; 253 characters at most.
bool IsName(std::string_view host) {
    if (host.empty() || host.size() > 253) return false;
    for (const auto label : Labels(host)) {
        if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return false;
        if (!std::all_of(label.begin(), label.end(), [](char c) { return IsDigit(c) || (c >= 'a' && c <= 'z') || c == '-'; })) return false;
    }
    return true;
}

/// 1 to `most` digits as a number, or -1.
int Number(std::string_view digits, std::size_t most) {
    if (digits.empty() || digits.size() > most || !std::all_of(digits.begin(), digits.end(), IsDigit)) return -1;
    int value = 0;
    for (const char c : digits) value = value * 10 + (c - '0');
    return value;
}
} // namespace

bool IsOnOwnNetwork(std::string_view host) {
    if (!host.empty() && host.front() == '[') {
        if (host.size() < 2) return false;
        const std::string_view inside = host.substr(1, host.size() - 2);
        if (inside == "::1") return true;
        const std::string_view first = inside.substr(0, inside.find(':'));
        if (first.empty() || first.size() > 4 || !std::all_of(first.begin(), first.end(), IsHex)) return false;
        int value = 0;
        for (const char c : first) value = value * 16 + (IsDigit(c) ? c - '0' : c - 'a' + 10);
        return (value & 0xfe00) == 0xfc00 || (value & 0xffc0) == 0xfe80;
    }
    constexpr std::string_view kLocal = ".local";
    if (host == "localhost" || (host.size() > kLocal.size() && host.substr(host.size() - kLocal.size()) == kLocal)) return true;
    const auto parts = Labels(host);
    if (parts.size() != 4) return false;
    int numbers[4];
    for (std::size_t index = 0; index < 4; ++index) {
        const auto part = parts[index];
        numbers[index] = Number(part, 3);
        if (numbers[index] < 0 || numbers[index] > 255 || (part.size() > 1 && part.front() == '0')) return false;
    }
    const int a = numbers[0], b = numbers[1];
    return a == 127 || a == 10 || (a == 192 && b == 168) || (a == 169 && b == 254) || (a == 172 && b >= 16 && b <= 31) || (a == 100 && b >= 64 && b <= 127);
}

bool IsOnThisDevice(std::string_view host) {
    return host == "localhost" || host == "[::1]" || (host.rfind("127.", 0) == 0 && IsOnOwnNetwork(host));
}

std::string Normalize(std::string_view address, PlainHttp plain) {
    std::string_view text = address;
    while (!text.empty() && IsSpace(text.front())) text.remove_prefix(1);
    while (!text.empty() && (IsSpace(text.back()) || text.back() == '/')) text.remove_suffix(1);
    std::string scheme = "https";
    if (const auto mark = text.find("://"); mark != std::string_view::npos) {
        scheme = Lowercase(text.substr(0, mark));
        text = text.substr(mark + 3);
    }
    const bool is_ascii = std::all_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; });
    if ((scheme != "https" && scheme != "http") || !is_ascii) throw ServiceError::InvalidAddress();
    std::string host;
    bool has_port = false;
    std::string_view port;
    if (!text.empty() && text.front() == '[') {
        const auto close = text.find(']');
        if (close == std::string_view::npos) throw ServiceError::InvalidAddress();
        const std::string inside = Lowercase(text.substr(1, close - 1));
        const bool is_written = std::all_of(inside.begin(), inside.end(), [](char c) { return IsHex(c) || c == ':' || c == '.'; });
        if (inside.size() < 2 || inside.size() > 45 || inside.find(':') == std::string::npos || !is_written) throw ServiceError::InvalidAddress();
        host = "[" + inside + "]";
        const std::string_view after = text.substr(close + 1);
        if (!after.empty()) {
            if (after.front() != ':') throw ServiceError::InvalidAddress();
            has_port = true;
            port = after.substr(1);
        }
    } else {
        const auto colon = text.find(':');
        host = Lowercase(text.substr(0, colon));
        if (colon != std::string_view::npos) {
            has_port = true;
            port = text.substr(colon + 1);
        }
        if (!IsName(host)) throw ServiceError::InvalidAddress();
    }
    int number = 0;
    if (has_port) {
        number = Number(port, 5);
        if (number < 1 || number > 65535) throw ServiceError::InvalidAddress();
        if (number == (scheme == "https" ? 443 : 80)) number = 0;
    }
    if (scheme != "https" && !IsOnOwnNetwork(host)) throw ServiceError::InvalidAddress();
    if (scheme != "https" && (plain == PlainHttp::kNever || (plain == PlainHttp::kThisDevice && !IsOnThisDevice(host)))) throw ServiceError::AddressNeedsHttps();
    return scheme + "://" + host + (number ? ":" + std::to_string(number) : std::string());
}

bool IsOfficial(std::string_view address) {
    try {
        return Normalize(address) == kOfficial;
    } catch (const ServiceError&) {
        return false;
    }
}

std::string Shown(std::string_view address) {
    try {
        const std::string origin = Normalize(address);
        return origin.substr(origin.find("://") + 3);
    } catch (const ServiceError&) {
        return std::string(address);
    }
}

} // namespace xsime::service::service_address
