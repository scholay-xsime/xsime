#pragma once
#include "music_synth.hpp"
#include <filesystem>

namespace rimes::music {
struct LoadedKit {
    std::shared_ptr<const DrumKit> kit; // null when `problem` says why
    std::string problem;
};
// The folder with the unmodified AVL kit: installed, or in the source tree for a build that is not.
std::filesystem::path KitFolder();
// Reads and checks 19 MB: not on a thread that draws or handles keys.
LoadedKit LoadKit(const std::filesystem::path& folder);
} // namespace rimes::music
