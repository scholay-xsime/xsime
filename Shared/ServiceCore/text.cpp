#include "text.hpp"
#include "unicode/grapheme_tables.generated.hpp"
#include <algorithm>
#include <cstdint>
#include <iterator>

namespace xsime::service {
namespace {
/// Reads one character's number and moves on. Returns false at the end, and for
/// bytes that are not UTF-8, which are then skipped one at a time.
bool Next(std::string_view text, std::size_t& offset, char32_t& point) {
    if (offset >= text.size()) return false;
    const auto byte = [&](std::size_t index) { return static_cast<std::uint8_t>(text[index]); };
    const std::uint8_t first = byte(offset);
    std::size_t length = 1;
    char32_t minimum = 0;
    if (first < 0x80) {
        point = first;
    } else if (first >= 0xC2 && first < 0xE0) {
        length = 2, minimum = 0x80, point = first & 0x1Fu;
    } else if (first >= 0xE0 && first < 0xF0) {
        length = 3, minimum = 0x800, point = first & 0x0Fu;
    } else if (first >= 0xF0 && first < 0xF5) {
        length = 4, minimum = 0x10000, point = first & 0x07u;
    } else {
        return false;
    }
    if (length > text.size() - offset) return false;
    for (std::size_t index = 1; index < length; ++index) {
        const std::uint8_t next = byte(offset + index);
        if ((next & 0xC0) != 0x80) return false;
        point = point << 6 | (next & 0x3Fu);
    }
    if (point < minimum || point > 0x10FFFF || (point >= 0xD800 && point < 0xE000)) return false;
    offset += length;
    return true;
}

bool IsControl(char32_t point) { return point < 0x20 || (point >= 0x7F && point < 0xA0); }

bool IsSpace(char32_t point) {
    return (point >= 0x09 && point <= 0x0D) || point == 0x20 || point == 0x85 || point == 0xA0 || point == 0x1680 || (point >= 0x2000 && point <= 0x200B)
           || point == 0x2028 || point == 0x2029 || point == 0x202F || point == 0x205F || point == 0x3000;
}

template <std::size_t Count> bool IsIn(const unicode::Range (&ranges)[Count], char32_t point) {
    const auto found = std::upper_bound(std::begin(ranges), std::end(ranges), point, [](char32_t value, const unicode::Range& range) { return value < range.first; });
    return found != std::begin(ranges) && point <= std::prev(found)->last;
}

enum class Syllable { None, Lead, Vowel, Tail, LeadVowel, Whole };

Syllable KindOfSyllable(char32_t point) {
    if ((point >= 0x1100 && point <= 0x115F) || (point >= 0xA960 && point <= 0xA97C)) return Syllable::Lead;
    if ((point >= 0x1160 && point <= 0x11A7) || (point >= 0xD7B0 && point <= 0xD7C6)) return Syllable::Vowel;
    if ((point >= 0x11A8 && point <= 0x11FF) || (point >= 0xD7CB && point <= 0xD7FB)) return Syllable::Tail;
    if (point >= 0xAC00 && point <= 0xD7A3) return (point - 0xAC00) % 28 == 0 ? Syllable::LeadVowel : Syllable::Whole;
    return Syllable::None;
}

/// Finds the ends of what a person takes for one character, after the rules of
/// Unicode's UAX #29, without those for a few scripts of India.
class Characters {
  public:
    explicit Characters(std::string_view text) : text_(text) {}

    /// Moves to the end of the next character. False at the end of the text.
    bool Advance() {
        char32_t point = 0;
        if (!Take(end_, point)) return false;
        bool in_picture = IsIn(unicode::kPictures, point);
        std::size_t flags = IsFlagLetter(point) ? 1 : 0;
        for (;;) {
            std::size_t next_end = end_;
            char32_t next = 0;
            if (!Take(next_end, next) || !Joins(point, next, in_picture, flags)) return true;
            if (IsFlagLetter(next)) ++flags;
            // A picture stays one across its marks, and another may follow a joiner.
            if (!IsIn(unicode::kJoined, next)) in_picture = in_picture && point == 0x200D;
            point = next;
            end_ = next_end;
        }
    }

