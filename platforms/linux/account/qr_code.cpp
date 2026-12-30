#include "qr_code.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <vector>

// ISO/IEC 18004 for the one size: 37 modules a side, 134 codewords, of them 86 for the data in
// two blocks of 43, each with 24 for error correction, and one alignment pattern at (30, 30).
namespace rimes::account {
namespace {
constexpr int kBlocks = 2, kBlockData = 43, kBlockCheck = 24;
constexpr int kAlignment = 30;
using Bytes = std::vector<std::uint8_t>;

std::uint8_t Multiply(std::uint8_t a, std::uint8_t b) {
    int product = 0;
    for (int bit = 7; bit >= 0; --bit) {
        product = (product << 1) ^ ((product >> 7) * 0x11D);
        if (b >> bit & 1) product ^= a;
    }
    return static_cast<std::uint8_t>(product);
}
// Reed-Solomon: the rest of the division by (x - 1)(x - 2)(x - 4)…
Bytes Check(const std::uint8_t* data) {
    Bytes divisor(kBlockCheck);
    divisor.back() = 1;
    std::uint8_t root = 1;
    for (int i = 0; i < kBlockCheck; ++i) {
        for (int j = 0; j < kBlockCheck; ++j) {
            divisor[j] = Multiply(divisor[j], root);
            if (j + 1 < kBlockCheck) divisor[j] ^= divisor[j + 1];
        }
        root = Multiply(root, 2);
    }
    Bytes rest(kBlockCheck);
    for (int i = 0; i < kBlockData; ++i) {
        const std::uint8_t factor = data[i] ^ rest.front();
        rest.erase(rest.begin());
        rest.push_back(0);
        for (int j = 0; j < kBlockCheck; ++j) rest[j] ^= Multiply(divisor[j], factor);
    }
    return rest;
}
Bytes Codewords(const std::string& text) {
    Bytes data;
    int filled = 0;
    const auto put = [&](unsigned value, int bits) {
        while (bits-- > 0) {
            if (filled++ % 8 == 0) data.push_back(0);
            data.back() = static_cast<std::uint8_t>(data.back() << 1 | (value >> bits & 1));
        }
    };
    put(0b0100, 4); // bytes
    put(static_cast<unsigned>(text.size()), 8);
    for (const unsigned char byte : text) put(byte, 8);
    put(0, 4); // the end, which also fills the last byte
    for (std::uint8_t pad = 0xEC; data.size() < kBlocks * kBlockData; pad ^= 0xEC ^ 0x11) data.push_back(pad);

    const Bytes checks[kBlocks] = {Check(data.data()), Check(data.data() + kBlockData)};
    Bytes all;
    for (int i = 0; i < kBlockData; ++i)
        for (int block = 0; block < kBlocks; ++block) all.push_back(data[block * kBlockData + i]);
    for (int i = 0; i < kBlockCheck; ++i)
        for (const auto& check : checks) all.push_back(check[i]);
    return all;
}

struct Drawing {
    QrCode modules{}, fixed{};

