// The pictures of qr_code.hpp against those of another encoder, the Python package `qrcode`,
// which was given the same bytes and the same mask.
#include "../crypto.hpp"
#include "../device_pairing.hpp"
#include "../qr_code.hpp"
#include "harness.hpp"

using namespace xsime::service;
using namespace xsime::service::testing;

namespace {
/// Row by row, as in the vectors.
std::string Picture(const QrCode& code, char dark = '1', char light = '0') {
    std::string picture;
    for (int y = 0; y < code.size; ++y)
        for (int x = 0; x < code.size; ++x) picture += code.At(x, y) ? dark : light;
    return picture;
}

/// The first eight bytes of the picture's SHA-256, in hex.
std::string Fingerprint(const std::optional<QrCode>& code) {
    if (!code) return "no code";
    std::string hex;
    for (const char byte : TheCrypto().Sha256(Picture(*code)).substr(0, 8))
        for (const int half : {static_cast<unsigned char>(byte) >> 4, byte & 15}) hex += "0123456789abcdef"[half];
    return hex;
}

std::string Text(std::size_t length) {
    std::string text;
    while (text.size() < length) text += "0123456789abcdef"[text.size() % 16];
    return text;
}

/// The longest text of each version, and the pictures of one byte less and of that one.
struct Version {
    std::size_t longest;
    const char *shorter, *full;
};
constexpr Version kVersions[] = {
    {14, "d6c6d8aaeff94643", "28a120473654230b"},
    {26, "6068a687fc25d4c5", "2986ea1948832aea"},
    {42, "fb7a48687e8d6d6b", "618f108b391380eb"},
    {62, "0de7a39a89e0da6c", "95fb957a0c547637"},
    {84, "b1e1b073a5be960f", "a8fbfcf7bb23b3da"},
    {106, "70fc80c8cc90e9d0", "67c282e846463d84"},
};
} // namespace

TEST(qr_code, ASmallOneIsDrawnModuleByModule) {
    const auto code = MakeQrCode("XSIME");
    REQUIRE(code.has_value());
    CHECK_EQ(code->size, 21);
    CHECK_EQ(Picture(*code, '#', '.'), std::string(
        "#######.#.....#######"
        "#.....#.###...#.....#"
        "#.###.#...#.#.#.###.#"
        "#.###.#.#..##.#.###.#"
        "#.###.#..#.#..#.###.#"
        "#.....#....##.#.....#"
        "#######.#.#.#.#######"
        "........##.##........"
        "#.##.###.#.##.#..#.##"
        "##..##..#######...##."
        "...##.##..##......###"
        "#.#.##..#..#..####.#."
        ".###.###..#.#..#..#.#"
        "........####..#..####"
        "#######.#####..#.#..."
        "#.....#.##.....#####."
        "#.###.#...#.######.##"
        "#.###.#.#.##..#.####."
        "#.###.#.##..#.##.##.."
        "#.....#..#...#.#....#"
        "#######.#.#..#.##...."));
}

TEST(qr_code, EveryVersionIsDrawnAsByAnotherEncoder) {
    int size = 21;
    for (const auto& [longest, shorter, full] : kVersions) {
        const auto code = MakeQrCode(Text(longest));
        REQUIRE(code.has_value());
        CHECK_EQ_MSG(code->size, size, std::to_string(longest) + " bytes");
        CHECK_EQ_MSG(Fingerprint(code), std::string(full), std::to_string(longest) + " bytes");
        CHECK_EQ_MSG(Fingerprint(MakeQrCode(Text(longest - 1))), std::string(shorter), std::to_string(longest - 1) + " bytes");
        size += 4;
        const auto next = MakeQrCode(Text(longest + 1));
        CHECK_EQ_MSG(next ? next->size : 0, size <= 41 ? size : 0, std::to_string(longest + 1) + " bytes");
    }
    CHECK_EQ(size, 45);
    CHECK(!MakeQrCode(Text(5000)));
}

TEST(qr_code, APairingCodeFits) {
    Bytes bytes;
    for (char i = 2; i < 50; ++i) bytes += i;
    const PairingCode code(*DeviceId::FromBytes(bytes.substr(PairingCode::kSecretLength)), bytes.substr(0, PairingCode::kSecretLength));
    CHECK_EQ(code.text(), std::string("XSIME-PAIR:AQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHyAhIiMkJSYnKCkqKywtLi8wMQ=="));
    const auto picture = MakeQrCode(code.text());
    REQUIRE(picture.has_value());
    CHECK_EQ(picture->size, 37);
    CHECK_EQ(Fingerprint(picture), std::string("12d39e7bfe8dd69b"));
}

TEST(qr_code, AllIsLightOutside) {
    const auto code = MakeQrCode("");
    REQUIRE(code.has_value());
    CHECK_EQ(code->size, 21);
    CHECK(code->At(0, 0) && code->At(20, 0) && code->At(0, 20));
    CHECK(!code->At(-1, 0) && !code->At(0, -1) && !code->At(21, 0) && !code->At(0, 21));
    CHECK(!QrCode().At(0, 0));
}
