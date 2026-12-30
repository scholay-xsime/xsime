#pragma once
// The code that a phone scans to pair with this computer: a QR code of version 5 with error
// correction M, which holds the 77 characters of a pairing code. No other size is needed.
#include <array>
#include <optional>
#include <string>

namespace rimes::account {
constexpr int kQrSide = 37;
constexpr std::size_t kQrMostBytes = 84;
using QrCode = std::array<std::array<bool, kQrSide>, kQrSide>; // [row][column], true is black

// Nothing for a text that is too long.
std::optional<QrCode> MakeQrCode(const std::string& text);
} // namespace rimes::account
