#include <windows.h>

#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "instruments.hpp"
#include "music_engine.hpp"
#include "provider.hpp"
#include "window_picture.hpp"

namespace fs = std::filesystem;
namespace wb = rimes::windows::workbench;
namespace music = rimes::music;
using rimes::windows::ui::ThemeId;
namespace {
void Require(bool value, const std::string& reason) { if (!value) throw std::runtime_error(reason); }
void Pump() {
  MSG message{};
  while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
}
template <class Ready> void Wait(Ready ready, const char* reason) {
  const auto end = GetTickCount64() + 10000;
  while (!ready()) { Require(GetTickCount64() < end, reason); Pump(); Sleep(2); }
}
double Loudest(wb::MusicEngine& engine, std::size_t frames) {
  std::vector<float> left(frames), right(frames);
  engine.Render(left.data(), right.data(), frames);
  double peak = 0;
  for (std::size_t i = 0; i < frames; ++i) {
    Require(std::isfinite(left[i]) && std::isfinite(right[i]) && std::abs(left[i]) <= 1 && std::abs(right[i]) <= 1, "a sample is out of range");
    peak = (std::max)({peak, std::abs(static_cast<double>(left[i])), std::abs(static_cast<double>(right[i]))});
  }
  return peak;
}
// The keys as Windows reports them: scan code in the third byte.
LPARAM Scan(unsigned scan, bool down) { return static_cast<LPARAM>((scan << 16) | (down ? 1U : 0xC0000001U)); }

void Keys() {
  std::vector<std::string> seen;
  for (unsigned scan = 0; scan < 0x60; ++scan) {
    const std::string code = wb::KeyCode(scan, false);
    if (music::NoteKeyIndex(code)) seen.push_back(code);
  }
  Require(seen.size() == 40, "all forty keys are on the keyboard");
  Require(std::string(wb::KeyCode(0x1C, true)) == "NumpadEnter" && std::string(wb::KeyCode(0x4B, true)).empty() && std::string(wb::KeyCode(0x0F, false)) == "Tab", "control keys");
}
void Engine(const fs::path& kit) {
  wb::MusicEngine engine(kit / music::kDrumKitFile, false);
  Require(!engine.Key("KeyQ", true, false, false), "nothing plays before the window is in front");
  engine.SetActive(true);
  Wait([&] { return engine.View().ready; }, "sound is ready");
  Require(engine.Problem().empty(), "the drum samples are read");
  Require(Loudest(engine, 4800) == 0, "silence before the first key");
  Require(engine.Key("KeyQ", true, false, false) && engine.View().pressed.size() == 1, "a key sounds");
  Require(Loudest(engine, 4800) > 0.01, "and is heard");
  Require(!engine.Key("KeyW", true, false, true), "Ctrl and Alt combinations are not ours");
  Require(engine.Key("KeyQ", false, false, true) && engine.View().pressed.empty(), "a release is, whatever else is held");
  engine.Key("Escape", true, false, false); engine.Key("Escape", false, false, false);
  (void)Loudest(engine, 48000 * 4);
  Require(Loudest(engine, 4800) < 0.001, "Escape silences everything");
  engine.Key("Enter", true, false, false); engine.Key("Enter", false, false, false);
  Require(engine.View().drums, "Enter brings the drummer");
  double peak = 0;
  const auto end = GetTickCount64() + 1500;
  while (GetTickCount64() < end) { peak = (std::max)(peak, Loudest(engine, 480)); Sleep(5); }
  Require(peak > 0.01, "the drums are heard");
  engine.Key("Tab", true, false, false); engine.Key("Tab", false, false, false);
  Require(engine.View().recording, "Tab records");
  engine.SetActive(false);
  const auto view = engine.View();
  Require(!view.active && !view.drums && !view.recording && view.loops.empty(), "everything ends with the focus");
  engine.SetActive(true);
  Wait([&] { return engine.View().ready; }, "and starts again");
  wb::MusicEngine without(L"missing.sf2", false);
  without.SetActive(true);
  Wait([&] { return without.View().ready; }, "the voice plays without drums");
  Require(!without.Problem().empty(), "missing samples are named");
}
void Contained(HWND window, int first, int last) {
  RECT client{}; GetClientRect(window, &client);
  std::vector<std::pair<int, RECT>> boxes;
  for (int id = first; id <= last; ++id) {
    const auto child = GetDlgItem(window, id);
    if (!child || !IsWindowVisible(child)) continue;
    RECT box{}, both{}; GetWindowRect(child, &box); MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&box), 2);
    Require(box.left >= 0 && box.top >= 0 && box.right <= client.right && box.bottom <= client.bottom, "cut off: " + std::to_string(id));
    for (const auto& [other, area] : boxes) Require(!IntersectRect(&both, &box, &area), "overlap: " + std::to_string(id) + " and " + std::to_string(other));
    boxes.emplace_back(id, box);
  }
}
std::wstring TextOf(HWND window, int id) {
  wchar_t text[256]{}; GetDlgItemTextW(window, id, text, 256); return text;
}
void Morse(const fs::path& output) {
  bool enabled = true, busy = true;
  std::string staged, speed = "fast";
  wb::InstrumentCallbacks callbacks;
  callbacks.audible = false;
  callbacks.enabled = [&] { return enabled; };
  callbacks.stage = [&](const std::string& text) { if (busy) return false; staged += text; return true; };
  callbacks.load_speed = [&] { return speed; };
  callbacks.save_speed = [&](const std::string& value) { speed = value; };
  wb::ShowMorse(nullptr, ThemeId::kDay, callbacks);
  const auto window = FindWindowW(wb::kMorseWindow, nullptr);
  Require(window != nullptr, "the Morse window opens");
  SendMessageW(window, WM_ACTIVATE, WA_ACTIVE, 0);
  const auto key = [&](unsigned time) {
    SendMessageW(window, WM_KEYDOWN, VK_SPACE, 0x00390001);
    const auto end = GetTickCount64() + time; while (GetTickCount64() < end) { Pump(); Sleep(1); }
    SendMessageW(window, WM_KEYUP, VK_SPACE, static_cast<LPARAM>(0xC0390001U));
    const auto gap = GetTickCount64() + 30; while (GetTickCount64() < gap) { Pump(); Sleep(1); }
  };
  // ... --- ... with real pauses, so the picture shows letters and a pending one.
  for (int i = 0; i < 3; ++i) key(20);
  Wait([&] { return TextOf(window, 7602) == L"S"; }, "three short presses are an S");
  for (int i = 0; i < 3; ++i) key(420);
  Wait([&] { return TextOf(window, 7602) == L"SO"; }, "three long presses are an O");
  key(20); key(420);
  if (!output.empty()) wb::SaveWindowPicture(window, output / L"morse-day.png");
  Contained(window, 7601, 7607);
  SendMessageW(window, WM_KEYDOWN, VK_RETURN, 0x001C0001);
  Require(TextOf(window, 7602) == L"SOA" && staged.empty(), "a busy Buffer takes nothing and nothing is lost");
  busy = false;
  SendMessageW(window, WM_KEYDOWN, VK_RETURN, 0x001C0001);
  Require(staged == "SOA" && TextOf(window, 7602).empty(), "Return puts the words into the Buffer");
  SendMessageW(window, WM_KEYDOWN, VK_SPACE, 0x00390001);
  SendMessageW(window, WM_ACTIVATE, WA_INACTIVE, 0);
  Require(TextOf(window, 7607) != L"按住中", "leaving the window releases the key");
  enabled = false;
  Wait([&] { return !IsWindow(window); }, "the window closes with its plug-in");
}
void Music(const fs::path& output) {
  bool enabled = true;
  wb::InstrumentCallbacks callbacks;
  callbacks.audible = false;
  callbacks.enabled = [&] { return enabled; };
  wb::ShowMusic(nullptr, ThemeId::kNight, callbacks);
  const auto window = FindWindowW(wb::kMusicWindow, nullptr);
  Require(window != nullptr, "the music window opens");
  SendMessageW(window, WM_ACTIVATE, WA_ACTIVE, 0);
  Wait([&] { return IsWindowEnabled(GetDlgItem(window, 7701)) != FALSE; }, "ready to play");
  Contained(window, 7701, 7741);
  const auto click = [&](int id) { SendMessageW(GetDlgItem(window, id), BM_CLICK, 0, 0); Pump(); };
  click(7705);
  Require(TextOf(window, 7704) == L"移调 +1", "one semitone up");
  click(7703); click(7708);
  Require(TextOf(window, 7707) == L"八度 +1", "one octave up");
  click(7706);
  click(7716);
  Require(TextOf(window, 7715).starts_with(L"111 BPM"), "one beat faster");
  for (const unsigned scan : {0x02U, 0x12U, 0x21U}) SendMessageW(window, WM_KEYDOWN, 'A', Scan(scan, true));
  Require(TextOf(window, 7712) != L"—", "three keys have a name");
  SendMessageW(window, WM_KEYDOWN, VK_TAB, Scan(0x0F, true)); SendMessageW(window, WM_KEYUP, VK_TAB, Scan(0x0F, false));
  Require(TextOf(window, 7701) == L"完成 Tab" && IsWindowVisible(GetDlgItem(window, 7720)), "the first track is being recorded");
  Require(!IsWindowEnabled(GetDlgItem(window, 7715)), "tempo stays while recording");
  Contained(window, 7701, 7741);
  if (!output.empty()) wb::SaveWindowPicture(window, output / L"music-night.png");
  for (const unsigned scan : {0x02U, 0x12U, 0x21U}) SendMessageW(window, WM_KEYUP, 'A', Scan(scan, false));
  SendMessageW(window, WM_KEYDOWN, VK_ESCAPE, Scan(0x01, true)); SendMessageW(window, WM_KEYUP, VK_ESCAPE, Scan(0x01, false));
  Pump();
  Require(IsWindow(window) && TextOf(window, 7701) == L"录制 Tab" && !IsWindowVisible(GetDlgItem(window, 7720)), "Escape stops the music, not the window");
  enabled = false;
  Wait([&] { return !IsWindow(window); }, "the window closes with its plug-in");
}
}  // namespace
int wmain(int argc, wchar_t** argv) {
  try {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Require(argc >= 2 && SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "usage: samples-directory [pictures]");
    const fs::path output = argc == 3 ? fs::path(argv[2]) : fs::path{};
    Keys(); Engine(argv[1]); Morse(output); Music(output);
    CoUninitialize();
    std::cout << "PASS instruments: keys, sound, loops, drums, Morse words, windows\n";
    return EXIT_SUCCESS;
  } catch (const std::exception& error) { std::cerr << "FAIL " << error.what() << '\n'; return EXIT_FAILURE; }
}
