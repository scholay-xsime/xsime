// Copyright 2026 scholay
// SPDX-License-Identifier: Apache-2.0
#include "text.hpp"
#include "grapheme_table.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <iterator>
#include <random>

namespace rimes::capsule_sync::text {
namespace {
constexpr std::uint32_t kInvalid = 0xffffffff;

std::uint32_t Next(std::string_view text, std::size_t* at) {
    const auto byte = [&](std::size_t index) { return static_cast<std::uint32_t>(static_cast<unsigned char>(text[index])); };
    const auto first = byte(*at);
    if (first < 0x80) { ++*at; return first; }
    const std::size_t length = first >= 0xf0 ? 4 : first >= 0xe0 ? 3 : 2;
    if (first < 0xc2 || first > 0xf4 || text.size() - *at < length) return kInvalid;
    auto code = first & (0x7fU >> length);
    for (std::size_t i = 1; i < length; ++i) {
        const auto next = byte(*at + i);
        if ((next & 0xc0) != 0x80) return kInvalid;
        code = (code << 6) | (next & 0x3f);
    }
    if ((length == 3 && code < 0x800) || (length == 4 && code < 0x10000) || code > 0x10ffff ||
        (code >= 0xd800 && code <= 0xdfff)) return kInvalid;
    *at += length;
    return code;
}

template <std::size_t N> bool In(const Range (&ranges)[N], std::uint32_t code) {
    const auto found = std::upper_bound(std::begin(ranges), std::end(ranges), code,
        [](std::uint32_t value, const Range& range) { return value < range.first; });
    return found != std::begin(ranges) && code <= std::prev(found)->last;
}
bool Control(std::uint32_t code) {
    return code < 0x20 || (code >= 0x7f && code < 0xa0) || code == 0xad || code == 0x61c || code == 0x180e ||
        code == 0x200b || code == 0x200e || code == 0x200f || (code >= 0x2028 && code <= 0x202e) ||
        (code >= 0x2060 && code <= 0x206f) || code == 0xfeff || (code >= 0xfff0 && code <= 0xfffb);
}
enum class Jamo { None, L, V, T, LV, LVT };
Jamo JamoOf(std::uint32_t code) {
    if ((code >= 0x1100 && code <= 0x115f) || (code >= 0xa960 && code <= 0xa97c)) return Jamo::L;
    if ((code >= 0x1160 && code <= 0x11a7) || (code >= 0xd7b0 && code <= 0xd7c6)) return Jamo::V;
    if ((code >= 0x11a8 && code <= 0x11ff) || (code >= 0xd7cb && code <= 0xd7fb)) return Jamo::T;
    if (code >= 0xac00 && code <= 0xd7a3) return (code - 0xac00) % 28 == 0 ? Jamo::LV : Jamo::LVT;
    return Jamo::None;
}
bool JamoJoin(Jamo left, Jamo right) {
    switch (left) {
    case Jamo::L: return right == Jamo::L || right == Jamo::V || right == Jamo::LV || right == Jamo::LVT;
    case Jamo::LV: case Jamo::V: return right == Jamo::V || right == Jamo::T;
    case Jamo::LVT: case Jamo::T: return right == Jamo::T;
    case Jamo::None: break;
    }
    return false;
}
bool Space(std::uint32_t code) {
    return code == 0x20 || code == 9 || code == 0xa0 || code == 0x1680 || (code >= 0x2000 && code <= 0x200b) ||
        code == 0x202f || code == 0x205f || code == 0x3000;
}
bool Newline(std::uint32_t code) {
    return (code >= 0xa && code <= 0xd) || code == 0x85 || code == 0x2028 || code == 0x2029;
}
std::string Trim(std::string_view text, bool newlines) {
    std::size_t begin = std::string_view::npos, end = 0;
    for (std::size_t at = 0; at < text.size();) {
        const auto start = at;
        const auto code = Next(text, &at);
        if (code == kInvalid) ++at;
        if (Space(code) || (newlines && Newline(code))) continue;
        if (begin == std::string_view::npos) begin = start;
        end = at;
    }
    return begin == std::string_view::npos ? std::string() : std::string(text.substr(begin, end - begin));
}
void Pretty(const nlohmann::json& value, std::size_t depth, std::string* out) {
    if (value.is_string()) { *out += EncodeJson(value.get_ref<const std::string&>()); return; }
    if (!value.is_object()) { *out += value.dump(); return; }
    *out += "{\n";
    bool first = true;
    for (auto item = value.begin(); item != value.end(); ++item) {
        if (!first) *out += ",\n";
        first = false;
        out->append(depth * 2 + 2, ' ');
        *out += EncodeJson(item.key()) + " : ";
        Pretty(item.value(), depth + 1, out);
    }
    *out += '\n';
    out->append(depth * 2, ' ');
    *out += '}';
}
bool Digit(char ch) { return ch >= '0' && ch <= '9'; }
} // namespace

bool ValidUtf8(std::string_view text) {
    for (std::size_t at = 0; at < text.size();)
        if (Next(text, &at) == kInvalid) return false;
    return true;
}

std::size_t Characters(std::string_view text) {
    std::size_t count = 0, flags = 0;
    std::uint32_t previous = 0;
    bool emoji = false, joiner = false; // an emoji base, then a joiner after it
    for (std::size_t at = 0; at < text.size();) {
        auto code = Next(text, &at);
        if (code == kInvalid) { ++at; code = 0xfffd; }
        const bool flag = code >= 0x1f1e6 && code <= 0x1f1ff;
        const bool extends = In(kJoinsPrevious, code), picture = In(kPictographic, code);
        bool joined = false;
        if (count) {
            if (previous == '\r' && code == '\n') joined = true;
            else if (Control(previous) || Control(code)) joined = false;
            else joined = extends || In(kJoinsNext, previous) || JamoJoin(JamoOf(previous), JamoOf(code)) ||
                (joiner && picture) || (flag && flags % 2 == 1);
        }
        if (!joined) ++count;
        flags = flag ? flags + 1 : 0;
        joiner = emoji && code == 0x200d;
        emoji = picture || (emoji && extends);
        previous = code;
    }
    return count;
}

std::string TrimSpaces(std::string_view text) { return Trim(text, false); }
std::string TrimSpacesAndNewlines(std::string_view text) { return Trim(text, true); }

std::vector<std::string> Lines(std::string_view text) {
    std::vector<std::string> result;
    std::size_t start = 0;
    for (std::size_t at = 0; at < text.size(); ++at) {
        if (text[at] != '\n' || (at && text[at - 1] == '\r')) continue;
        result.emplace_back(text.substr(start, at - start));
        start = at + 1;
    }
    result.emplace_back(text.substr(start));
    return result;
}
std::string Join(const std::vector<std::string>& parts, std::string_view separator) {
    std::string result;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i) result += separator;
        result += parts[i];
    }
    return result;
}

