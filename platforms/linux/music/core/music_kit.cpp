#include "music_kit.hpp"
#include "private_files.hpp"
#include <fstream>

namespace rimes::music {
namespace {
constexpr char kDrumKitDamaged[] = "Black Pearl 架子鼓音源已损坏，请重新安装犀术IME";
}
std::filesystem::path KitFolder() {
    std::error_code error;
    const std::filesystem::path installed = RIMES_INSTALLED_MUSIC, build = RIMES_BUILD_MUSIC;
    return !std::filesystem::exists(installed, error) && std::filesystem::exists(build, error) ? build : installed;
}
LoadedKit LoadKit(const std::filesystem::path& folder) {
    const auto path = folder / kDrumKitFile;
    std::error_code error;
    const auto size = std::filesystem::is_regular_file(path, error) ? std::filesystem::file_size(path, error) : 0;
    if (error || !size) return {nullptr, std::filesystem::exists(path, error) ? kDrumKitDamaged : kDrumKitMissing};
    if (size > DrumKit::kMaximumFile) return {nullptr, kDrumKitDamaged};
    try {
        std::string bytes(static_cast<std::size_t>(size), '\0');
        std::ifstream file(path, std::ios::binary);
        if (!file.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) return {nullptr, kDrumKitDamaged};
        // A changed file could still be a readable SoundFont that plays noise.
        if (runtime::Sha256(bytes) != RIMES_MUSIC_KIT_SHA256) return {nullptr, kDrumKitDamaged};
        return {DrumKit::Load(bytes), {}};
    } catch (const std::exception&) { return {nullptr, kDrumKitDamaged}; }
}
} // namespace rimes::music