    std::size_t end() const { return end_; }

  private:
    static bool IsFlagLetter(char32_t point) { return point >= 0x1F1E6 && point <= 0x1F1FF; }

    static bool Joins(char32_t point, char32_t next, bool in_picture, std::size_t flags) {
        if (point == 0x0D && next == 0x0A) return true;
        if (IsControl(point) || IsControl(next)) return false;
        if (IsIn(unicode::kJoined, next)) return true;
        if (point == 0x200D && in_picture && IsIn(unicode::kPictures, next)) return true;
        if (IsFlagLetter(point) && IsFlagLetter(next)) return flags % 2 == 1;
        const Syllable before = KindOfSyllable(point), after = KindOfSyllable(next);
        switch (before) {
        case Syllable::Lead: return after != Syllable::None && after != Syllable::Tail;
        case Syllable::LeadVowel:
        case Syllable::Vowel: return after == Syllable::Vowel || after == Syllable::Tail;
        case Syllable::Whole:
        case Syllable::Tail: return after == Syllable::Tail;
        case Syllable::None: return false;
        }
        return false;
    }

    /// A byte that is not UTF-8 counts as a character of its own.
    bool Take(std::size_t& offset, char32_t& point) const {
        if (offset >= text_.size()) return false;
        if (!Next(text_, offset, point)) {
            ++offset;
            point = 0xFFFD;
        }
        return true;
    }

    std::string_view text_;
    std::size_t end_ = 0;
};
} // namespace

bool IsUtf8(std::string_view bytes) {
    std::size_t offset = 0;
    char32_t point = 0;
    while (Next(bytes, offset, point)) {}
    return offset == bytes.size();
}

std::string Trimmed(std::string_view text) {
    std::size_t start = 0, end = 0, offset = 0;
    bool is_empty = true;
    while (offset < text.size()) {
        const std::size_t before = offset;
        char32_t point = 0xFFFD;
        if (!Next(text, offset, point)) ++offset;
        if (IsSpace(point)) continue;
        if (is_empty) start = before;
        is_empty = false;
        end = offset;
    }
    return std::string(text.substr(start, end - start));
}

std::string_view WithoutLeadingSpace(std::string_view text) {
    std::size_t start = 0, offset = 0;
    char32_t point = 0;
    while (Next(text, offset, point) && IsSpace(point)) start = offset;
    return text.substr(start);
}

std::size_t CharacterCount(std::string_view text) {
    Characters characters(text);
    std::size_t count = 0;
    while (characters.Advance()) ++count;
    return count;
}

std::string PrefixBytes(std::string_view text, std::size_t limit) {
    if (text.size() <= limit) return std::string(text);
    Characters characters(text);
    std::size_t end = 0;
    while (characters.Advance() && characters.end() <= limit) end = characters.end();
    return std::string(text.substr(0, end));
}

bool HasControlCharacters(std::string_view text) {
    std::size_t offset = 0;
    char32_t point = 0;
    while (Next(text, offset, point))
        if (IsControl(point)) return true;
    return false;
}

std::string DisplayName(std::string_view name, std::string_view fallback) {
    std::string clean;
    std::size_t offset = 0;
    while (offset < name.size()) {
        const std::size_t before = offset;
        char32_t point = 0;
        if (!Next(name, offset, point)) {
            // Not from a record, whose names are checked: a name the system gave.
            ++offset;
            continue;
        }
        const bool turns = point == 0x061C || point == 0x200E || point == 0x200F || (point >= 0x2028 && point <= 0x202E) || (point >= 0x2066 && point <= 0x2069);
        if (!turns && !IsControl(point)) clean.append(name.substr(before, offset - before));
    }
    const std::string shown = PrefixBytes(Trimmed(clean), 128);
    return shown.empty() ? std::string(fallback) : shown;
}

} // namespace xsime::service