std::string EncodeJson(std::string_view value) {
    constexpr char hex[] = "0123456789abcdef";
    std::string result = "\"";
    for (const char ch : value) {
        switch (ch) {
        case '"': result += "\\\""; break;
        case '\\': result += "\\\\"; break;
        case '/': result += "\\/"; break;
        case '\b': result += "\\b"; break;
        case '\f': result += "\\f"; break;
        case '\n': result += "\\n"; break;
        case '\r': result += "\\r"; break;
        case '\t': result += "\\t"; break;
        default: {
            const auto byte = static_cast<unsigned char>(ch);
            if (byte < 0x20) { result += "\\u00"; result += hex[byte >> 4]; result += hex[byte & 15]; }
            else result += ch;
        }
        }
    }
    return result + '"';
}
std::optional<std::string> DecodeJson(std::string_view literal) {
    const auto value = nlohmann::json::parse(literal.begin(), literal.end(), nullptr, false);
    if (!value.is_string()) return {};
    return value.get<std::string>();
}
std::string PrettyJson(const nlohmann::json& value) {
    std::string result;
    Pretty(value, 0, &result);
    return result;
}

std::optional<std::string> Base64Decode(std::string_view text) {
    if (text.size() % 4) return {};
    std::string result;
    result.reserve(text.size() / 4 * 3);
    for (std::size_t at = 0; at < text.size(); at += 4) {
        std::uint32_t bits = 0;
        std::size_t padding = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            const char ch = text[at + i];
            std::uint32_t value = 0;
            if (ch >= 'A' && ch <= 'Z') value = static_cast<std::uint32_t>(ch - 'A');
            else if (ch >= 'a' && ch <= 'z') value = static_cast<std::uint32_t>(ch - 'a') + 26;
            else if (ch >= '0' && ch <= '9') value = static_cast<std::uint32_t>(ch - '0') + 52;
            else if (ch == '+') value = 62;
            else if (ch == '/') value = 63;
            else if (ch == '=' && i >= 2 && at + 4 == text.size()) ++padding;
            else return {};
            if (padding && ch != '=') return {};
            bits = (bits << 6) | value;
        }
        result += static_cast<char>((bits >> 16) & 0xff);
        if (padding < 2) result += static_cast<char>((bits >> 8) & 0xff);
        if (padding < 1) result += static_cast<char>(bits & 0xff);
    }
    return result;
}

