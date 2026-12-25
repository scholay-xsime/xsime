#include "tool_window.hpp"

#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>

#include <algorithm>

namespace rimes::windows::workbench {
namespace {
// All of these windows live on the one interface thread.
std::map<std::wstring, std::weak_ptr<ToolWindow>>& Windows() {
  static std::map<std::wstring, std::weak_ptr<ToolWindow>> windows;
  return windows;
}
}  // namespace

ToolWindow::~ToolWindow() {
  fonts_.Release();
  if (background_) DeleteObject(background_);
  if (surface_) DeleteObject(surface_);
}
std::shared_ptr<ToolWindow> ToolWindow::Find(const wchar_t* name) {
  const auto at = Windows().find(name);
  return at == Windows().end() ? nullptr : at->second.lock();
}
bool ToolWindow::Open(HWND owner, const wchar_t* name, const wchar_t* title, Size size, ui::ThemeId theme) {
  name_ = name; size_ = size; self_ = shared_from_this();
  const auto keep = self_;
  WNDCLASSW type{};
  type.hInstance = GetModuleHandleW(nullptr); type.lpszClassName = name; type.lpfnWndProc = Procedure;
  type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  RegisterClassW(&type);
  dpi_ = owner ? GetDpiForWindow(owner) : GetDpiForSystem();
  if (!dpi_) dpi_ = 96;
  MONITORINFO monitor{sizeof(monitor), {}, {}, 0};
  RECT area{};
  if (GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTOPRIMARY), &monitor)) area = monitor.rcWork;
  else SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
  const int width = (std::min)(Px(size.width), static_cast<int>(area.right - area.left));
  const int height = (std::min)(Px(size.height), static_cast<int>(area.bottom - area.top));
  if (!CreateWindowExW(WS_EX_CONTROLPARENT, name, title, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
          area.left + (area.right - area.left - width) / 2, area.top + (area.bottom - area.top - height) / 2,
          width, height, owner, nullptr, type.hInstance, this)) { self_.reset(); return false; }
  Windows()[name_] = keep;
  dpi_ = GetDpiForWindow(window_);
  fonts_.Ensure(dpi_);
  Build();
  ApplyTheme(theme);
  Relayout();
  ShowWindow(window_, SW_SHOWNORMAL);
  SetForegroundWindow(window_);
  return true;
}
void ToolWindow::Show(ui::ThemeId theme) {
  ApplyTheme(theme);
  ShowWindow(window_, IsIconic(window_) ? SW_RESTORE : SW_SHOWNORMAL);
  SetForegroundWindow(window_);
}
void ToolWindow::ApplyTheme(ui::ThemeId theme) {
  theme_ = theme;
  const auto& p = Colors();
  if (background_) DeleteObject(background_);
  if (surface_) DeleteObject(surface_);
  background_ = CreateSolidBrush(ui::ToColorRef(p.settings_background));
  surface_ = CreateSolidBrush(ui::ToColorRef(p.surface));
  BOOL dark = p.dark;
  const COLORREF caption = ui::ToColorRef(p.settings_background), text = ui::ToColorRef(p.text_primary);
  DwmSetWindowAttribute(window_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
  DwmSetWindowAttribute(window_, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
  DwmSetWindowAttribute(window_, DWMWA_TEXT_COLOR, &text, sizeof(text));
  Themed();
  RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}
HWND ToolWindow::Add(const wchar_t* type, const wchar_t* text, int id, DWORD style, DWORD extended) {
  const auto child = CreateWindowExW(extended, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, window_,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
  SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(fonts_.body), FALSE);
  if (style & WS_TABSTOP) SetWindowSubclass(child, ChildProcedure, 1, reinterpret_cast<DWORD_PTR>(this));
  return child;
}
void ToolWindow::Place(int id, int x, int y, int width, int height, HFONT font) {
  const auto child = Item(id);
  SetWindowPos(child, nullptr, Px(x), Px(y), Px(width), Px(height), SWP_NOACTIVATE | SWP_NOZORDER);
  SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font ? font : fonts_.body), FALSE);
}
void ToolWindow::Text(int id, const std::wstring& text) {
  const auto child = Item(id);
  std::wstring now(static_cast<std::size_t>(GetWindowTextLengthW(child)), L'\0');
  if (!now.empty()) GetWindowTextW(child, now.data(), static_cast<int>(now.size()) + 1);
  if (now != text) { SetWindowTextW(child, text.c_str()); InvalidateRect(child, nullptr, TRUE); }
}
void ToolWindow::Enable(int id, bool enabled) {
  const auto child = Item(id);
  if ((IsWindowEnabled(child) != FALSE) == enabled) return;
  EnableWindow(child, enabled); InvalidateRect(child, nullptr, FALSE);
}
void ToolWindow::Mark(int id, bool marked) {
  if (const auto now = marks_.find(id); now != marks_.end() && now->second == marked) return;
  marks_[id] = marked; InvalidateRect(Item(id), nullptr, FALSE); }
