// Windows adapter: charset conversion through MultiByteToWideChar code pages.
#include "../charset.hpp"
#include <windows.h>
#include <map>

namespace rimes::mail {
namespace {
UINT CodePage(const std::string& charset) {
    static const std::map<std::string, UINT> pages = {
        {"gb18030", 54936},     {"big5", 950},          {"big5-hkscs", 950},  {"shift_jis", 932},
        {"shift-jis", 932},     {"sjis", 932},          {"windows-31j", 932}, {"euc-jp", 20932},
        {"iso-2022-jp", 50220}, {"euc-kr", 949},        {"cp949", 949},       {"iso-2022-kr", 50225},
        {"koi8-r", 20866},      {"koi8-u", 21866},      {"utf-16", 1200},     {"utf-16le", 1200},
        {"utf-16be", 1201},     {"iso-8859-2", 28592},  {"iso-8859-3", 28593}, {"iso-8859-4", 28594},
        {"iso-8859-5", 28595},  {"iso-8859-6", 28596},  {"iso-8859-7", 28597}, {"iso-8859-8", 28598},
        {"iso-8859-9", 28599},  {"iso-8859-13", 28603}, {"iso-8859-15", 28605}, {"windows-874", 874},
        {"tis-620", 874},       {"windows-1250", 1250}, {"windows-1251", 1251}, {"windows-1252", 1252},
        {"windows-1253", 1253}, {"windows-1254", 1254}, {"windows-1255", 1255}, {"windows-1256", 1256},
        {"windows-1257", 1257}, {"windows-1258", 1258}, {"utf-7", 65000},
    };
    const auto found = pages.find(charset);
    return found == pages.end() ? 0 : found->second;
}
} // namespace

CharsetConverter Win32CharsetConverter() {
    return [](std::string_view bytes, const std::string& charset) -> std::optional<std::string> {
        const UINT page = CodePage(charset);
        if (page == 0) return std::nullopt;
        if (bytes.empty()) return std::string();
        if (bytes.size() > 0x7FFFFFFF) return std::nullopt;
        const int length = static_cast<int>(bytes.size());
        // MB_ERR_INVALID_CHARS is rejected by some code pages (50220, 65000).
        const DWORD flags = (page == 50220 || page == 50225 || page == 65000) ? 0 : MB_ERR_INVALID_CHARS;
        const int wide_length = MultiByteToWideChar(page, flags, bytes.data(), length, nullptr, 0);
        if (wide_length <= 0) return std::nullopt;
        std::wstring wide(static_cast<std::size_t>(wide_length), L'\0');
        MultiByteToWideChar(page, flags, bytes.data(), length, wide.data(), wide_length);
        const int utf8_length = WideCharToMultiByte(CP_UTF8, 0, wide.data(), wide_length, nullptr, 0, nullptr, nullptr);
        if (utf8_length <= 0) return std::nullopt;
        std::string output(static_cast<std::size_t>(utf8_length), '\0');
        WideCharToMultiByte(CP_UTF8, 0, wide.data(), wide_length, output.data(), utf8_length, nullptr, nullptr);
        return output;
    };
}

} // namespace rimes::mail
