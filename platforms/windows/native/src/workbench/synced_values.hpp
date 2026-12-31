#pragma once
#include <atomic>
#include <chrono>
#include <mutex>

#include "../../../../../Shared/ServiceCore/settings_sync.hpp"
#include "runtime.hpp"

namespace rimes::windows::workbench {
// The settings that sync, by the names all devices use for them.
xsime::service::SettingValues SyncedValues(const Settings& settings);
void AdoptSynced(const xsime::service::SettingValues& values, Settings* settings);

// What this computer syncs. Settings that arrive wait until nobody is in the middle of a word and
// no answer is being written, and never replace what the user has chosen since `Values()`.
class SyncedSettings final : public xsime::service::SyncedSettingsSource {
 public:
  explicit SyncedSettings(Runtime& runtime, std::chrono::milliseconds patience = std::chrono::seconds(20));
  xsime::service::SettingValues Values() override;
  void Apply(const xsime::service::SettingValues& values) override;
  // True once after one of them was changed, or when some that arrived can be taken over now.
  bool Changed();
  void Stop();  // nobody waits any longer

 private:
  Runtime& runtime_;
  const std::chrono::milliseconds patience_;
  std::mutex mutex_;
  xsime::service::SettingValues seen_, given_;
  std::atomic<bool> stopping_{false}, refused_{false};
};
}  // namespace rimes::windows::workbench
