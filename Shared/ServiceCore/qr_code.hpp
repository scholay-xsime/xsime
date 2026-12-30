#pragma once
#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

namespace xsime::service {

/// A QR code as a square of dark and light modules, without the light edge.
///
/// Draw it black on white with four modules of white all round, whatever the theme, and
/// each module as a whole number of pixels: a phone has to read it.
struct QrCode {
    /// Modules on each side.
    int size = 0;
    /// Row by row from the top left; true is dark.
    std::vector<bool> modules;

    /// Whether the module in column `x` and row `y` is dark. Outside of the code all is light.
    bool At(int x, int y) const { return x >= 0 && y >= 0 && x < size && y < size && modules[static_cast<std::size_t>(y * size + x)]; }
};

/// The smallest QR code (ISO/IEC 18004) that holds these bytes, with error correction M as
/// on the Mac. Made for a pairing code, which has 77: nothing for more than 106.
std::optional<QrCode> MakeQrCode(std::string_view text);

} // namespace xsime::service
