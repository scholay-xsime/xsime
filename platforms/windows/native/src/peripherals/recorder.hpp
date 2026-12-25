#pragma once
#include <atomic>
#include <functional>
#include <mutex>
#include <thread>

#include "capture.hpp"

namespace rimes::windows::peripherals {
struct RecordingOptions {
  int fps = 30;
  // Taller recordings are scaled down to this height, as on the Mac.
  int max_height = 1080;
  bool system_audio = false, microphone = false;
  std::uint64_t minimum_free_bytes = 512ULL * 1024 * 1024;
};
// Even sizes the encoder accepts, scaled to the wanted height.
SIZE RecordingSize(int width, int height, int max_height);
// What the user is told when it ended by itself. The cause has no full stop.
std::string RecordingEnd(const std::string& cause, bool saved);
// Writes one screen area as H.264 / AAC into an MP4 file on its own thread.
// The encoders belong to Windows and are loaded only when a recording starts,
// so editions without them can still run everything else.
class Recorder {
 public:
  // Fills the pixels of one frame at the area's own size; false = no picture now.
  using Source = std::function<bool(std::vector<std::uint32_t>&)>;
  enum class State { kIdle, kRunning, kPaused, kFinished, kFailed };
  ~Recorder();
  void Start(RECT area, std::filesystem::path file, RecordingOptions options, Source source = {});
  void Pause(bool paused);
  // Ends the file. Finished() turns true when it can be used.
  void Stop();
  bool Finished() const;
  State Status() const { return state_; }
  double Seconds() const { return static_cast<double>(elapsed_) / 1e7; }
  // Valid after Finished().
  std::string Error() const;
  // Something was saved although the recording ended early.
  bool Usable() const { return usable_; }
  CaptureImage FirstFrame() const;

 private:
  void Run(RECT, std::filesystem::path, RecordingOptions, Source);
  std::thread thread_;
  std::atomic<State> state_{State::kIdle};
  std::atomic<bool> stop_{false}, paused_{false}, usable_{false};
  std::atomic<std::int64_t> elapsed_{0};
  mutable std::mutex mutex_;
  std::string error_;
  CaptureImage first_;
};
}  // namespace rimes::windows::peripherals
