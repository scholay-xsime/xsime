#include "capture_pin.hpp"

#include <dwmapi.h>
#include <windowsx.h>

#include <cmath>
#include <map>

#include "../ui/icons.hpp"

namespace rimes::windows::peripherals {
struct PinBoard::Impl {
  struct Pin {
    Impl* board = nullptr;
    std::string id;
    CaptureImage image;
    HWND hwnd = nullptr;
    double scale = 1;
    int alpha = 255;
    bool locked = false;
  };
  Actions actions;
  std::shared_ptr<ui::SmoothShapesSession> shapes = ui::AcquireSmoothShapes();
  std::map<std::string, std::unique_ptr<Pin>> pins;
  bool hidden = false;
  explicit Impl(Actions a) : actions(std::move(a)) {}
  ~Impl() { for (auto& [id, pin] : pins) if (pin->hwnd) { SetWindowLongPtrW(pin->hwnd, GWLP_USERDATA, 0); DestroyWindow(pin->hwnd); } }
  static SIZE Size(const Pin& pin) {
    return {(std::max)(24L, std::lround(pin.image.width * pin.scale)), (std::max)(24L, std::lround(pin.image.height * pin.scale))};
  }
  static void Zoom(Pin& pin, double factor, POINT around) {
    const auto largest = 8000.0 / (std::max)(pin.image.width, pin.image.height);
    const auto smallest = 40.0 / (std::max)(pin.image.width, pin.image.height);
    const auto next = std::clamp(pin.scale * factor, (std::min)(smallest, 1.0), (std::max)(largest, 1.0));
    RECT old{};
    GetWindowRect(pin.hwnd, &old);
    const auto ratio = next / pin.scale;
    pin.scale = next;
    const auto size = Size(pin);
    // The point under the pointer keeps its place.
    SetWindowPos(pin.hwnd, nullptr, around.x - std::lround((around.x - old.left) * ratio),
        around.y - std::lround((around.y - old.top) * ratio), size.cx, size.cy, SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(pin.hwnd, nullptr, FALSE);
  }
  static void Fade(Pin& pin, int alpha) {
    pin.alpha = std::clamp(alpha, 40, 255);
    SetLayeredWindowAttributes(pin.hwnd, 0, static_cast<BYTE>(pin.alpha), LWA_ALPHA);
  }
  static void SetLocked(Pin& pin, bool locked) {
    pin.locked = locked;
    const auto style = GetWindowLongPtrW(pin.hwnd, GWL_EXSTYLE);
    SetWindowLongPtrW(pin.hwnd, GWL_EXSTYLE, locked ? style | WS_EX_TRANSPARENT : style & ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT));
  }
  void Remove(const std::string& id) {
    const auto found = pins.find(id);
    if (found == pins.end()) return;
    auto pin = std::move(found->second);
    pins.erase(found);
    SetWindowLongPtrW(pin->hwnd, GWLP_USERDATA, 0);
    DestroyWindow(pin->hwnd);
  }
  void Menu(Pin& pin, POINT at) {
    enum { kCopy = 1, kEdit, kLock, kOriginal, kClose, kOpacity = 100 };
    auto menu = CreatePopupMenu(), opacity = CreatePopupMenu();
    for (const int percent : {100, 80, 60, 40, 20})
      AppendMenuW(opacity, MF_STRING | (std::abs(pin.alpha - percent * 255 / 100) < 13 ? MF_CHECKED : 0),
          static_cast<UINT_PTR>(kOpacity + percent), (std::to_wstring(percent) + L"%").c_str());
    AppendMenuW(menu, MF_STRING, kCopy, L"复制图片");
    AppendMenuW(menu, MF_STRING, kEdit, L"标注");
    AppendMenuW(menu, MF_STRING, kOriginal, L"原始大小");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(opacity), L"透明度");
    AppendMenuW(menu, MF_STRING, kLock, L"锁定并让鼠标穿过");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kClose, L"关闭\tEsc");
    const auto id = pin.id;
    const auto window = pin.hwnd;
    // Without the foreground a menu would not close on a click elsewhere.
    SetForegroundWindow(window);
    const int action = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, at.x, at.y, 0, window, nullptr);
    DestroyMenu(menu);
    if (!action || !pins.contains(id)) return;
    auto& target = *pins.at(id);
    if (action == kCopy) actions.copy(window, id);
    else if (action == kEdit) actions.edit(window, id);
    else if (action == kOriginal) Zoom(target, 1 / target.scale, at);
    else if (action == kLock) {
      SetLocked(target, true);
      actions.notify(L"已锁定 · 在 Capsule 捕获的“更多”里解锁");
    } else if (action == kClose) Remove(id);
    else if (action > kOpacity) Fade(target, (action - kOpacity) * 255 / 100);
  }
  static LRESULT CALLBACK Proc(HWND h, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE)
      SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    auto* pin = reinterpret_cast<Pin*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (!pin || message == WM_NCCREATE) return DefWindowProcW(h, message, w, l);
    try {
      switch (message) {
        case WM_ERASEBKGND: return 1;
        case WM_PRINTCLIENT:
        case WM_PAINT: {
          PAINTSTRUCT paint{};
          const auto dc = message == WM_PAINT ? BeginPaint(h, &paint) : reinterpret_cast<HDC>(w);
          RECT r{};
          GetClientRect(h, &r);
          {
            Gdiplus::Bitmap bitmap(pin->image.width, pin->image.height, pin->image.width * 4, PixelFormat32bppRGB,
                reinterpret_cast<BYTE*>(pin->image.pixels.data()));
            Gdiplus::Graphics g(dc);
            g.SetInterpolationMode(pin->scale == 1 ? Gdiplus::InterpolationModeNearestNeighbor : Gdiplus::InterpolationModeHighQualityBicubic);
            g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
            g.DrawImage(&bitmap, Gdiplus::Rect(0, 0, r.right, r.bottom), 0, 0, pin->image.width, pin->image.height, Gdiplus::UnitPixel);
          }
          ui::StrokeRoundRect(dc, {0, 0, r.right - 1, r.bottom - 1}, 0, ui::ToColorRef(ui::Palette(pin->board->actions.theme()).border));
          if (message == WM_PAINT) EndPaint(h, &paint);
          return 0;
        }
        case WM_LBUTTONDOWN:
          SetForegroundWindow(h);
          ReleaseCapture();
          SendMessageW(h, WM_NCLBUTTONDOWN, HTCAPTION, l);
          return 0;
        case WM_MOUSEWHEEL: {
          const POINT at{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
          const auto turns = GET_WHEEL_DELTA_WPARAM(w) / static_cast<double>(WHEEL_DELTA);
          if (GET_KEYSTATE_WPARAM(w) & MK_CONTROL) Fade(*pin, pin->alpha + static_cast<int>(turns * 20));
          else Zoom(*pin, std::pow(1.1, turns), at);
          return 0;
        }
        case WM_RBUTTONUP: {
          POINT at{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
          ClientToScreen(h, &at);
          pin->board->Menu(*pin, at);
          return 0;
        }
        case WM_KEYDOWN:
          if (w == VK_ESCAPE) { const auto id = pin->id; pin->board->Remove(id); return 0; }
          break;
        case WM_CLOSE: { const auto id = pin->id; pin->board->Remove(id); return 0; }
        default: break;
      }
    } catch (const std::exception& e) {
      pin->board->actions.notify(workbench::Wide(e.what()));
      return 0;
    }
    return DefWindowProcW(h, message, w, l);
  }
};
PinBoard::PinBoard(Actions actions) : impl_(std::make_unique<Impl>(std::move(actions))) {}
PinBoard::~PinBoard() = default;
void PinBoard::Show(const std::string& id, CaptureImage image, POINT near_point) {
  if (!image.Valid()) throw std::runtime_error("图像处理失败，原图已保留。");
  if (const auto found = impl_->pins.find(id); found != impl_->pins.end()) {
    Update(id, std::move(image));
    SetWindowPos(found->second->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    return;
  }
  if (impl_->pins.size() >= 20) throw std::runtime_error("最多同时贴 20 张图，请先关闭一些。");
  auto pin = std::make_unique<Impl::Pin>();
  pin->board = impl_.get();
  pin->id = id;
  pin->image = std::move(image);
  MONITORINFO monitor{sizeof(monitor)};
  GetMonitorInfoW(MonitorFromPoint(near_point, MONITOR_DEFAULTTONEAREST), &monitor);
  const auto& work = monitor.rcWork;
  // At its own size, unless that would cover most of the screen.
  pin->scale = (std::min)({1.0, (work.right - work.left) * 0.6 / pin->image.width, (work.bottom - work.top) * 0.6 / pin->image.height});
  const auto size = Impl::Size(*pin);
  WNDCLASSW type{};
  type.lpfnWndProc = Impl::Proc;
  type.hInstance = GetModuleHandleW(nullptr);
  type.hCursor = LoadCursorW(nullptr, IDC_SIZEALL);
  type.lpszClassName = L"XSIME.Capture.Pin";
  RegisterClassW(&type);
  const auto place = [](LONG wanted, LONG length, LONG low, LONG high) { return (std::max)(low, (std::min)(wanted, high - length)); };
  const auto shift = static_cast<LONG>(impl_->pins.size() % 5 * 24);
  pin->hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE, type.lpszClassName, L"贴图", WS_POPUP,
      place(near_point.x - size.cx / 2 + shift, size.cx, work.left, work.right),
      place(near_point.y - size.cy / 2 + shift, size.cy, work.top, work.bottom), size.cx, size.cy, nullptr, nullptr, type.hInstance, pin.get());
  if (!pin->hwnd) throw std::runtime_error("无法打开贴图。");
  SetLayeredWindowAttributes(pin->hwnd, 0, 255, LWA_ALPHA);
  const auto window = pin->hwnd;
  impl_->pins.emplace(id, std::move(pin));
  if (!impl_->hidden) ShowWindow(window, SW_SHOWNOACTIVATE);
}
void PinBoard::Update(const std::string& id, CaptureImage image) {
  const auto found = impl_->pins.find(id);
  if (found == impl_->pins.end() || !image.Valid()) return;
  auto& pin = *found->second;
  pin.image = std::move(image);
  const auto size = Impl::Size(pin);
  SetWindowPos(pin.hwnd, nullptr, 0, 0, size.cx, size.cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  InvalidateRect(pin.hwnd, nullptr, FALSE);
}
void PinBoard::Close(const std::string& id) { impl_->Remove(id); }
void PinBoard::Lock(const std::string& id) {
  if (const auto found = impl_->pins.find(id); found != impl_->pins.end()) Impl::SetLocked(*found->second, true);
}
bool PinBoard::AnyLocked() const {
  return std::any_of(impl_->pins.begin(), impl_->pins.end(), [](const auto& entry) { return entry.second->locked; });
}
void PinBoard::Unlock() { for (auto& [id, pin] : impl_->pins) Impl::SetLocked(*pin, false); }
void PinBoard::Hide() {
  impl_->hidden = true;
  for (auto& [id, pin] : impl_->pins) ShowWindow(pin->hwnd, SW_HIDE);
}
void PinBoard::Restore() {
  impl_->hidden = false;
  for (auto& [id, pin] : impl_->pins) ShowWindow(pin->hwnd, SW_SHOWNOACTIVATE);
}
std::set<std::string> PinBoard::Records() const {
  std::set<std::string> ids;
  for (const auto& [id, pin] : impl_->pins) ids.insert(id);
  return ids;
}
HWND PinBoard::Window(const std::string& id) const {
  const auto found = impl_->pins.find(id);
  return found == impl_->pins.end() ? nullptr : found->second->hwnd;
}
}  // namespace rimes::windows::peripherals
