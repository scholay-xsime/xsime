#pragma once
#include <functional>
#include <memory>

#include "recorder.hpp"
#include "../ui/theme.hpp"

namespace rimes::windows::peripherals {
// The small bar below a chosen screen area: sound choices, time, pause, stop.
// Neither the bar nor the frame around the area is part of the video.
class RecordingBar {
 public:
  struct Finished {
    std::filesystem::path file;
    CaptureImage first;
    double seconds = 0;
    std::string note;  // why it ended early, empty when the user stopped it
  };
  struct Actions {
    std::function<std::filesystem::path()> file;
    std::function<void(const Finished&)> saved;
    std::function<void(const std::wstring&)> failed;
    std::function<ui::ThemeId()> theme;
    std::function<RecordingOptions()> options;
    std::function<void(const RecordingOptions&)> remember;
    Recorder::Source source;  // tests draw their own picture
  };
  explicit RecordingBar(Actions);
  ~RecordingBar();
  void Open(RECT screen_area);
  // Ends a running recording and keeps it; closes the bar otherwise.
  void Stop();
  bool Active() const;
  HWND Window() const;
  HWND Outline() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
std::wstring RecordingTime(double seconds);
}  // namespace rimes::windows::peripherals