void ToolWindow::Check(int id, bool checked) { checks_[id] = checked; InvalidateRect(Item(id), nullptr, FALSE); }
unsigned ToolWindow::Menu(int below, const std::vector<ui::OwnerMenuItem>& items) {
  const auto keep = shared_from_this();
  const auto menu = CreatePopupMenu();
  for (const auto& item : items) {
    if (item.separator) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    else AppendMenuW(menu, MF_STRING | (item.checked ? MF_CHECKED : 0U) | (item.enabled ? 0U : MF_GRAYED), item.id, item.text.c_str());
  }
  RECT box{}; GetWindowRect(Item(below), &box);
  const auto chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, box.left, box.bottom, 0, window_, nullptr);
  DestroyMenu(menu);
  return window_ ? static_cast<unsigned>(chosen) : 0;
}
bool ToolWindow::Ask(const std::wstring& title, const std::wstring& detail, bool warning) {
  const auto keep = shared_from_this();
  wchar_t caption[128]{}; GetWindowTextW(window_, caption, 128);
  return MessageBoxW(window_, (title + L"\n\n" + detail).c_str(), caption,
      MB_OKCANCEL | (warning ? MB_ICONWARNING | MB_DEFBUTTON2 : MB_ICONQUESTION)) == IDOK && window_;
}
void ToolWindow::Tell(const std::wstring& title, const std::wstring& detail) {
  const auto keep = shared_from_this();
  MessageBoxW(window_, detail.c_str(), title.c_str(), MB_OK | MB_ICONWARNING);
}
void ToolWindow::Relayout() {
  if (!window_) return;
  fonts_.Ensure(dpi_);
  RECT client{}; GetClientRect(window_, &client);
  Arrange(MulDiv(client.right, 96, static_cast<int>(dpi_)), MulDiv(client.bottom, 96, static_cast<int>(dpi_)));
  RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}
