#include "bytes.hpp"
#include "text.hpp"
#include <array>

namespace xsime::service {
namespace {
constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

constexpr int ValueOf(char character) {
    for (int index = 0; index < 64; ++index)
        if (kAlphabet[index] == character) return index;
    return -1;
}
} // namespace

std::string ByteReader::Text(Bytes bytes) {
    if (!IsUtf8(bytes)) throw ProtocolError(Fault::Malformed);
    return bytes;
}

std::string Base64Encode(std::string_view bytes) {
    std::string out;
    out.reserve((bytes.size() * 4 + 2) / 3);
    std::uint32_t buffer = 0;
    int bits = 0;
    for (const char byte : bytes) {
        buffer = buffer << 8 | static_cast<std::uint8_t>(byte);
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            out.push_back(kAlphabet[buffer >> bits & 63]);
        }
    }
    if (bits > 0) out.push_back(kAlphabet[buffer << (6 - bits) & 63]);
    return out;
}

std::optional<Bytes> Base64Decode(std::string_view text) {
    static const auto values = [] {
        std::array<int, 256> table{};
        for (int byte = 0; byte < 256; ++byte) table[static_cast<std::size_t>(byte)] = ValueOf(static_cast<char>(byte));
        return table;
    }();
    if (text.size() % 4 == 1) return std::nullopt;
    Bytes out;
    out.reserve(text.size() * 3 / 4);
    std::uint32_t buffer = 0;
    int bits = 0;
    for (const char character : text) {
        const int value = values[static_cast<std::uint8_t>(character)];
        if (value < 0) return std::nullopt;
        buffer = buffer << 6 | static_cast<std::uint32_t>(value);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>(static_cast<std::uint8_t>(buffer >> bits)));
        }
    }
    // Unused trailing bits must be zero: only the spelling the encoder writes is accepted.
    if ((buffer & ((1u << bits) - 1)) != 0) return std::nullopt;
    return out;
}

} // namespace xsime::service
