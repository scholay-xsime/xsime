// Copyright 2026 scholay
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "capsule_sync.hpp"

namespace rimes::capsule_sync {
// Files for Linux (and macOS, for tests). Override IsPlaceholder or
// IsCloudFolder when the desktop knows more about a cloud program.
class PosixFiles : public Files {
public:
    Item Inspect(const fs::path& path) override;
    std::vector<std::string> List(const fs::path& directory) override;
    std::string Read(const fs::path& path, std::uint64_t maximum, Place place) override;
    void EnsureDirectory(const fs::path& path, Place place) override;
    void Write(const fs::path& path, std::string_view bytes, bool create_only) override;
    void Remove(const fs::path& file) override;
    std::unique_ptr<Guard> Lock(const fs::path& path) override;
    fs::path Resolve(const fs::path& path) override;
    bool Writable(const fs::path& directory) override;
};
} // namespace rimes::capsule_sync