void ToolWindow::DrawButton(const DRAWITEMSTRUCT& draw) {
  const auto& p = Colors();
  const int id = static_cast<int>(draw.CtlID);
  const auto check = checks_.find(id);
  const auto mark = marks_.find(id);
  const bool disabled = (draw.itemState & ODS_DISABLED) != 0, focus = (draw.itemState & ODS_FOCUS) != 0;
  const bool chosen = mark != marks_.end() && mark->second;
  wchar_t text[256]{}; GetWindowTextW(draw.hwndItem, text, 256);
  auto rect = draw.rcItem;
  ui::FillRectColor(draw.hDC, rect, ui::ToColorRef(p.settings_background));
  const auto old = SelectObject(draw.hDC, fonts_.body);
  SetBkMode(draw.hDC, TRANSPARENT);
  SetTextColor(draw.hDC, ui::ToColorRef(disabled ? p.text_muted : p.text_primary));
  if (check != checks_.end()) {
    const int side = Px(16), top = rect.top + (rect.bottom - rect.top - side) / 2;
    const RECT box{rect.left + 1, top, rect.left + 1 + side, top + side};
    ui::FillRoundRect(draw.hDC, box, Px(4), ui::ToColorRef(check->second && !disabled ? p.accent : p.surface));
    ui::StrokeRoundRect(draw.hDC, box, Px(4), ui::ToColorRef(focus || check->second ? p.accent : p.border_strong));
    if (check->second) {
      SetTextColor(draw.hDC, ui::ToColorRef(disabled ? p.text_muted : p.accent_foreground));
      auto glyph = box; DrawTextW(draw.hDC, L"✓", 1, &glyph, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
      SetTextColor(draw.hDC, ui::ToColorRef(disabled ? p.text_muted : p.text_primary));
    }
    rect.left += side + Px(8);
    DrawTextW(draw.hDC, text, -1, &rect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  } else {
    ui::FillRoundRect(draw.hDC, rect, Px(6), ui::ToColorRef(chosen || (draw.itemState & ODS_SELECTED) ? p.surface_tertiary : p.surface));
    ui::StrokeRoundRect(draw.hDC, rect, Px(6), ui::ToColorRef(chosen || focus ? p.accent : p.border));
    DrawTextW(draw.hDC, text, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  }
  SelectObject(draw.hDC, old);
}
LRESULT CALLBACK ToolWindow::ChildProcedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR, DWORD_PTR value) {
  auto* self = reinterpret_cast<ToolWindow*>(value);
  if (message == WM_NCDESTROY) RemoveWindowSubclass(window, ChildProcedure, 1);
  if (message == WM_KEYDOWN) {
    const auto keep = self->shared_from_this();
    const auto key = static_cast<unsigned>(wparam);
    if (self->KeyDown(window, key)) return 0;
    if (key == VK_ESCAPE) { PostMessageW(self->window_, WM_CLOSE, 0, 0); return 0; }
    if (key == VK_TAB) {
      if (const auto next = GetNextDlgTabItem(self->window_, window, (GetKeyState(VK_SHIFT) & 0x8000) != 0)) SetFocus(next);
      return 0;
    }
    wchar_t type[16]{}; GetClassNameW(window, type, 16);
    if (key == VK_RETURN && IsWindowEnabled(window) && !lstrcmpiW(type, L"BUTTON")) { SendMessageW(window, BM_CLICK, 0, 0); return 0; }
  }
  if (message == WM_CHAR && (wparam == VK_TAB || wparam == VK_ESCAPE)) return 0;
  return DefSubclassProc(window, message, wparam, lparam);
}
LRESULT CALLBACK ToolWindow::Procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_NCCREATE) {
    auto* created = static_cast<ToolWindow*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
    created->window_ = window;
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(created));
  }
  auto* self = reinterpret_cast<ToolWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
  if (!self) return DefWindowProcW(window, message, wparam, lparam);
  const auto keep = self->self_;
  if (message == WM_NCDESTROY) {
    (void)self->Message(message, wparam, lparam);
    SetWindowLongPtrW(window, GWLP_USERDATA, 0);
    Windows().erase(self->name_);
    self->window_ = nullptr;
    self->self_.reset();
    return DefWindowProcW(window, message, wparam, lparam);
  }
  return self->Handle(message, wparam, lparam);
}
LRESULT ToolWindow::Handle(UINT message, WPARAM wparam, LPARAM lparam) {
  if (const auto result = Message(message, wparam, lparam)) return *result;
  switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
      PAINTSTRUCT paint{}; const auto dc = BeginPaint(window_, &paint);
      FillRect(dc, &paint.rcPaint, background_ ? background_ : GetSysColorBrush(COLOR_WINDOW));
      if (background_) Paint(dc);
      EndPaint(window_, &paint); return 0;
    }
    case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX: {
      const auto dc = reinterpret_cast<HDC>(wparam); const auto& p = Colors();
      const bool plain = message == WM_CTLCOLORSTATIC;
      const bool muted = muted_.contains(GetDlgCtrlID(reinterpret_cast<HWND>(lparam)));
      SetBkColor(dc, ui::ToColorRef(plain ? p.settings_background : p.surface));
      SetTextColor(dc, ui::ToColorRef(muted ? p.text_muted : p.text_primary));
      return reinterpret_cast<LRESULT>(plain ? background_ : surface_);
    }
    case WM_DRAWITEM: {
      const auto* draw = reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
      if (draw && draw->CtlType == ODT_BUTTON) { DrawButton(*draw); return TRUE; }
      break;
    }
    case WM_COMMAND: if (lparam) { Command(LOWORD(wparam), HIWORD(wparam)); return 0; } break;
    case WM_SIZE: if (background_ && wparam != SIZE_MINIMIZED) Relayout(); return 0;
    case WM_DPICHANGED: {
      dpi_ = HIWORD(wparam);
      const auto* rect = reinterpret_cast<RECT*>(lparam);
      SetWindowPos(window_, nullptr, rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top, SWP_NOACTIVATE | SWP_NOZORDER);
      Relayout(); return 0;
    }
    case WM_GETMINMAXINFO:
      reinterpret_cast<MINMAXINFO*>(lparam)->ptMinTrackSize = {Px(size_.minimum_width), Px(size_.minimum_height)};
      return 0;
    case WM_KEYDOWN: if (wparam == VK_ESCAPE) { PostMessageW(window_, WM_CLOSE, 0, 0); return 0; } break;
    case WM_CLOSE: if (MayClose()) DestroyWindow(window_); return 0;
  }
  return DefWindowProcW(window_, message, wparam, lparam);
}
}  // namespace rimes::windows::workbench
