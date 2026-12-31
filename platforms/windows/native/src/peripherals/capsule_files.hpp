#pragma once
#include <map>
#include <mutex>

#include "../../../../../Shared/CapsuleSync/capsule_sync.hpp"

namespace rimes::windows::peripherals {
// The shared Capsule sync on Windows files. Paths may be longer than 260
// characters. Folders of cloud programs carry reparse points of their own;
// only links that lead somewhere else are refused.
class CapsuleFiles : public capsule_sync::Files {
 public:
  capsule_sync::Item Inspect(const std::filesystem::path&) override;
  std::vector<std::string> List(const std::filesystem::path&) override;
  std::string Read(const std::filesystem::path&, std::uint64_t maximum, capsule_sync::Place) override;
  void EnsureDirectory(const std::filesystem::path&, capsule_sync::Place) override;
  void Write(const std::filesystem::path&, std::string_view bytes, bool create_only) override;
  void Remove(const std::filesystem::path&) override;
  std::unique_ptr<Guard> Lock(const std::filesystem::path&) override;
  std::filesystem::path Resolve(const std::filesystem::path&) override;
  bool Writable(const std::filesystem::path&) override;
  bool IsPlaceholder(const std::filesystem::path&) override;
  bool IsCloudFolder(const std::filesystem::path&) override;

 private:
  std::mutex mutex_;
  std::map<std::filesystem::path, std::uint64_t> requested_;
};
}  // namespace rimes::windows::peripherals
