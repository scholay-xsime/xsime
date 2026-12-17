// POSIX adapter: charset conversion through iconv (glibc, macOS libiconv).
#include "../charset.hpp"
#include <cerrno>
#include <iconv.h>

namespace rimes::mail {

CharsetConverter IconvCharsetConverter() {
    return [](std::string_view bytes, const std::string& charset) -> std::optional<std::string> {
        iconv_t descriptor = iconv_open("UTF-8", charset.c_str());
        if (descriptor == reinterpret_cast<iconv_t>(-1)) return std::nullopt;
        std::string output;
        output.resize(bytes.size() * 4 + 16);
        // iconv takes a non-const input pointer on some platforms.
        std::string input(bytes);
        char* in = input.data();
        std::size_t in_left = input.size();
        char* out = output.data();
        std::size_t out_left = output.size();
        bool ok = true;
        while (in_left > 0) {
            if (iconv(descriptor, &in, &in_left, &out, &out_left) == static_cast<std::size_t>(-1)) {
                if (errno == E2BIG) {
                    const std::size_t used = static_cast<std::size_t>(out - output.data());
                    output.resize(output.size() * 2);
                    out = output.data() + used;
                    out_left = output.size() - used;
                    continue;
                }
                ok = false;
                break;
            }
        }
        if (ok) iconv(descriptor, nullptr, nullptr, &out, &out_left);
        iconv_close(descriptor);
        if (!ok) return std::nullopt;
        output.resize(static_cast<std::size_t>(out - output.data()));
        return output;
    };
}

} // namespace rimes::mail
