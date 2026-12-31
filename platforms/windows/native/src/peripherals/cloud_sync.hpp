#pragma once
#include <atomic>
#include <mutex>
#include <optional>
#include <thread>

#include "capsule_files.hpp"
#include "store.hpp"

namespace rimes::windows::peripherals {
// Notes, pictures and PDF of the Capsule in a folder of a cloud program, the
// same files the Mac writes. The shared engine compares two folders of notes;
// Windows keeps records, so a private copy in the Mac's form lies between:
// records <-> cloud-sync/library <-> the chosen folder.
class CloudSync {
 public:
  struct State {
    enum class Phase { kOff, kWaiting, kSyncing, kDone, kUnavailable, kFailed } phase = Phase::kOff;
    std::string folder, message;
  };
  // Starts working by itself when a folder was chosen before. Tests that
  // call Pass() switch that off.
  explicit CloudSync(std::filesystem::path store_root, bool automatic = true);
  ~CloudSync();
  CloudSync(const CloudSync&) = delete;
  CloudSync& operator=(const CloudSync&) = delete;

  State Current() const;
  // Throws capsule_sync::Failure. NotCloudManaged: ask, then allow it.
  void Choose(const std::filesystem::path& folder, bool allow_ordinary_folder = false);
  // Forgets the folder. Nothing is deleted, here or there.
  void Disable();
  void SyncNow();
  // True once after a pass changed records here.
  bool TakeChanges() { return changed_.exchange(false); }
  // One pass on this thread, for tests.
  capsule_sync::Result Pass();

 private:
  struct Configuration { std::filesystem::path folder; std::string library; };
  std::optional<Configuration> Configured() const;
  void Report(State::Phase, std::string message);
  void Start();
  void Run();

  std::filesystem::path root_;
  Store store_;
  CapsuleFiles files_;
  mutable std::mutex mutex_;
  std::optional<Configuration> configuration_;
  State state_;
  std::mutex pass_;
  std::atomic<bool> changed_{false}, stop_{false}, now_{false};
  HANDLE wake_ = nullptr;
  const bool automatic_;
  std::thread worker_;
};
}  // namespace rimes::windows::peripherals
