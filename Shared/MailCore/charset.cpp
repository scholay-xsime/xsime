#include "charset.hpp"
#include "text_util.hpp"
#include <mutex>

namespace rimes::mail {
namespace {
std::mutex& ConverterLock() {
    static std::mutex lock;
    return lock;
}
CharsetConverter& Converter() {
    static CharsetConverter converter;
    return converter;
}

// Returns the length of the valid UTF-8 sequence at `index`, or 0.
std::size_t SequenceLength(std::string_view bytes, std::size_t index) {
    const auto byte = static_cast<unsigned char>(bytes[index]);
    if (byte < 0x80) return 1;
    std::size_t length = 0;
    char32_t minimum = 0;
    char32_t value = 0;
    if ((byte & 0xE0) == 0xC0) { length = 2; minimum = 0x80; value = byte & 0x1F; }
    else if ((byte & 0xF0) == 0xE0) { length = 3; minimum = 0x800; value = byte & 0x0F; }
    else if ((byte & 0xF8) == 0xF0) { length = 4; minimum = 0x10000; value = byte & 0x07; }
    else return 0;
    if (index + length > bytes.size()) return 0;
    for (std::size_t offset = 1; offset < length; ++offset) {
        const auto next = static_cast<unsigned char>(bytes[index + offset]);
        if ((next & 0xC0) != 0x80) return 0;
        value = (value << 6) | (next & 0x3F);
    }
    if (value < minimum || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) return 0;
    return length;
}
} // namespace

void SetCharsetConverter(CharsetConverter converter) {
    std::lock_guard<std::mutex> guard(ConverterLock());
    Converter() = std::move(converter);
}

std::string NormalizeCharset(std::string_view raw) {
    std::string name = Lower(Trim(raw, "\"' \t"));
    if (name == "gb2312" || name == "gbk" || name == "x-gbk" || name == "cp936" || name == "euc-cn" ||
        name == "gb_2312-80" || name == "x-euc-cn" || name == "csgb2312" || name == "windows-936")
        return "gb18030";
    if (name == "ks_c_5601-1987") return "euc-kr";
    if (name.empty() || name == "us-ascii" || name == "ascii" || name == "utf8" || name == "unicode-1-1-utf-8")
        return "utf-8";
    if (name == "latin1" || name == "iso8859-1" || name == "iso_8859-1") return "iso-8859-1";
    return name;
}

bool IsValidUtf8(std::string_view bytes) {
    for (std::size_t index = 0; index < bytes.size();) {
        const std::size_t length = SequenceLength(bytes, index);
        if (length == 0) return false;
        index += length;
    }
    return true;
}

void AppendUtf8(std::string& output, char32_t code_point) {
    if (code_point > 0x10FFFF || (code_point >= 0xD800 && code_point <= 0xDFFF)) code_point = 0xFFFD;
    if (code_point < 0x80) {
        output.push_back(static_cast<char>(code_point));
    } else if (code_point < 0x800) {
        output.push_back(static_cast<char>(0xC0 | (code_point >> 6)));
        output.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
    } else if (code_point < 0x10000) {
        output.push_back(static_cast<char>(0xE0 | (code_point >> 12)));
        output.push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
        output.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
    } else {
        output.push_back(static_cast<char>(0xF0 | (code_point >> 18)));
        output.push_back(static_cast<char>(0x80 | ((code_point >> 12) & 0x3F)));
        output.push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
        output.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
    }
}

std::string LossyUtf8(std::string_view bytes) {
    std::string output;
    output.reserve(bytes.size());
    for (std::size_t index = 0; index < bytes.size();) {
        const std::size_t length = SequenceLength(bytes, index);
        if (length == 0) {
            AppendUtf8(output, 0xFFFD);
            ++index;
        } else {
            output.append(bytes.substr(index, length));
            index += length;
        }
    }
    return output;
}

std::optional<std::string> ConvertToUtf8(std::string_view bytes, std::string_view charset) {
    const std::string name = NormalizeCharset(charset);
    if (name == "utf-8") {
        if (IsValidUtf8(bytes)) return std::string(bytes);
        return std::nullopt;
    }
    if (name == "iso-8859-1") {
        std::string output;
        for (const char byte : bytes) AppendUtf8(output, static_cast<unsigned char>(byte));
        return output;
    }
    CharsetConverter converter;
    {
        std::lock_guard<std::mutex> guard(ConverterLock());
        converter = Converter();
    }
    if (!converter) return std::nullopt;
    auto converted = converter(bytes, name);
    if (converted && !IsValidUtf8(*converted)) return std::nullopt;
    return converted;
}

std::string DecodeText(std::string_view bytes, std::string_view charset) {
    if (auto text = ConvertToUtf8(bytes, charset)) return *text;
    if (IsValidUtf8(bytes)) return std::string(bytes);
    if (auto text = ConvertToUtf8(bytes, "gb18030")) return *text;
    return LossyUtf8(bytes);
}

} // namespace rimes::mail
