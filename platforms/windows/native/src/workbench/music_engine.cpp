#include "music_engine.hpp"

#include <windows.h>

#include <algorithm>
#include <fstream>

namespace rimes::windows::workbench {
double SteadySeconds() {
  static const double frequency = [] { LARGE_INTEGER value{}; QueryPerformanceFrequency(&value); return static_cast<double>(value.QuadPart); }();
  LARGE_INTEGER now{};
  QueryPerformanceCounter(&now);
  return static_cast<double>(now.QuadPart) / frequency;
}
const char* KeyCode(unsigned scan, bool extended) {
  if (extended) return scan == 0x1C ? "NumpadEnter" : "";
  static constexpr const char* digits[] = {"Digit1", "Digit2", "Digit3", "Digit4", "Digit5", "Digit6", "Digit7", "Digit8", "Digit9", "Digit0"};
  static constexpr const char* upper[] = {"KeyQ", "KeyW", "KeyE", "KeyR", "KeyT", "KeyY", "KeyU", "KeyI", "KeyO", "KeyP"};
  static constexpr const char* middle[] = {"KeyA", "KeyS", "KeyD", "KeyF", "KeyG", "KeyH", "KeyJ", "KeyK", "KeyL", "Semicolon"};
  static constexpr const char* lower[] = {"KeyZ", "KeyX", "KeyC", "KeyV", "KeyB", "KeyN", "KeyM", "Comma", "Period", "Slash"};
  if (scan >= 0x02 && scan <= 0x0B) return digits[scan - 0x02];
  if (scan >= 0x10 && scan <= 0x19) return upper[scan - 0x10];
  if (scan >= 0x1E && scan <= 0x27) return middle[scan - 0x1E];
  if (scan >= 0x2C && scan <= 0x35) return lower[scan - 0x2C];
  return scan == 0x01 ? "Escape" : scan == 0x0F ? "Tab" : scan == 0x1C ? "Enter" : scan == 0x39 ? "Space" : "";
}
std::filesystem::path DrumKitPath() {
  wchar_t path[32768]{};
  const auto size = GetModuleFileNameW(nullptr, path, 32768);
  if (!size || size >= 32768) return {};
  return std::filesystem::path(path).parent_path() / L"music" / music::kDrumKitFile;
}

MusicEngine::MusicEngine(std::filesystem::path kit, bool audible) : kit_(std::move(kit)), audible_(audible),
    clock_([this](std::stop_token stop) { Clock(stop); }) {}
MusicEngine::~MusicEngine() {
  clock_.request_stop();
  if (clock_.joinable()) clock_.join();
  output_.reset();
}
void MusicEngine::SetActive(bool active) {
  std::lock_guard lock(mutex_);
  if (!active) routing_.Reset();
  session_.SetActive(active);
  Forward();
}
bool MusicEngine::Key(const char* code, bool down, bool repeat, bool shortcut) {
  std::lock_guard lock(mutex_);
  if (!*code || !routing_.ShouldConsume(code, down, shortcut, false)) return false;
  const bool used = session_.Key(code, down, repeat, SteadySeconds());
  Forward();
  return used;
}
music::Snapshot MusicEngine::View() { std::lock_guard lock(mutex_); return session_.View(SteadySeconds()); }
std::string MusicEngine::Problem() { std::lock_guard lock(mutex_); return kit_failed_ ? music::kDrumKitMissing : ""; }
void MusicEngine::Render(float* left, float* right, std::size_t frames) {
  std::shared_ptr<music::Synth> synth;
  { std::lock_guard lock(mutex_); synth = synth_; }
  if (synth) synth->Render(left, right, frames);
  else { std::fill_n(left, frames, 0.0F); std::fill_n(right, frames, 0.0F); }
}
void MusicEngine::Forward() {
  for (const auto& event : session_.TakeEvents()) {
    if (event.kind == music::Event::Kind::Start) {
      want_sound_ = true;
      if (synth_ && sound_ready_) session_.AudioReady(SteadySeconds());  // back before the device closed
    }
    if (event.kind == music::Event::Kind::Stop) want_sound_ = false;
    if (synth_) synth_->Post(event);
  }
}
// The one thread that keeps time. Reading the samples and opening the device
// happen here too, so the window never waits for them.
void MusicEngine::Clock(const std::stop_token& stop) {
  // Windows 10 1803 and later; before that the clock runs in steps of 15 ms.
  auto timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* high resolution */, TIMER_ALL_ACCESS);
  if (!timer) timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
  while (!stop.stop_requested()) {
    bool open = false, close = false, moving = false;
    {
      std::lock_guard lock(mutex_);
      if (session_.NeedsTimer()) { moving = true; session_.Advance(SteadySeconds()); Forward(); }
      open = want_sound_ && !synth_; close = !want_sound_ && synth_;
    }
    if (open) {
      std::shared_ptr<const music::DrumKit> kit;
      try {
        std::ifstream file(kit_, std::ios::binary);
        std::error_code error;
        const auto size = std::filesystem::file_size(kit_, error);
        if (file && !error && size <= music::DrumKit::kMaximumFile) {
          std::string bytes(static_cast<std::size_t>(size), '\0');
          if (file.read(bytes.data(), static_cast<std::streamsize>(size))) kit = music::DrumKit::Load(bytes);
        }
      } catch (...) {}
      auto synth = std::make_shared<music::Synth>(SoundOutput::kRate, kit);
      { std::lock_guard lock(mutex_); synth_ = synth; kit_failed_ = !kit; if (!audible_) { sound_ready_ = true; session_.AudioReady(SteadySeconds()); Forward(); } }
      if (audible_) output_ = std::make_unique<SoundOutput>(
          [synth](float* left, float* right, std::size_t frames) { synth->Render(left, right, frames); },
          [this](bool playing) {
            std::lock_guard lock(mutex_);
            sound_ready_ = playing;
            if (playing) session_.AudioReady(SteadySeconds());
            else session_.AudioFailed("没有可用的声音输出设备");
            Forward();
          });
    }
    if (close) {
      if (output_) Sleep(60);  // the last sound fades
      output_.reset();
      std::lock_guard lock(mutex_);
      synth_.reset(); sound_ready_ = false;
    }
    LARGE_INTEGER due{};
    due.QuadPart = moving ? -30'000 : -200'000;  // 3 ms while playing, else 20
    if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 100);
    else Sleep(3);
  }
  if (timer) CloseHandle(timer);
}
}  // namespace rimes::windows::workbench
