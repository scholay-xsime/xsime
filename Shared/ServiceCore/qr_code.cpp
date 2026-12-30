#include "qr_code.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <utility>

namespace xsime::service {
namespace {
using Codewords = std::vector<std::uint8_t>;

/// How a version divides its codewords, with error correction M.
struct Version {
    std::size_t blocks;
    /// In each block.
    std::size_t data, correction;
};
// Versions 1 to 6. A pairing code takes the fifth. From the seventh on a code also says its
// version and has more small squares, which nothing here needs.
constexpr std::array<Version, 6> kVersions = {{{1, 16, 10}, {1, 28, 16}, {1, 44, 26}, {2, 32, 18}, {2, 43, 24}, {4, 27, 16}}};

/// The remainder of a division of polynomials over two elements, put after the value.
int WithRemainder(int value, int divisor, int bits) {
    int rest = value << bits;
    for (int bit = 30; bit >= bits; --bit)
        if ((rest >> bit & 1) != 0) rest ^= divisor << (bit - bits);
    return value << bits | rest;
}

/// A product in the field of 256 elements that QR codes use.
std::uint8_t Product(std::uint8_t a, std::uint8_t b) {
    int product = 0;
    for (int bit = 7; bit >= 0; --bit) {
        product = product << 1 ^ (product >> 7) * 0x11D;
        if ((b >> bit & 1) != 0) product ^= a;
    }
    return static_cast<std::uint8_t>(product);
}

/// The divisor of Reed and Solomon's correction, without its leading 1.
Codewords Divisor(std::size_t degree) {
    Codewords divisor(degree, 0);
    divisor.back() = 1;
    std::uint8_t root = 1;
    for (std::size_t i = 0; i < degree; ++i) {
        for (std::size_t j = 0; j < divisor.size(); ++j) {
            divisor[j] = Product(divisor[j], root);
            if (j + 1 < divisor.size()) divisor[j] ^= divisor[j + 1];
        }
        root = Product(root, 2);
    }
    return divisor;
}

Codewords CorrectionFor(const Codewords& data, const Codewords& divisor) {
    Codewords rest(divisor.size(), 0);
    for (const std::uint8_t byte : data) {
        const auto factor = static_cast<std::uint8_t>(byte ^ rest.front());
        std::rotate(rest.begin(), rest.begin() + 1, rest.end());
        rest.back() = 0;
        for (std::size_t i = 0; i < rest.size(); ++i) rest[i] ^= Product(divisor[i], factor);
    }
    return rest;
}

/// The text as bytes, with its length before it and filled up to what the version holds.
Codewords DataFor(std::string_view text, std::size_t capacity) {
    Codewords data;
    int used = 0;
    const auto put = [&](std::size_t value, int bits) {
        for (int bit = bits - 1; bit >= 0; --bit, ++used) {
            if (used % 8 == 0) data.push_back(0);
            if ((value >> bit & 1) != 0) data.back() = static_cast<std::uint8_t>(data.back() | 0x80 >> used % 8);
        }
    };
    put(0b0100, 4); // bytes
    put(text.size(), 8);
    for (const char byte : text) put(static_cast<std::uint8_t>(byte), 8);
    put(0, 4); // the end; with it the bits fill whole bytes
    for (std::uint8_t filler = 0xEC; data.size() < capacity; filler ^= 0xEC ^ 0x11) data.push_back(filler);
    return data;
}

/// Splits the data into blocks, adds each one's correction, and mixes them, so that a
/// stain takes a little from every block.
Codewords Mixed(const Codewords& data, const Version& version) {
    const Codewords divisor = Divisor(version.correction);
    std::vector<Codewords> corrections;
    for (std::size_t block = 0; block < version.blocks; ++block) {
        const auto from = data.begin() + static_cast<std::ptrdiff_t>(block * version.data);
        corrections.push_back(CorrectionFor(Codewords(from, from + static_cast<std::ptrdiff_t>(version.data)), divisor));
    }
    Codewords mixed;
    for (std::size_t i = 0; i < version.data; ++i)
        for (std::size_t block = 0; block < version.blocks; ++block) mixed.push_back(data[block * version.data + i]);
    for (std::size_t i = 0; i < version.correction; ++i)
        for (const auto& correction : corrections) mixed.push_back(correction[i]);
    return mixed;
}

bool IsTurned(int mask, int x, int y) {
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
}

class Drawing {
  public:
    explicit Drawing(int size) : size_(size) {
        code_.size = size_;
        code_.modules.resize(static_cast<std::size_t>(size_ * size_));
        is_fixed_.resize(code_.modules.size());
        for (int i = 0; i < size_; ++i) {
            Fix(6, i, i % 2 == 0);
            Fix(i, 6, i % 2 == 0);
        }
        for (const auto& [x, y] : {std::pair(3, 3), std::pair(size_ - 4, 3), std::pair(3, size_ - 4)}) DrawSquare(x, y, 4);
        if (size_ > 21) DrawSquare(size_ - 7, size_ - 7, 2);
        DrawFormat(0); // keeps its place free
    }