std::string Sha256(std::string_view bytes) {
    static constexpr std::uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    std::array<std::uint32_t, 8> state = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                          0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    const auto rotate = [](std::uint32_t value, int count) { return (value >> count) | (value << (32 - count)); };
    const auto block = [&](const char* data) {
        std::array<std::uint32_t, 64> w{};
        for (std::size_t i = 0; i < 16; ++i)
            for (std::size_t j = 0; j < 4; ++j)
                w[i] = (w[i] << 8) | static_cast<unsigned char>(data[i * 4 + j]);
        for (std::size_t i = 16; i < 64; ++i)
            w[i] = w[i - 16] + (rotate(w[i - 15], 7) ^ rotate(w[i - 15], 18) ^ (w[i - 15] >> 3)) + w[i - 7] +
                (rotate(w[i - 2], 17) ^ rotate(w[i - 2], 19) ^ (w[i - 2] >> 10));
        auto s = state;
        for (std::size_t i = 0; i < 64; ++i) {
            const auto a = s[7] + (rotate(s[4], 6) ^ rotate(s[4], 11) ^ rotate(s[4], 25)) +
                ((s[4] & s[5]) ^ (~s[4] & s[6])) + k[i] + w[i];
            const auto b = (rotate(s[0], 2) ^ rotate(s[0], 13) ^ rotate(s[0], 22)) +
                ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
            s = {a + b, s[0], s[1], s[2], s[3] + a, s[4], s[5], s[6]};
        }
        for (std::size_t i = 0; i < 8; ++i) state[i] += s[i];
    };
    std::size_t at = 0;
    for (; bytes.size() - at >= 64; at += 64) block(bytes.data() + at);
    std::string tail(bytes.substr(at));
    tail += static_cast<char>(0x80);
    while (tail.size() % 64 != 56) tail += '\0';
    const auto bits = static_cast<std::uint64_t>(bytes.size()) * 8;
    for (int shift = 56; shift >= 0; shift -= 8) tail += static_cast<char>((bits >> shift) & 0xff);
    for (at = 0; at < tail.size(); at += 64) block(tail.data() + at);
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (const auto word : state)
        for (int shift = 28; shift >= 0; shift -= 4) result += hex[(word >> shift) & 15];
    return result;
}

