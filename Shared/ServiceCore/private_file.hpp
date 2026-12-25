#pragma once
// Files of the signed-in user that nobody else reads, and that a crash leaves whole.
#include "bytes.hpp"
#include <filesystem>
#include <optional>

namespace xsime::service {

/// Makes the folder and those above it. The folder itself is for this user alone.
void MakePrivateFolder(const std::filesystem::path& folder);
/// Nothing when there is no such file. Throws `SystemError` when it cannot be read: that is not
/// the same.
std::optional<Bytes> ReadPrivateFile(const std::filesystem::path& file);
/// Writes the whole file or leaves the old one, also when the machine stops in between. One at a
/// time for each file.
void WritePrivateFile(const std::filesystem::path& file, std::string_view data);
/// Whether or not there is one. Throws `SystemError` when it is still there afterwards.
void RemoveFile(const std::filesystem::path& file);

} // namespace xsime::service
