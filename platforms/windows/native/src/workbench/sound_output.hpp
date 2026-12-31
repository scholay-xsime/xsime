#pragma once
#include <atomic>
#include <functional>
#include <thread>

// Plays what an instrument renders, on the default output, with little delay.
namespace rimes::windows::workbench {
class SoundOutput {
 public:
  static constexpr unsigned kRate = 48000;
  using Render = std::function<void(float* left, float* right, std::size_t frames)>;  // on the sound thread
  using State = std::function<void(bool playing)>;                                    // on the sound thread
  // `state` hears once that sound plays, or that no device does. A device that
  // goes away while playing is replaced by the new default one.
  SoundOutput(Render render, State state);
  ~SoundOutput();
  SoundOutput(const SoundOutput&) = delete;
  SoundOutput& operator=(const SoundOutput&) = delete;

 private:
  bool Play(const std::stop_token& stop, bool& reported);
  Render render_;
  State state_;
  std::jthread thread_;  // last: it uses the others
};
}  // namespace rimes::windows::workbench
