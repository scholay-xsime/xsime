#pragma once
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace rimes::mail {

/// Converts `bytes` in `charset` (already normalized, e.g. "gb18030") to UTF-8.
/// Returns nullopt when the charset is unknown or the bytes are invalid in it.
using CharsetConverter = std::function<std::optional<std::string>(std::string_view bytes, const std::string& charset)>;

/// Installs the platform converter (iconv on Linux/macOS, MultiByteToWideChar on Windows).
/// UTF-8, US-ASCII and ISO-8859-1 work without one.
void SetCharsetConverter(CharsetConverter converter);
CharsetConverter IconvCharsetConverter();  // adapters/charset_iconv.cpp
CharsetConverter Win32CharsetConverter();  // adapters/charset_win32.cpp

/// Lowercases, strips quotes, and maps GBK/GB2312 aliases to GB18030 because
/// those senders routinely use characters outside their declared set.
std::string NormalizeCharset(std::string_view raw);
bool IsValidUtf8(std::string_view bytes);
/// Replaces invalid sequences with U+FFFD.
std::string LossyUtf8(std::string_view bytes);
std::optional<std::string> ConvertToUtf8(std::string_view bytes, std::string_view charset);
/// Declared charset, then UTF-8, then GB18030, then lossy UTF-8.
std::string DecodeText(std::string_view bytes, std::string_view charset);
/// Appends the UTF-8 encoding of a code point (invalid ones become U+FFFD).
void AppendUtf8(std::string& output, char32_t code_point);

} // namespace rimes::mail
