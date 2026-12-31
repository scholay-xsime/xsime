#include "device_clipboard.hpp"
#include <algorithm>

namespace xsime::service {
namespace device_clipboard {
namespace {
/// Unicode's `White_Space`, which the document lists.
bool IsWhiteSpace(char32_t point) {
    return (point >= 0x09 && point <= 0x0D) || point == 0x20 || point == 0x85 || point == 0xA0 || point == 0x1680 || (point >= 0x2000 && point <= 0x200A)
           || point == 0x2028 || point == 0x2029 || point == 0x202F || point == 0x205F || point == 0x3000;
}

/// What an answer with these texts takes before it is filled up: its kind, the request's number,
/// status and count, and for each text its time, its length and its bytes.
constexpr std::size_t kHead = 1 + 16 + 1 + 1, kItemHead = 8 + 4;
} // namespace

bool IsBlank(std::string_view text) {
    for (std::size_t at = 0; at < text.size();) {
        const auto first = static_cast<std::uint8_t>(text[at]);
        const std::size_t length = first < 0x80 ? 1 : first < 0xE0 ? 2 : first < 0xF0 ? 3 : 4;
        // No white space is longer than three bytes, and what is cut off is not one either.
        if (length == 4 || length > text.size() - at) return false;
        char32_t point = length == 1 ? first : length == 2 ? first & 0x1Fu : first & 0x0Fu;
        for (std::size_t index = 1; index < length; ++index) point = point << 6 | (static_cast<std::uint8_t>(text[at + index]) & 0x3Fu);
        if (!IsWhiteSpace(point)) return false;
        at += length;
    }
    return true;
}

std::vector<std::size_t> Fit(const std::vector<DeviceClipboardItem>& offered, std::size_t max_items) {
    const std::size_t limit = std::min(max_items, kMaximumItems);
    std::vector<std::size_t> kept;
    std::size_t size = kHead;
    for (std::size_t index = 0; index < offered.size(); ++index) {
        const std::string& text = offered[index].text;
        if (IsBlank(text) || text.size() > kMaximumTextBytes) continue;
        if (std::any_of(kept.begin(), kept.end(), [&](std::size_t other) { return offered[other].text == text; })) continue;
        if (kept.size() >= limit) break;
        if (size + kItemHead + text.size() > kMaximumContentBytes) break;
        size += kItemHead + text.size();
        kept.push_back(index);
    }
    return kept;
}

std::vector<DeviceClipboardItem> Fitted(const std::vector<DeviceClipboardItem>& offered, std::size_t max_items) {
    std::vector<DeviceClipboardItem> out;
    for (const std::size_t index : Fit(offered, max_items)) out.push_back(offered[index]);
    return out;
}
} // namespace device_clipboard

std::string DeviceClipboardEvent::Line() const {
    std::string line = "clipboard-fetch id=" + id;
    if (!refusal) return line + " count=" + std::to_string(count);
    switch (*refusal) {
    case DeviceClipboardRefusal::Off: return line + " refused=off";
    case DeviceClipboardRefusal::NotPaired: return line + " refused=not_paired";
    case DeviceClipboardRefusal::Busy: return line + " refused=busy";
    case DeviceClipboardRefusal::Stale: return line + " refused=stale";
    case DeviceClipboardRefusal::Unavailable: return line + " refused=unavailable";
    case DeviceClipboardRefusal::Other: break;
    }
    return line + " refused=other";
}

const char* DeviceClipboardError::Name() const {
    switch (kind) {
    case Kind::Off: return "off";
    case Kind::NotPaired: return "notPaired";
    case Kind::Busy: return "busy";
    case Kind::Stale: return "stale";
    case Kind::Unavailable: return "unavailable";
    case Kind::Refused: return "refused";
    case Kind::NeedsUpdate: return "needsUpdate";
    case Kind::NoAnswer: return "noAnswer";
    case Kind::SignedOut: return "signedOut";
    case Kind::Membership: return "membership";
    case Kind::UnknownComputer: return "unknownComputer";
    case Kind::Pending: return "pending";
    case Kind::Storage: return "storage";
    case Kind::Service: break;
    }
    return "service";
}

} // namespace xsime::service
