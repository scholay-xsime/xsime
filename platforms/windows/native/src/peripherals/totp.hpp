#pragma once
#include <Windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

// RFC 6238 codes, the same rules as CapsuleTOTP on the Mac and Linux: an
// otpauth://totp/ address, or a bare base32 seed under a label that says so.
namespace rimes::windows::peripherals::totp {
struct Parameters {
  std::string secret;
  int digits = 6, period = 30;
  Parameters() = default;
  Parameters(std::string s, int d, int p) : secret(std::move(s)), digits(d), period(p) {}
  Parameters(Parameters&&) = default;
  Parameters& operator=(Parameters&&) = default;
  Parameters(const Parameters&) = delete;
  Parameters& operator=(const Parameters&) = delete;
  ~Parameters() { if (!secret.empty()) SecureZeroMemory(secret.data(), secret.size()); }
};
inline std::string_view Trim(std::string_view text) {
  constexpr std::string_view space = " \t\r\n";
  const auto from = text.find_first_not_of(space);
  if (from == text.npos) return {};
  return text.substr(from, text.find_last_not_of(space) - from + 1);
}
inline std::string LowerAscii(std::string_view text) {
  std::string out(text);
  for (auto& c : out) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  return out;
}
inline std::optional<std::string> Base32(std::string_view input) {
  if (input.empty() || input.size() > 4096) return {};
  constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
  std::string output;
  std::uint32_t bits = 0;
  int count = 0;
  for (char c : input) {
    if (c == ' ' || c == '-' || c == '=') continue;
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
    const auto index = alphabet.find(c);
    if (index == alphabet.npos) return {};
    bits = (bits << 5) | static_cast<std::uint32_t>(index);
    count += 5;
    if (count >= 8) {
      count -= 8;
      output += static_cast<char>((bits >> count) & 255);
    }
  }
  if (output.empty()) return {};
  return output;
}
inline std::optional<std::string> DecodeUrl(std::string_view text) {
  std::string out;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] != '%') { out += text[i]; continue; }
    unsigned value = 0;
    if (i + 2 >= text.size()) return {};
    const auto end = text.data() + i + 3;
    if (std::from_chars(text.data() + i + 1, end, value, 16).ptr != end) return {};
    out += static_cast<char>(value);
    i += 2;
  }
  return out;
}
inline int Number(const std::string& value, int fallback) {
  int number = 0;
  const auto* start = value.data();
  const auto* end = start + value.size();
  if (start != end && *start == '+') ++start;
  const auto result = std::from_chars(start, end, number);
  return result.ec == std::errc{} && result.ptr == end ? number : fallback;
}
inline std::optional<Parameters> Parse(std::string_view label, std::string_view value) {
  if (value.size() > 16384) return {};
  const auto text = Trim(value);
  if (LowerAscii(text.substr(0, 15)) == "otpauth://totp/") {
    const auto at = text.find('?');
    if (at == text.npos) return {};
    auto rest = text.substr(at + 1);
    rest = rest.substr(0, rest.find('#'));
    std::map<std::string, std::string> query;
    while (!rest.empty()) {
      const auto amp = rest.find('&');
      const auto field = rest.substr(0, amp);
      const auto eq = field.find('=');
      const auto name = DecodeUrl(field.substr(0, eq));
      const auto content = DecodeUrl(eq == field.npos ? std::string_view{} : field.substr(eq + 1));
      if (!name || !content) return {};
      query.emplace(LowerAscii(*name), *content);
      if (amp == rest.npos) break;
      rest.remove_prefix(amp + 1);
    }
    if (query.contains("algorithm") && LowerAscii(query["algorithm"]) != "sha1") return {};
    auto secret = Base32(query["secret"]);
    const int digits = Number(query["digits"], 6), period = Number(query["period"], 30);
    if (!secret || digits < 6 || digits > 8 || period < 10 || period > 120) return {};
    return Parameters{std::move(*secret), digits, period};
  }
  const auto name = LowerAscii(label);
  for (const std::string_view term : {"totp", "2fa", "otp", "mfa", "两步验证", "二次验证", "动态码", "验证器"})
    if (name.find(term) != name.npos) {
      auto seed = Base32(text);
      if (!seed || seed->size() < 10) return {};
      return Parameters{std::move(*seed), 6, 30};
    }
  return {};
}
struct Code { std::string value; int remaining = 0; };
inline Code At(const Parameters& p, std::int64_t seconds) {
  if (seconds < 0 || p.digits < 6 || p.digits > 8 || p.period < 10 || p.period > 120 || p.secret.empty())
    throw std::runtime_error("动态码参数无效");
  std::array<UCHAR, 8> counter{};
  auto step = static_cast<std::uint64_t>(seconds / p.period);
  for (int i = 7; i >= 0; --i, step >>= 8) counter[static_cast<std::size_t>(i)] = static_cast<UCHAR>(step & 255);
  std::array<UCHAR, 20> mac{};
  BCRYPT_ALG_HANDLE algorithm = nullptr;
  BCRYPT_HASH_HANDLE hash = nullptr;
  bool ok = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA1_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG) >= 0 &&
      BCryptCreateHash(algorithm, &hash, nullptr, 0,
          reinterpret_cast<PUCHAR>(const_cast<char*>(p.secret.data())), static_cast<ULONG>(p.secret.size()), 0) >= 0 &&
      BCryptHashData(hash, counter.data(), static_cast<ULONG>(counter.size()), 0) >= 0 &&
      BCryptFinishHash(hash, mac.data(), static_cast<ULONG>(mac.size()), 0) >= 0;
  if (hash) BCryptDestroyHash(hash);
  if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
  if (!ok) throw std::runtime_error("动态码生成失败");
  const std::size_t offset = mac[19] & 15U;
  const std::uint32_t binary = (static_cast<std::uint32_t>(mac[offset] & 127U) << 24) |
      (static_cast<std::uint32_t>(mac[offset + 1]) << 16) |
      (static_cast<std::uint32_t>(mac[offset + 2]) << 8) | mac[offset + 3];
  std::uint32_t modulus = 1;
  for (int i = 0; i < p.digits; ++i) modulus *= 10;
  auto code = std::to_string(binary % modulus);
  SecureZeroMemory(mac.data(), mac.size());
  return {std::string(static_cast<std::size_t>(p.digits) - code.size(), '0') + code,
          p.period - static_cast<int>(seconds % p.period)};
}
// "TOTP：seed" as a password line; the label may be missing for an address.
struct Line { std::string label; Parameters parameters; };
inline std::optional<Line> ParseLine(std::string_view line) {
  line = Trim(line);
  if (auto whole = Parse("", line)) return Line{"动态码", std::move(*whole)};
  const auto ascii = line.find(':');
  const auto wide = line.find("：");
  const auto at = (std::min)(ascii, wide);
  if (at == line.npos) return {};
  const auto label = Trim(line.substr(0, at));
  auto parameters = Parse(label, line.substr(at + (at == wide ? std::string_view("：").size() : 1)));
  if (!parameters) return {};
  return Line{std::string(label), std::move(*parameters)};
}
// What the row shows: the code in two halves and how long it still lives.
inline std::string Display(const Line& line, std::int64_t seconds) {
  const auto code = At(line.parameters, seconds);
  const auto half = code.value.size() / 2;
  return line.label + "：" + code.value.substr(0, half) + " " + code.value.substr(half) + "  · " +
      std::to_string(code.remaining) + "s";
}
}  // namespace rimes::windows::peripherals::totp