    /// Fills the free modules in columns of two, from the bottom right, up and down in turn.
    void Fill(const Codewords& codewords) {
        std::size_t bit = 0;
        bool is_upwards = true;
        for (int right = size_ - 1; right > 0; right -= 2, is_upwards = !is_upwards) {
            if (right == 6) --right; // the column of the dotted line
            for (int i = 0; i < size_; ++i)
                for (const int x : {right, right - 1}) {
                    const int y = is_upwards ? size_ - 1 - i : i;
                    if (is_fixed_[Index(x, y)] || bit == codewords.size() * 8) continue;
                    code_.modules[Index(x, y)] = (codewords[bit / 8] >> (7 - bit % 8) & 1) != 0;
                    ++bit;
                }
        }
    }

    /// The code with the mask that makes it easiest to read.
    QrCode Best() {
        QrCode best;
        int fewest = std::numeric_limits<int>::max();
        for (int mask = 0; mask < 8; ++mask) {
            Turn(mask);
            DrawFormat(mask);
            if (const int faults = Faults(); faults < fewest) {
                fewest = faults;
                best = code_;
            }
            Turn(mask); // back again
        }
        return best;
    }

  private:
    std::size_t Index(int x, int y) const { return static_cast<std::size_t>(y * size_ + x); }

    void Fix(int x, int y, bool is_dark) {
        code_.modules[Index(x, y)] = is_dark;
        is_fixed_[Index(x, y)] = true;
    }

    /// Rings around a dark centre: 4 is a corner's square with its light edge, 2 a small one.
    void DrawSquare(int centre_x, int centre_y, int radius) {
        for (int y = centre_y - radius; y <= centre_y + radius; ++y)
            for (int x = centre_x - radius; x <= centre_x + radius; ++x) {
                if (x < 0 || y < 0 || x >= size_ || y >= size_) continue;
                const int ring = std::max(std::abs(x - centre_x), std::abs(y - centre_y));
                Fix(x, y, radius == 4 ? ring != 2 && ring != 4 : ring != 1);
            }
    }

    /// The mask and the correction, twice. Correction M is written as 0.
    void DrawFormat(int mask) {
        const int bits = WithRemainder(mask, 0x537, 10) ^ 0x5412;
        for (int i = 0; i < 15; ++i) {
            const bool is_dark = (bits >> i & 1) != 0;
            // Around the square at the top left, leaving out the dotted lines.
            if (i < 8) Fix(8, i < 6 ? i : i + 1, is_dark);
            else Fix(i == 8 ? 7 : 14 - i, 8, is_dark);
            // Half beside the square at the top right, half beside the one below.
            if (i < 8) Fix(size_ - 1 - i, 8, is_dark);
            else Fix(8, size_ - 15 + i, is_dark);
        }
        Fix(8, size_ - 8, true);
    }

    void Turn(int mask) {
        for (int y = 0; y < size_; ++y)
            for (int x = 0; x < size_; ++x)
                if (!is_fixed_[Index(x, y)] && IsTurned(mask, x, y)) code_.modules[Index(x, y)].flip();
    }

    /// What makes a code hard to read, counted as the standard says.
    int Faults() const {
        int faults = 0, dark = 0;
        for (int line = 0; line < size_; ++line) faults += FaultsInLine(line, false) + FaultsInLine(line, true);
        for (int y = 0; y < size_; ++y)
            for (int x = 0; x < size_; ++x) {
                const bool is_dark = code_.At(x, y);
                dark += is_dark ? 1 : 0;
                if (x + 1 < size_ && y + 1 < size_ && is_dark == code_.At(x + 1, y) && is_dark == code_.At(x, y + 1) && is_dark == code_.At(x + 1, y + 1)) faults += 3;
            }
        // Ten for each full twentieth that the dark share is away from a half.
        const int all = size_ * size_;
        return faults + std::abs(dark * 20 - all * 10) / all * 10;
    }

    /// Long runs of one colour, and whatever looks like the middle of a corner's square.
    int FaultsInLine(int line, bool is_column) const {
        const auto at = [&](int i) { return is_column ? code_.At(line, i) : code_.At(i, line); };
        const auto is_light = [&](int from, int to) {
            for (int i = from; i < to; ++i)
                if (at(i)) return false;
            return true;
        };
        int faults = 0, run = 0;
        for (int i = 0; i < size_; ++i) {
            run = i > 0 && at(i) == at(i - 1) ? run + 1 : 1;
            if (run == 5) faults += 3;
            if (run > 5) ++faults;
            if (at(i) && !at(i + 1) && at(i + 2) && at(i + 3) && at(i + 4) && !at(i + 5) && at(i + 6) && (is_light(i - 4, i) || is_light(i + 7, i + 11))) faults += 40;
        }
        return faults;
    }

    int size_;
    QrCode code_;
    std::vector<bool> is_fixed_;
};
} // namespace

std::optional<QrCode> MakeQrCode(std::string_view text) {
    int size = 21;
    for (const Version& version : kVersions) {
        // Two bytes less than the data: that these are bytes, how many, and the end.
        const std::size_t capacity = version.blocks * version.data;
        if (text.size() + 2 <= capacity) {
            Drawing drawing(size);
            drawing.Fill(Mixed(DataFor(text, capacity), version));
            return drawing.Best();
        }
        size += 4;
    }
    return std::nullopt;
}

} // namespace xsime::service
