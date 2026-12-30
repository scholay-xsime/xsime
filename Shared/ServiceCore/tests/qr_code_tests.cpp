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
    {122, "4bd97527a98a1afc", "c58a66b1f325fbc9"},
    {152, "bbc8055240b52ee0", "f3d6516c38f95ada"},
    {180, "5a35aec49c7b8df0", "86362b5e9dc07a6f"},
    {213, "56cac15ccab1284c", "c9a63b224a460eb0"},
    {251, "069c2e026c091a30", "a75e993f4a293be0"},
    {287, "506445885eefd687", "60ab00738682e8a5"},
    {331, "ae7fb781ff45b4a3", "98d3995e317bc6ea"},
    {362, "62a4f37aac3a9d41", "58f74351b0909d6f"},
    {412, "c372d36f3067b2a0", "f4a0e6cf9acda73b"},
    {450, "a03355c39dafe0af", "7da6c833a4d3f480"},
    {504, "4a8b29490aeff604", "3036388fdf2607b9"},
    {560, "5c66bdfecff12c3c", "e353096a6ad20dc1"},
    {624, "eadea1e7e928e41c", "8ae5ba1c7cb6e9c9"},
    {666, "f4e69865065e3f63", "4513eb9be98aa64e"},
    {711, "46b9ba04d4a85c5a", "68524b91d20032fa"},
    {779, "04466c67974ef36d", "2fea1b7cc9b0df40"},
    {857, "480dfb5a59deb498", "159a18ffdf3537fa"},
    {911, "0fe317cd8d0eb583", "a18c8f8e1bad3ed6"},
    {997, "cd5b9aff061969d8", "397e91282da636df"},
    {1059, "7a325a3dfa716246", "8574810b6a8074e1"},
    {1125, "e2353d8df5733851", "aa14d0ab5dca14ad"},
    {1190, "a49611347d013c97", "c3c411f6b8be8343"},
    {1264, "1a19f56eda9c7e51", "adc7840868e93712"},
    {1370, "57306d9f7325a04b", "d8008f10ac1c7555"},
    {1452, "34666fd669fa02b4", "5587f58cd8dd2d5e"},
    {1538, "76ef5541ea178c75", "6c957e91d91fde88"},
    {1628, "45dbb91dd6d7a315", "827a760661be9c8c"},
    {1722, "c9ae12e8dc08b53e", "d8938d1830cdce78"},
    {1809, "281068a6a6ca67ad", "a9682cf6ae4ad7e8"},
    {1911, "8da65a1d21725a7c", "80496db5ca532077"},
    {1989, "755cffa01d4f4271", "62403da335d0c2ea"},
    {2099, "f858588520199d34", "334d703fb999a201"},
    {2213, "09047a64ee2b460f", "4f06708abae11ff1"},
    {2331, "af1f4a6a4ef5e75e", "ccbc6a5eaf80dcdb"},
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
        CHECK_EQ_MSG(next ? next->size : 0, size <= 177 ? size : 0, std::to_string(longest + 1) + " bytes");
    }
    CHECK_EQ(size, 181);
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
