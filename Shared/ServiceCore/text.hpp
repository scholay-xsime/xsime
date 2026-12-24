#pragma once
#include <cstddef>
#include <string>
#include <string_view>

namespace xsime::service {

/// Whether these bytes are valid UTF-8: no overlong forms, surrogates or numbers
/// beyond U+10FFFF.
bool IsUtf8(std::string_view bytes);

/// The text without spaces, tabs and line breaks at either end, of any script.
std::string Trimmed(std::string_view text);
/// The same, at the start only.
std::string_view WithoutLeadingSpace(std::string_view text);

/// How many characters a person sees: an emoji of several parts is one.
std::size_t CharacterCount(std::string_view text);

/// The longest start of the text that fits in this many bytes, cut between characters.
std::string PrefixBytes(std::string_view text, std::size_t limit);

/// Whether the text has a control character (U+0000–U+001F, U+007F–U+009F).
bool HasControlCharacters(std::string_view text);

/// Fits a name into a device record and a sentence: no control characters, line
/// breaks or marks that change the direction of text, and at most 128 bytes.
std::string DisplayName(std::string_view name, std::string_view fallback);

} // namespace xsime::service