std::optional<std::string> ParseUuid(std::string_view text) {
    if (text.size() != 36) return {};
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? ch != '-' : !(Digit(ch) || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'))) return {};
    }
    return Lower(std::string(text));
}
std::string RandomUuid() {
    constexpr char hex[] = "0123456789abcdef";
    std::random_device source;
    std::uniform_int_distribution<int> nibble(0, 15);
    std::string result;
    for (int i = 0; i < 36; ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) result += '-';
        else if (i == 14) result += '4';
        else result += hex[i == 19 ? (nibble(source) & 3) | 8 : nibble(source)];
    }
    return result;
}
std::string Upper(std::string text) {
    for (auto& ch : text) if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 32);
    return text;
}
std::string Lower(std::string text) {
    for (auto& ch : text) if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + 32);
    return text;
}

bool IsDate(std::string_view raw) {
    const auto text = TrimSpacesAndNewlines(raw);
    std::size_t at = 0;
    const auto number = [&](int minimum, int maximum) {
        const auto start = at;
        int value = 0;
        while (at < text.size() && Digit(text[at])) {
            if (at - start >= 9) return false;
            value = value * 10 + (text[at++] - '0');
        }
        return at > start && value >= minimum && value <= maximum;
    };
    const auto mark = [&](char ch) { return at < text.size() && text[at] == ch && ++at; };
    if (!number(0, 999999999) || !mark('-') || !number(1, 12) || !mark('-') || !number(1, 31) || !mark('T') ||
        !number(0, 24) || !mark(':') || !number(0, 59) || !mark(':') || !number(0, 59)) return false;
    if (mark('.')) {
        const auto start = at;
        while (at < text.size() && Digit(text[at])) ++at;
        if (at == start) return false;
    }
    while (at < text.size() && text[at] == ' ') ++at;
    if (mark('Z') || mark('z')) return true;
    const auto rest = std::string_view(text).substr(at);
    if (rest.substr(0, 3) == "GMT" || rest.substr(0, 3) == "UTC") return true;
    return rest.size() >= 2 && (rest[0] == '+' || rest[0] == '-') && Digit(rest[1]);
}
std::string IsoSeconds(std::int64_t milliseconds) {
    auto seconds = milliseconds / 1000;
    if (milliseconds % 1000 < 0) --seconds;
    auto days = seconds / 86400;
    auto rest = seconds % 86400;
    if (rest < 0) { rest += 86400; --days; }
    // Days to civil date, proleptic Gregorian.
    days += 719468;
    const auto era = (days >= 0 ? days : days - 146096) / 146097;
    const auto doe = days - era * 146097;
    const auto yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const auto doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const auto mp = (5 * doy + 2) / 153;
    const auto month = mp < 10 ? mp + 3 : mp - 9;
    const auto year = yoe + era * 400 + (month <= 2 ? 1 : 0);
    std::array<char, 96> buffer{};
    std::snprintf(buffer.data(), buffer.size(), "%04lld-%02lld-%02lldT%02lld:%02lld:%02lldZ",
                  static_cast<long long>(year), static_cast<long long>(month),
                  static_cast<long long>(doy - (153 * mp + 2) / 5 + 1), static_cast<long long>(rest / 3600),
                  static_cast<long long>(rest / 60 % 60), static_cast<long long>(rest % 60));
    return buffer.data();
}

#if defined(__cpp_char8_t)
std::string Utf8(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}
std::filesystem::path Path(std::string_view utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}
#else
std::string Utf8(const std::filesystem::path& path) { return path.u8string(); }
std::filesystem::path Path(std::string_view utf8) { return std::filesystem::u8path(utf8.begin(), utf8.end()); }
#endif
std::string Extension(const std::filesystem::path& path) {
    const auto name = Utf8(path.filename());
    const auto dot = name.rfind('.');
    return dot == std::string::npos || dot == 0 ? std::string() : Lower(name.substr(dot + 1));
}
} // namespace rimes::capsule_sync::text
