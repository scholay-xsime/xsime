#pragma once
#include <windows.h>

#include <functional>
#include <string>

#include "../ui/theme.hpp"

// 摩斯电码 and 电音演奏: official plug-ins that take the keyboard in a window of
// their own, and only while that window is in front.
namespace rimes::windows::workbench {
inline constexpr wchar_t kMorseWindow[] = L"Rimes.Morse", kMusicWindow[] = L"Rimes.Music";
struct InstrumentCallbacks {
  std::function<bool()> enabled;                     // the window closes with its plug-in
  std::function<bool(const std::string&)> stage;     // Morse: words into the Buffer
  std::function<std::string()> load_speed;           // Morse
  std::function<void(const std::string&)> save_speed;
  bool audible = true;                               // the tests are silent
};
void ShowMorse(HWND owner, ui::ThemeId theme, InstrumentCallbacks callbacks);
void ShowMusic(HWND owner, ui::ThemeId theme, InstrumentCallbacks callbacks);
}  // namespace rimes::windows::workbench
