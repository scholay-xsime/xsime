#include "instruments.hpp"

#include <imm.h>

#include <algorithm>
#include <memory>

#include "../plugin_core/morse_core.hpp"
#include "canvas.hpp"
#include "music_engine.hpp"
#include "provider.hpp"
#include "tool_window.hpp"

namespace rimes::windows::workbench {
namespace {
constexpr UINT_PTR kTick = 1;
constexpr int kBar = 7601, kWords = 7602, kEmpty = 7603, kSpeed = 7604, kClear = 7605, kStage = 7606, kState = 7607;

class MorseWindow final : public ToolWindow {
 public:
  explicit MorseWindow(InstrumentCallbacks callbacks) : callbacks_(std::move(callbacks)),
      morse_(callbacks_.load_speed ? callbacks_.load_speed() : "standard", [this](morse::Sound sound) { Play(sound); }) {}

 protected:
  void Build() override {
    ImmAssociateContext(window_, nullptr);  // Space is the key here, not a candidate
    Add(L"STATIC", L"摩斯电码输入", kBar, SS_OWNERDRAW);
    Label(kWords, L"", SS_LEFT); Label(kEmpty, Wide(morse::kEmptyText).c_str(), SS_CENTER); Muted(kEmpty);
    Label(kState, L"", SS_CENTERIMAGE | SS_ENDELLIPSIS); Muted(kState);
    for (const auto& [id, text] : {std::pair{kSpeed, L""}, {kClear, L"清空"}, {kStage, L"放入缓冲 Enter"}}) Add(L"BUTTON", text, id, BS_OWNERDRAW);
    SetTimer(window_, kTick, 15, nullptr);
    Refresh();
  }
  void Arrange(int width, int height) override {
    Place(kBar, 18, 18, width - 36, 34);
    Place(kWords, 18, 72, width - 36, height - 132, fonts_.title);
    Place(kEmpty, 18, 72 + (height - 132) / 2 - 12, width - 36, 24);
    Place(kSpeed, 18, height - 46, 108, 30);
    Place(kState, 138, height - 46, width - 138 - 236, 30, fonts_.family);
    Place(kClear, width - 226, height - 46, 66, 30); Place(kStage, width - 152, height - 46, 134, 30);
  }
  void Command(int id, int code) override {
    if (code != BN_CLICKED) return;
    if (id == kSpeed) {
      std::vector<ui::OwnerMenuItem> items;
      const auto& speeds = morse::Timings();
      for (std::size_t i = 0; i < speeds.size(); ++i)
        items.push_back({static_cast<UINT>(i + 1), Wide(speeds[i].title), std::string_view(speeds[i].id) == morse_.CurrentTiming().id});
      const auto chosen = Menu(id, items);
      if (!window_) return;
      if (chosen && morse_.SetTiming(speeds[chosen - 1].id) && callbacks_.save_speed) callbacks_.save_speed(speeds[chosen - 1].id);
    } else if (id == kClear) { morse_.Reset(); notice_.clear(); }
    else if (id == kStage) Stage();
    SetFocus(window_);
    Refresh();
  }
  std::optional<LRESULT> Message(UINT message, WPARAM wparam, LPARAM lparam) override {
    const auto now = SteadySeconds();
    switch (message) {
      case WM_ACTIVATE:
        morse_.SetSelected(LOWORD(wparam) != WA_INACTIVE, now);
        if (LOWORD(wparam) != WA_INACTIVE) SetFocus(window_);
        Refresh();
        return 0;
      case WM_KEYDOWN: {
        const auto key = static_cast<unsigned>(wparam);
        const bool repeat = (lparam & (1LL << 30)) != 0;
        if (key == VK_RETURN) { if (!repeat) Stage(); Refresh(); return 0; }
        if (key != VK_SPACE && key != VK_BACK) return std::nullopt;
        const bool shortcut = GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0;
        notice_.clear();
        morse_.KeyDown(key == VK_SPACE ? morse::Workspace::Key::Space : morse::Workspace::Key::Backspace, key, repeat, shortcut, 0, now);
        Refresh();
        return 0;
      }
      case WM_KEYUP: if (morse_.KeyUp(static_cast<std::uint32_t>(wparam), now)) { Refresh(); return 0; } return std::nullopt;
      case WM_TIMER:
        if (wparam != kTick) return std::nullopt;
        if (callbacks_.enabled && ++ticks_ % 32 == 0 && !callbacks_.enabled()) { PostMessageW(window_, WM_CLOSE, 0, 0); return 0; }
        if (IsChild(window_, GetFocus()) && !GetCapture()) SetFocus(window_);  // a button never keeps the key
        if (const auto due = morse_.NextDeadline(); due && *due <= now) { morse_.Advance(now); Refresh(); }
        if (morse_.Animating(now) || moving_) { moving_ = morse_.Animating(now); InvalidateRect(Item(kBar), nullptr, FALSE); }
        if (output_ && now - last_sound_ > morse::Sidetone::kIdleShutdown) output_.reset();
        return 0;
      case WM_DRAWITEM: {
        const auto* draw = reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
        if (!draw || draw->CtlID != static_cast<UINT>(kBar)) return std::nullopt;
        DrawBuffered(*draw, ui::ToColorRef(Colors().settings_background), [&](HDC dc, RECT area) { DrawBar(dc, area, morse_.Tape(now)); });
        return TRUE;
      }
      case WM_DESTROY: KillTimer(window_, kTick); output_.reset(); return std::nullopt;
    }
    return std::nullopt;
  }

