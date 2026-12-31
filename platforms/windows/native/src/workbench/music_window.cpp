#include "instruments.hpp"

#include <imm.h>

#include <algorithm>
#include <memory>

#include "canvas.hpp"
#include "music_engine.hpp"
#include "provider.hpp"
#include "tool_window.hpp"

namespace rimes::windows::workbench {
namespace {
constexpr UINT_PTR kTick = 1;
constexpr int kRecord = 7701, kStop = 7702, kLower = 7703, kPitch = 7704, kHigher = 7705, kOctaveDown = 7706, kOctave = 7707, kOctaveUp = 7708,
    kState = 7709, kKeys = 7710, kMode = 7711, kChord = 7712, kBeats = 7713, kSlower = 7714, kTempo = 7715, kFaster = 7716, kMeter = 7717,
    kGroove = 7718, kDrums = 7719, kLoop = 7720, kMute = 7730, kRemove = 7740;

std::wstring Signed(int value) { return (value < 0 ? L"" : L"+") + std::to_wstring(value); }

class MusicWindow final : public ToolWindow {
 public:
  explicit MusicWindow(InstrumentCallbacks callbacks) : callbacks_(std::move(callbacks)), engine_(DrumKitPath(), callbacks_.audible) {}

 protected:
  void Build() override {
    ImmAssociateContext(window_, nullptr);  // the letters are strings here
    const auto button = [&](int id, const wchar_t* text) { Add(L"BUTTON", text, id, BS_OWNERDRAW); };
    button(kRecord, L"录制 Tab"); button(kStop, L"停止 Esc");
    button(kLower, L"−"); Label(kPitch, L"", SS_CENTER | SS_CENTERIMAGE); button(kHigher, L"+");
    button(kOctaveDown, L"−"); Label(kOctave, L"", SS_CENTER | SS_CENTERIMAGE); button(kOctaveUp, L"+");
    Label(kState, L"", SS_RIGHT | SS_CENTERIMAGE | SS_ENDELLIPSIS); Muted(kState);
    Add(L"STATIC", L"四弦贝斯排列，每排 10 键，共 40 键", kKeys, SS_OWNERDRAW);
    button(kMode, L""); Label(kChord, L"", SS_CENTER | SS_CENTERIMAGE | SS_ENDELLIPSIS);
    Add(L"STATIC", L"节拍", kBeats, SS_OWNERDRAW);
    button(kSlower, L"−"); button(kTempo, L""); button(kFaster, L"+"); button(kMeter, L""); button(kGroove, L""); button(kDrums, L"架子鼓 Enter");
    for (int i = 0; i < 2; ++i) {
      Add(L"STATIC", i ? L"第二轨" : L"第一轨", kLoop + i, SS_OWNERDRAW); button(kMute + i, L"静音"); button(kRemove + i, L"删除");
    }
    SetTimer(window_, kTick, 33, nullptr);
    Refresh();
  }
  void Arrange(int width, int height) override {
    Place(kRecord, 18, 16, 92, 30); Place(kStop, 118, 16, 84, 30);
    Place(kLower, 220, 16, 26, 30); Place(kPitch, 248, 16, 74, 30, fonts_.family); Place(kHigher, 324, 16, 26, 30);
    Place(kOctaveDown, 364, 16, 26, 30); Place(kOctave, 392, 16, 74, 30, fonts_.family); Place(kOctaveUp, 468, 16, 26, 30);
    Place(kState, 504, 16, width - 522, 30, fonts_.family);
    const int keys = height - 60 - 46 - 2 * 42 - 14;
    Place(kKeys, 18, 60, width - 36 - 146, keys);
    Place(kMode, width - 150, 60, 132, 30); Place(kChord, width - 156, 98, 144, 30, fonts_.heading);
    const int row = 60 + keys + 12;
    int x = width - 18;
    for (const auto& [id, size] : {std::pair{kDrums, 112}, {kGroove, 96}, {kMeter, 66}, {kFaster, 26}, {kTempo, 88}, {kSlower, 26}}) {
      Place(id, x - size, row, size, 30); x -= size + (id == kFaster || id == kTempo ? 2 : 8);
    }
    Place(kBeats, 18, row, x - 18 - 6, 30);
    for (int i = 0; i < 2; ++i) {
      const int y = row + 42 + i * 42;
      Place(kLoop + i, 18, y, width - 36 - 132, 32); Place(kMute + i, width - 142, y + 1, 58, 30); Place(kRemove + i, width - 76, y + 1, 58, 30);
    }
  }
  void Command(int id, int code) override {
    if (code != BN_CLICKED) return;
    const auto view = engine_.View();
    switch (id) {
      case kRecord: engine_.With([](auto& music, double now) { music.ToggleRecording(now); }); break;
      case kStop: engine_.With([](auto& music, double) { music.Stop(); }); break;
      case kLower: case kHigher: engine_.With([&](auto& music, double) { music.SetTranspose(view.transpose + (id == kHigher ? 1 : -1)); }); break;
      case kOctaveDown: case kOctaveUp: engine_.With([&](auto& music, double) { music.SetOctaveShift(view.octave_shift + (id == kOctaveUp ? 1 : -1)); }); break;
      case kSlower: case kFaster: engine_.With([&](auto& music, double now) { music.SetBPM(view.bpm + (id == kFaster ? 1 : -1), now); }); break;
      case kTempo: {
        std::vector<ui::OwnerMenuItem> items;
        for (const int tempo : {60, 72, 80, 90, 100, 110, 120, 128, 140, 160, 174}) items.push_back({static_cast<UINT>(tempo), std::to_wstring(tempo), tempo == view.bpm});
        if (const auto tempo = Menu(id, items)) engine_.With([&](auto& music, double now) { music.SetBPM(static_cast<int>(tempo), now); });
        break;
      }
      case kMode: Choose(id, {music::Mode::Major, music::Mode::Minor}, view.mode, [](auto& music, auto mode, double) { music.SetMode(mode); }); break;
      case kMeter: Choose(id, {music::Meter::ThreeFour, music::Meter::FourFour, music::Meter::SixEight}, view.meter,
          [](auto& music, auto meter, double now) { music.SetMeter(meter, now); }); break;
      case kGroove: Choose(id, {music::Groove::Rock, music::Groove::Funk, music::Groove::Shuffle, music::Groove::HalfTime}, view.groove,
          [](auto& music, auto groove, double) { music.SetGroove(groove); }); break;
      case kDrums: engine_.With([](auto& music, double now) { music.ToggleDrums(now); }); break;
      default:
        for (std::size_t i = 0; i < view.loops.size() && i < 2; ++i) {
          const int track = view.loops[i].id;
          if (id == kMute + static_cast<int>(i)) engine_.With([&](auto& music, double) { music.ToggleMute(track); });
          if (id == kRemove + static_cast<int>(i)) engine_.With([&](auto& music, double) { music.RemoveTrack(track); });
        }
    }
    if (!window_) return;
    SetFocus(window_);
    Refresh();
  }
  std::optional<LRESULT> Message(UINT message, WPARAM wparam, LPARAM lparam) override {
    switch (message) {
      case WM_ACTIVATE:
        engine_.SetActive(LOWORD(wparam) != WA_INACTIVE);
        if (LOWORD(wparam) != WA_INACTIVE) SetFocus(window_);
        Refresh();
        return 0;
      case WM_KEYDOWN: case WM_KEYUP: {
        const auto* code = KeyCode((static_cast<unsigned>(lparam) >> 16) & 0xFF, (lparam & (1LL << 24)) != 0);
        const bool shortcut = GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0;
        const bool used = engine_.Key(code, message == WM_KEYDOWN, message == WM_KEYDOWN && (lparam & (1LL << 30)) != 0, shortcut);
        if (used) Refresh();
        // Escape stops the music. It never closes this window.
        if (used || wparam == VK_ESCAPE) return 0;
        return std::nullopt;
      }
      // Alt went down while a key was held: its release still belongs here.
      case WM_SYSKEYUP:
        engine_.Key(KeyCode((static_cast<unsigned>(lparam) >> 16) & 0xFF, (lparam & (1LL << 24)) != 0), false, false, true);
        return std::nullopt;
      case WM_TIMER:
        if (wparam != kTick) return std::nullopt;
        if (callbacks_.enabled && ++ticks_ % 16 == 0 && !callbacks_.enabled()) { PostMessageW(window_, WM_CLOSE, 0, 0); return 0; }
        if (IsChild(window_, GetFocus()) && !GetCapture()) SetFocus(window_);  // a button never keeps the keys
        Refresh();
        return 0;
      case WM_DRAWITEM: {
        const auto* draw = reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
        if (!draw || draw->CtlType != ODT_STATIC) return std::nullopt;
        DrawBuffered(*draw, ui::ToColorRef(Colors().settings_background), [&](HDC dc, RECT area) {
          const int id = static_cast<int>(draw->CtlID);
          if (id == kKeys) DrawKeys(dc, area); else if (id == kBeats) DrawBeats(dc, area); else DrawLoop(dc, area, static_cast<std::size_t>(id - kLoop));
        });
        return TRUE;
      }
      case WM_DESTROY: KillTimer(window_, kTick); engine_.SetActive(false); return std::nullopt;
    }
    return std::nullopt;
  }

