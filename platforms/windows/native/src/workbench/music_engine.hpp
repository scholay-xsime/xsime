#pragma once
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

#include "../plugin_core/music_synth.hpp"
#include "sound_output.hpp"

// 电音演奏 without its window: the session of music_core, its clock and its sound.
namespace rimes::windows::workbench {
double SteadySeconds();
// The place of a key on the keyboard as W3C names it, from WM_KEYDOWN's lParam.
const char* KeyCode(unsigned scan, bool extended);
std::filesystem::path DrumKitPath();

class MusicEngine {
 public:
  // Without `audible` nothing opens a device; the tests listen with Render().
  explicit MusicEngine(std::filesystem::path kit = DrumKitPath(), bool audible = true);
  ~MusicEngine();
  void SetActive(bool active);  // while the window has the keyboard
  bool Key(const char* code, bool down, bool repeat, bool shortcut);
  template <class Action> void With(Action action) {
    std::lock_guard lock(mutex_);
    action(session_, SteadySeconds());
    Forward();
  }
  music::Snapshot View();
  std::string Problem();  // the drum samples cannot be read
  void Render(float* left, float* right, std::size_t frames);

 private:
  void Forward();  // with the lock: hand the session's events to the sound
  void Clock(const std::stop_token& stop);
  std::mutex mutex_;
  music::Session session_;
  music::KeyRouting routing_;
  std::filesystem::path kit_;
  bool audible_, want_sound_ = false, kit_failed_ = false, sound_ready_ = false;
  std::shared_ptr<music::Synth> synth_;
  std::unique_ptr<SoundOutput> output_;
  std::jthread clock_;
};
}  // namespace rimes::windows::workbench