 private:
  void Play(morse::Sound sound) {
    if (sound == morse::Sound::Shutdown) { tone_.Handle(sound); return; }
    last_sound_ = SteadySeconds();
    tone_.Handle(sound);
    if (!output_ && callbacks_.audible && sound != morse::Sound::KeyUp)
      output_ = std::make_unique<SoundOutput>([this](float* left, float* right, std::size_t frames) {
        tone_.Render(left, frames, SoundOutput::kRate);
        std::copy_n(left, frames, right);
      }, [](bool) {});
  }
  void Stage() {
    if (!morse_.PrepareDelivery(SteadySeconds())) return;
    std::string text;
    std::vector<std::uint64_t> ids;
    for (const auto& word : morse_.Deliverable()) { text += word.text; ids.push_back(word.id); }
    if (!callbacks_.stage || !callbacks_.stage(text)) { notice_ = L"缓冲正在使用，请稍后再试"; return; }
    morse_.Consume(ids, morse_.Generation());
    notice_ = L"已放入缓冲";
  }
  void Refresh() {
    const auto text = Wide(morse_.OutputText());
    Text(kWords, text); Visible(kWords, !text.empty()); Visible(kEmpty, text.empty());
    Text(kSpeed, std::wstring(L"速度 ") + Wide(morse_.CurrentTiming().title) + L" ▾");
    Text(kState, notice_.empty() ? Wide(morse_.Status()) : notice_);
    Enable(kStage, !text.empty() || !morse_.Tape(SteadySeconds()).pending.empty());
    Enable(kClear, IsWindowEnabled(Item(kStage)) != FALSE);
    moving_ = true;
    InvalidateRect(Item(kBar), nullptr, FALSE);
  }
  void DrawBar(HDC dc, RECT area, const morse::TapeSnapshot& tape) const {
    namespace bar = morse::bar;
    const auto& p = Colors();
    const double scale = dpi_ / 96.0 * 1.5;  // the Mac's rail, at the size of a window
    const auto at = [&](double value) { return static_cast<int>(value * scale + 0.5); };
    const int middle = area.bottom / 2, half = at(bar::kSlotHeight) / 2;
    const auto slot = [&](int left, int width) {
      const RECT box{left, middle - half, left + width, middle + half};
      ui::FillRoundRect(dc, box, at(4), ui::ToColorRef(p.surface_secondary));
      ui::StrokeRoundRect(dc, box, at(4), ui::ToColorRef(p.border));
      return box;
    };
    const auto mapping = slot(0, at(bar::kMappingWidth));
    const auto letter = bar::MappingText(tape);
    DrawIn(dc, mapping, Wide(letter), fonts_.heading,
        ui::ToColorRef(letter == "?" || letter == "✕" ? p.danger_text : letter == "·" ? p.text_muted : p.text_primary));
    const auto combine = slot(mapping.right + at(bar::kSlotGap), at(bar::CombineWidth(tape.pending)));
    if (tape.pending.empty()) DrawIn(dc, combine, Wide(bar::kCombineEmpty), fonts_.family, ui::ToColorRef(p.text_muted));
    else {
      double width = bar::kSymbolGap * (static_cast<double>(tape.pending.size()) - 1);
      for (const auto symbol : tape.pending) width += symbol == morse::Symbol::Dot ? bar::kDotSize : bar::kDashWidth;
      double x = (combine.left + combine.right) / 2.0 / scale - width / 2;
      for (const auto symbol : tape.pending) {
        const bool dot = symbol == morse::Symbol::Dot;
        const double size = dot ? bar::kDotSize : bar::kDashWidth, thick = dot ? bar::kDotSize : bar::kDashHeight;
        ui::FillRoundRect(dc, {at(x), middle - at(thick) / 2, at(x) + at(size), middle - at(thick) / 2 + at(thick)}, at(thick) / 2,
            ui::ToColorRef(tape.dead_end ? p.danger_text : p.text_primary));
        x += size + bar::kSymbolGap;
      }
    }
    const int light = area.right - at(bar::kLightInset);
    const RECT lamp{light, middle - at(bar::kLightSize) / 2, light + at(bar::kLightSize), middle - at(bar::kLightSize) / 2 + at(bar::kLightSize)};
    const auto dash = ui::ToColorRef(p.brand_yellow), dot = ui::ToColorRef(p.accent);
    if (tape.pressed) ui::FillRoundRect(dc, lamp, at(bar::kLightSize) / 2, tape.press_is_dash ? dash : dot);
    else ui::StrokeRoundRect(dc, lamp, at(bar::kLightSize) / 2, ui::ToColorRef(p.border_strong));
    const int left = combine.right + at(bar::kTapeGap), width = light - at(bar::kLightGap) - left;
    if (width <= at(bar::kMinimumTapeWidth)) return;
    ui::FillRectColor(dc, {left, middle, left + width, middle + 1}, ui::ToColorRef(p.border_strong));
    const auto picture = bar::TapePicture(tape);
    const int mark = at(bar::kMarkHeight) / 2;
    for (const auto& segment : picture.marks) {
      const int from = left + static_cast<int>(segment.left * width), to = left + static_cast<int>(segment.right * width);
      ui::FillRoundRect(dc, {from, middle - mark, (std::max)(to, from + at(bar::kMinimumMarkWidth)), middle + mark}, at(2), segment.dash ? dash : dot);
    }
    for (const auto tick : picture.ticks) {
      const int x = left + static_cast<int>(tick * width);
      ui::FillRectColor(dc, {x, middle - half + 1, x + 1, middle + half - 1}, ui::ToColorRef(p.text_muted));
    }
    const int cursor = left + static_cast<int>(picture.cursor * width);
    ui::FillRectColor(dc, {cursor, middle - half, cursor + (std::max)(1, at(bar::kCursorWidth)), middle + half},
        ui::ToColorRef(tape.pressed ? p.accent : p.text_secondary));
  }

  InstrumentCallbacks callbacks_;
  morse::Sidetone tone_;
  double last_sound_ = 0;
  std::unique_ptr<SoundOutput> output_;  // ends before the tone it plays
  morse::Workspace morse_;
  std::wstring notice_;
  unsigned ticks_ = 0;
  bool moving_ = false;
};
}  // namespace

void ShowMorse(HWND owner, ui::ThemeId theme, InstrumentCallbacks callbacks) {
  if (const auto open = ToolWindow::Find(kMorseWindow)) { open->Show(theme); return; }
  std::make_shared<MorseWindow>(std::move(callbacks))->Open(owner, kMorseWindow, L"摩斯电码", {640, 280, 560, 240}, theme);
}
}  // namespace rimes::windows::workbench
