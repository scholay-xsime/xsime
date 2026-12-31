#include "recording_bar.hpp"

#include <cwchar>

#include "appearance.hpp"

namespace rimes::windows::peripherals {
namespace {
enum { kStart = 1, kSystem, kMicrophone, kCancel, kPauseButton, kStopButton };
constexpr int kWidth = 344, kHeight = 44;
}  // namespace
std::wstring RecordingTime(double seconds) {
  const auto total = static_cast<unsigned>((std::max)(0.0, seconds));
  wchar_t text[32]{};
  if (total >= 3600) swprintf(text, 32, L"%u:%02u:%02u", total / 3600, total / 60 % 60, total % 60);
  else swprintf(text, 32, L"%02u:%02u", total / 60, total % 60);
  return text;
}
struct RecordingBar::Impl {
  Actions actions;
  HWND hwnd = nullptr, outline = nullptr;
  RECT area{};
  RecordingOptions options;
  std::unique_ptr<Recorder> recorder;
  std::filesystem::path file;
  bool stopping = false;
  explicit Impl(Actions a) : actions(std::move(a)) {}
  ~Impl() {
    for (auto h : {hwnd, outline}) if (h) { SetWindowLongPtrW(h, GWLP_USERDATA, 0); DestroyWindow(h); }
  }
  int S(int value) const { return MulDiv(value, GetDpiForWindow(hwnd), 96); }
  HWND Make(const wchar_t* title, DWORD ex) {
    WNDCLASSW type{};
    type.lpfnWndProc = Proc;
    type.hInstance = GetModuleHandleW(nullptr);
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.lpszClassName = L"XSIME.Capture.Recording";
    RegisterClassW(&type);
    auto window = CreateWindowExW(ex | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, type.lpszClassName, title,
        WS_POPUP | WS_CLIPCHILDREN, area.left, area.top, 1, 1, nullptr, nullptr, type.hInstance, this);
    if (!window) throw std::runtime_error("无法开始录屏。");
    // Windows 10 2004 and later leave the window out of every capture.
    SetWindowDisplayAffinity(window, WDA_EXCLUDEFROMCAPTURE);
    return window;
  }
  void Open(RECT wanted) {
    if (recorder) throw std::runtime_error("已经在录屏。");
    area = wanted;
    options = actions.options ? actions.options() : RecordingOptions{};
    stopping = false;
    if (!hwnd) {
      hwnd = Make(L"录屏", 0);
      for (int id = kStart; id <= kStopButton; ++id)
        CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | BS_OWNERDRAW, 0, 0, 1, 1, hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
      outline = Make(L"录屏区域", WS_EX_TRANSPARENT);
    }
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromRect(&area, MONITOR_DEFAULTTONEAREST), &monitor);
    const auto& work = monitor.rcWork;
    SetWindowPos(hwnd, nullptr, area.left, area.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    const int width = S(kWidth), height = S(kHeight), gap = S(10);
    // Below the area, else above, else inside: always reachable.
    int y = area.bottom + gap;
    if (y + height > work.bottom) y = area.top - gap - height;
    if (y < work.top) y = work.bottom - height - gap;
    const int x = std::clamp(static_cast<int>(area.left + area.right - width) / 2, static_cast<int>(work.left),
        (std::max)(static_cast<int>(work.left), static_cast<int>(work.right) - width));
    // A hollow frame just outside, so that even older systems do not record it.
    const int line = (std::max)(2, S(2));
    const int w = area.right - area.left + 2 * line, h = area.bottom - area.top + 2 * line;
    auto region = CreateRectRgn(0, 0, w, h);
    auto inner = CreateRectRgn(line, line, w - line, h - line);
    CombineRgn(region, region, inner, RGN_DIFF);
    DeleteObject(inner);
    SetWindowRgn(outline, region, FALSE);
    SetWindowPos(outline, HWND_TOPMOST, area.left - line, area.top - line, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetWindowPos(hwnd, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    Layout();
  }
  void Layout() {
    const bool running = recorder != nullptr;
    const auto place = [&](int id, int x, int width, const std::wstring& text, bool show) {
      const auto button = GetDlgItem(hwnd, id);
      SetWindowTextW(button, text.c_str());
      SetWindowPos(button, nullptr, S(x), S(8), S(width), S(28), SWP_NOZORDER | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    };
    place(kStart, 8, 84, L"开始录屏", !running);
    place(kSystem, 98, 90, options.system_audio ? L"系统声音 开" : L"系统声音 关", !running);
    place(kMicrophone, 194, 78, options.microphone ? L"麦克风 开" : L"麦克风 关", !running);
    place(kCancel, 278, 58, L"取消", !running);
    place(kPauseButton, 198, 66, recorder && recorder->Status() == Recorder::State::kPaused ? L"继续" : L"暂停", running);
    place(kStopButton, 270, 66, L"停止", running);
    InvalidateRect(hwnd, nullptr, FALSE);
  }
  void Hide() {
    KillTimer(hwnd, 1);
    for (auto h : {hwnd, outline}) if (h) ShowWindow(h, SW_HIDE);
  }
  void Command(int id) {
    if (id == kStart && !recorder) {
      file = actions.file();
      recorder = std::make_unique<Recorder>();
      try {
        recorder->Start(area, file, options, actions.source);
      } catch (...) {
        recorder.reset();
        throw;
      }
      SetTimer(hwnd, 1, 200, nullptr);
    } else if ((id == kSystem || id == kMicrophone) && !recorder) {
      auto& value = id == kSystem ? options.system_audio : options.microphone;
      value = !value;
      if (actions.remember) actions.remember(options);
    } else if (id == kCancel && !recorder) {
      Hide();
      return;
    } else if (id == kPauseButton && recorder) {
      recorder->Pause(recorder->Status() != Recorder::State::kPaused);
    } else if (id == kStopButton && recorder) {
      recorder->Stop();
      stopping = true;
    }
    Layout();
  }
  void Poll() {
    if (!recorder) return;
    InvalidateRect(hwnd, nullptr, FALSE);
    if (!recorder->Finished()) return;
    Finished done{file, recorder->FirstFrame(), recorder->Seconds(), recorder->Error()};
    const bool usable = recorder->Usable();
    recorder.reset();
    Hide();
    if (usable) actions.saved(done);
    else {
      std::error_code ignored;
      std::filesystem::remove(file, ignored);
      actions.failed(workbench::Wide(done.note.empty() ? "录屏没有保存。" : done.note));
    }
  }
  void Paint(HWND h, HDC dc) {
    RECT r{};
    GetClientRect(h, &r);
    const auto& palette = ui::Palette(actions.theme());
    appearance::Paint p(dc, GetDpiForWindow(h));
    if (h == outline) {
      p.Fill(r, 0xef4444);
      return;
    }
    p.Fill(r, palette.surface);
    p.Stroke({0, 0, r.right - 1, r.bottom - 1}, palette.border, 0);
    if (!recorder) return;
    const bool paused = recorder->Status() == Recorder::State::kPaused;
    p.Fill(p.R(14, 17, 10, 10), paused ? palette.text_muted : 0xef4444, 5);
    p.Text(RecordingTime(recorder->Seconds()) + (stopping ? L"  正在保存…" : paused ? L"  已暂停" : L""),
        p.R(32, 8, 160, 28), 13, palette.text_primary, FW_SEMIBOLD);
  }
  static LRESULT CALLBACK Proc(HWND h, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE)
      SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (!self) return DefWindowProcW(h, message, w, l);
    try {
      switch (message) {
        case WM_ERASEBKGND: return 1;
        case WM_PRINTCLIENT: self->Paint(h, reinterpret_cast<HDC>(w)); return 0;
        case WM_PAINT: {
          PAINTSTRUCT paint{};
          self->Paint(h, BeginPaint(h, &paint));
          EndPaint(h, &paint);
          return 0;
        }
        case WM_DRAWITEM: {
          const auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(l);
          const auto& palette = ui::Palette(self->actions.theme());
          appearance::Paint p(item->hDC, GetDpiForWindow(h));
          const bool main = item->CtlID == kStart || item->CtlID == kStopButton;
          const bool on = (item->CtlID == kSystem && self->options.system_audio) || (item->CtlID == kMicrophone && self->options.microphone);
          p.Fill(item->rcItem, palette.surface);
          p.Fill(item->rcItem, main ? 0xdc2626 : on || (item->itemState & ODS_SELECTED) ? palette.clipboard_selected : palette.surface_secondary, 6);
          wchar_t text[64]{};
          GetWindowTextW(item->hwndItem, text, 64);
          p.Text(text, item->rcItem, 11, main ? 0xffffff : palette.text_primary, FW_NORMAL, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
          return TRUE;
        }
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_NCHITTEST:
          // The bar moves by its free area.
          if (h == self->hwnd) return HTCAPTION;
          return HTTRANSPARENT;
        case WM_COMMAND:
          if (HIWORD(w) == BN_CLICKED) self->Command(LOWORD(w));
          return 0;
        case WM_TIMER: self->Poll(); return 0;
        case WM_CLOSE: self->Command(self->recorder ? kStopButton : kCancel); return 0;
        default: break;
      }
    } catch (const std::exception& e) {
      self->Hide();
      self->actions.failed(workbench::Wide(e.what()));
      return 0;
    }
    return DefWindowProcW(h, message, w, l);
  }
};
RecordingBar::RecordingBar(Actions actions) : impl_(std::make_unique<Impl>(std::move(actions))) {}
RecordingBar::~RecordingBar() = default;
void RecordingBar::Open(RECT area) { impl_->Open(area); }
void RecordingBar::Stop() {
  if (impl_->recorder) { impl_->recorder->Stop(); impl_->stopping = true; }
  else if (impl_->hwnd) impl_->Hide();
}
bool RecordingBar::Active() const { return impl_->recorder != nullptr; }
HWND RecordingBar::Window() const { return impl_->hwnd; }
HWND RecordingBar::Outline() const { return impl_->outline; }
}  // namespace rimes::windows::peripherals