    void Fix(int row, int column, bool black) {
        if (row < 0 || row >= kQrSide || column < 0 || column >= kQrSide) return;
        modules[row][column] = black;
        fixed[row][column] = true;
    }
    void Patterns() {
        for (int i = 0; i < kQrSide; ++i) {
            Fix(6, i, i % 2 == 0);
            Fix(i, 6, i % 2 == 0);
        }
        constexpr int kFar = kQrSide - 4;
        constexpr std::pair<int, int> kCorners[] = {{3, 3}, {3, kFar}, {kFar, 3}};
        for (const auto& [row, column] : kCorners)
            for (int y = -4; y <= 4; ++y)
                for (int x = -4; x <= 4; ++x) {
                    const int ring = std::max(std::abs(x), std::abs(y));
                    Fix(row + y, column + x, ring != 2 && ring != 4);
                }
        for (int y = -2; y <= 2; ++y)
            for (int x = -2; x <= 2; ++x) Fix(kAlignment + y, kAlignment + x, std::max(std::abs(x), std::abs(y)) != 1);
        Format(0); // its place, for now
    }
    void Format(int mask) {
        const int value = 0b00 << 3 | mask; // 0b00 is error correction M
        int rest = value;
        for (int i = 0; i < 10; ++i) rest = rest << 1 ^ (rest >> 9) * 0x537;
        const int bits = (value << 10 | rest) ^ 0x5412;
        const auto bit = [&](int i) { return (bits >> i & 1) != 0; };
        for (int i = 0; i < 6; ++i) Fix(i, 8, bit(i));
        Fix(7, 8, bit(6));
        Fix(8, 8, bit(7));
        Fix(8, 7, bit(8));
        for (int i = 9; i < 15; ++i) Fix(8, 14 - i, bit(i));
        for (int i = 0; i < 8; ++i) Fix(8, kQrSide - 1 - i, bit(i));
        for (int i = 8; i < 15; ++i) Fix(kQrSide - 15 + i, 8, bit(i));
        Fix(kQrSide - 8, 8, true);
    }
    // In pairs of columns from the right, up and down in turn.
    void Fill(const Bytes& codewords) {
        std::size_t at = 0;
        bool is_up = true;
        for (int right = kQrSide - 1; right > 0; right -= 2) {
            if (right == 6) --right; // the timing pattern
            for (int step = 0; step < kQrSide; ++step)
                for (int column = right; column > right - 2; --column) {
                    const int row = is_up ? kQrSide - 1 - step : step;
                    if (fixed[row][column]) continue;
                    // The few modules after the last codeword are white.
                    modules[row][column] = at / 8 < codewords.size() && (codewords[at / 8] >> (7 - at % 8) & 1);
                    ++at;
                }
            is_up = !is_up;
        }
    }
    void Mask(int mask) {
        const auto is_turned = [mask](int y, int x) {
            switch (mask) {
            case 0: return (x + y) % 2 == 0;
            case 1: return y % 2 == 0;
            case 2: return x % 3 == 0;
            case 3: return (x + y) % 3 == 0;
            case 4: return (x / 3 + y / 2) % 2 == 0;
            case 5: return x * y % 2 + x * y % 3 == 0;
            case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
            default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
            }
        };
        for (int row = 0; row < kQrSide; ++row)
            for (int column = 0; column < kQrSide; ++column)
                if (!fixed[row][column]) modules[row][column] ^= is_turned(row, column);
    }
    // How hard it is to read.
    int Penalty() const {
        int penalty = 0, black = 0;
        const auto line = [&](const auto& at) {
            int run = 0;
            for (int i = 0; i < kQrSide; ++i) {
                run = i > 0 && at(i) == at(i - 1) ? run + 1 : 1;
                if (run == 5) penalty += 3;
                else if (run > 5) ++penalty;
            }
            // What looks like the corner of a code, with white beside it.
            constexpr bool kCorner[] = {true, false, true, true, true, false, true};
            for (int i = 0; i + 7 <= kQrSide; ++i) {
                bool is_corner = true, before = true, after = true;
                for (int j = 0; j < 7; ++j) is_corner = is_corner && at(i + j) == kCorner[j];
                for (int j = 1; j <= 4; ++j) {
                    before = before && (i - j < 0 || !at(i - j));
                    after = after && (i + 6 + j >= kQrSide || !at(i + 6 + j));
                }
                if (is_corner && (before || after)) penalty += 40;
            }
        };
        for (int one = 0; one < kQrSide; ++one) {
            line([&](int i) { return modules[one][i]; });
            line([&](int i) { return modules[i][one]; });
        }
        for (int row = 0; row < kQrSide; ++row)
            for (int column = 0; column < kQrSide; ++column) {
                const bool color = modules[row][column];
                black += color;
                if (row + 1 < kQrSide && column + 1 < kQrSide && color == modules[row][column + 1] && color == modules[row + 1][column] && color == modules[row + 1][column + 1]) penalty += 3;
            }
        return penalty + std::abs(black * 20 - kQrSide * kQrSide * 10) / (kQrSide * kQrSide) * 10;
    }
};
} // namespace

std::optional<QrCode> MakeQrCode(const std::string& text) {
    if (text.size() > kQrMostBytes) return std::nullopt;
    Drawing plain;
    plain.Patterns();
    plain.Fill(Codewords(text));
    std::optional<QrCode> best;
    int least = 0;
    for (int mask = 0; mask < 8; ++mask) {
        auto drawing = plain;
        drawing.Mask(mask);
        drawing.Format(mask);
        const int penalty = drawing.Penalty();
        if (best && penalty >= least) continue;
        best = drawing.modules;
        least = penalty;
    }
    return best;
}
} // namespace rimes::account