 private:
  template <class Value, class Set> void Choose(int id, std::initializer_list<Value> values, Value now, Set set) {
    std::vector<ui::OwnerMenuItem> items;
    for (const auto value : values) items.push_back({static_cast<UINT>(items.size() + 1), Wide(music::Title(value)), value == now});
    if (const auto chosen = Menu(id, items))
      engine_.With([&](auto& music, double time) { set(music, *(values.begin() + (chosen - 1)), time); });
  }
  void Refresh() {
    view_ = engine_.View();
    Text(kRecord, view_.recording ? L"完成 Tab" : L"录制 Tab"); Mark(kRecord, view_.recording); Enable(kRecord, view_.ready && view_.CanAddLoop());
    Text(kPitch, L"移调 " + Signed(view_.transpose)); Text(kOctave, L"八度 " + Signed(view_.octave_shift));
    const int low = view_.transpose + view_.octave_shift * 12;  // the lowest string is 28, the highest key 52
    Enable(kLower, low > -28); Enable(kHigher, low < 75); Enable(kOctaveDown, low >= -16); Enable(kOctaveUp, low <= 63);
    const auto problem = view_.drums ? engine_.Problem() : "";
    const bool waits = view_.recording && !view_.loops.empty() && view_.loops.back().queued;
    Text(kState, Wide(!view_.error.empty() || !view_.ready ? view_.Status() : !problem.empty() ? problem : !view_.fill_title.empty() ? view_.fill_title
        : waits ? "等待小节 · 待录" : view_.recording ? "录制中" : "Loop " + std::to_string(view_.loops.size()) + "/2"));
    Text(kMode, Wide(view_.root_name + " " + music::Title(view_.mode)) + L" ▾"); Text(kChord, Wide(view_.Chord()));
    Text(kTempo, std::to_wstring(view_.bpm) + L" BPM ▾"); Text(kMeter, Wide(music::Title(view_.meter)) + L" ▾"); Text(kGroove, Wide(music::Title(view_.groove)) + L" ▾");
    for (const int id : {kSlower, kTempo, kFaster, kMeter}) Enable(id, view_.CanChangeTiming());
    if (drums_ != view_.drums) { drums_ = view_.drums; Mark(kDrums, drums_); }
    for (int i = 0; i < 2; ++i) {
      const bool there = view_.loops.size() > static_cast<std::size_t>(i);
      for (const int id : {kLoop + i, kMute + i, kRemove + i}) if (((GetWindowLongPtrW(Item(id), GWL_STYLE) & WS_VISIBLE) != 0) != there) Visible(id, there);
      if (!there) continue;
      const auto& loop = view_.loops[static_cast<std::size_t>(i)];
      Text(kMute + i, loop.muted ? L"恢复" : L"静音");
      Enable(kMute + i, !loop.recording); Enable(kRemove + i, !view_.recording);
      InvalidateRect(Item(kLoop + i), nullptr, FALSE);
    }
    InvalidateRect(Item(kKeys), nullptr, FALSE); InvalidateRect(Item(kBeats), nullptr, FALSE);
  }
  void DrawKeys(HDC dc, RECT area) const {
    const auto& p = Colors();
    const int label = Px(40), gap = Px(4), width = (area.right - label - gap * 9) / 10, height = (area.bottom - gap * 3) / 4;
    const int shift = view_.transpose + view_.octave_shift * 12;
    const auto& keys = music::NoteKeys();
    for (std::size_t i = 0; i < keys.size(); ++i) {
      const auto& key = keys[i];
      const int top = key.row * (height + gap), left = label + key.fret * (width + gap);
      if (!key.fret) DrawIn(dc, {0, top, label - gap, top + height}, std::to_wstring(key.row + 1) + L" " + Wide(music::NoteName(key.note + shift)),
          fonts_.hint, ui::ToColorRef(p.text_muted), DT_LEFT);
      const RECT box{left, top, left + width, top + height};
      const auto down = view_.pressed.find(i);
      ui::FillRoundRect(dc, box, Px(5), ui::ToColorRef(down == view_.pressed.end() ? p.surface : p.accent));
      ui::StrokeRoundRect(dc, box, Px(5), ui::ToColorRef(p.border));
      if (down != view_.pressed.end())
        DrawIn(dc, box, Wide(music::Solfege(down->second, 60 + shift, view_.mode)), fonts_.body, ui::ToColorRef(p.accent_foreground));
    }
  }
  void DrawBeats(HDC dc, RECT area) const {
    const auto& p = Colors();
    const int count = music::BeatsPerBar(view_.meter), start = Px(24), gap = Px(5);
    DrawIn(dc, {0, 0, start, area.bottom}, view_.groove_section ? L"B" : L"A", fonts_.family, ui::ToColorRef(p.text_muted), DT_LEFT);
    const int width = (std::min)(Px(40), (static_cast<int>(area.right) - start - gap * (count - 1)) / count);
    for (int i = 0; i < count; ++i) {
      const RECT box{start + i * (width + gap), Px(2), start + i * (width + gap) + width, area.bottom - Px(2)};
      const bool now = view_.beat == i + 1 && (view_.drums || view_.looping || view_.recording || !view_.fill_title.empty());
      ui::FillRoundRect(dc, box, Px(5), ui::ToColorRef(now ? p.accent : p.surface_secondary));
      DrawIn(dc, box, std::to_wstring(i + 1), fonts_.body, ui::ToColorRef(now ? p.accent_foreground : p.text_muted));
    }
  }
  void DrawLoop(HDC dc, RECT area, std::size_t index) const {
    if (index >= view_.loops.size()) return;
    const auto& loop = view_.loops[index];
    const auto& p = Colors();
    ui::FillRoundRect(dc, area, Px(6), ui::ToColorRef(p.surface_secondary));
    const auto state = loop.queued ? L"等待小节" : loop.recording ? L"录制" : loop.muted ? L"静音" : std::to_wstring(loop.bars) + L" 小节";
    DrawIn(dc, {Px(10), 0, Px(130), area.bottom}, L"L" + std::to_wstring(index + 1) + L" · " + state, fonts_.family,
        ui::ToColorRef(loop.recording ? p.accent : p.text_muted), DT_LEFT);
    const int left = Px(134), width = area.right - left - Px(10), middle = area.bottom / 2;
    if (width <= 0) return;
    for (std::size_t i = 0; i < loop.activity.size(); ++i) {
      const int height = loop.activity[i] ? (std::min)(Px(24), Px(5 + loop.activity[i] * 4)) : Px(2);
      const int x = left + static_cast<int>(i) * width / 32;
      ui::FillRectColor(dc, {x, middle - height / 2, x + (std::max)(1, width / 32 - Px(2)), middle - height / 2 + height},
          ui::ToColorRef(loop.muted ? p.text_muted : p.accent));
    }
    if (!loop.queued) {
      const int x = left + static_cast<int>(width * loop.progress);
      ui::FillRectColor(dc, {x, Px(4), x + (std::max)(1, Px(1)), area.bottom - Px(4)}, ui::ToColorRef(p.text_primary));
    }
  }

  InstrumentCallbacks callbacks_;
  MusicEngine engine_;
  music::Snapshot view_;
  unsigned ticks_ = 0;
  bool drums_ = false;
};
}  // namespace

void ShowMusic(HWND owner, ui::ThemeId theme, InstrumentCallbacks callbacks) {
  if (const auto open = ToolWindow::Find(kMusicWindow)) { open->Show(theme); return; }
  std::make_shared<MusicWindow>(std::move(callbacks))->Open(owner, kMusicWindow, L"电音演奏", {820, 420, 760, 390}, theme);
}
}  // namespace rimes::windows::workbench
