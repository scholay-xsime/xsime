#pragma once
#include <windows.h>

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "../ui/menu_draw.hpp"
#include "../ui/settings_paint.hpp"

// The frame shared by the small windows of official plug-ins: theme, fonts,
// scaling, drawn buttons, menus, Tab and Escape. One window per class name.
// It keeps itself alive until Windows has destroyed it, so a message box or a
// menu inside it may outlast the owner without leaving a dangling pointer.
namespace rimes::windows::workbench {
class ToolWindow : public std::enable_shared_from_this<ToolWindow> {
 public:
  struct Size { int width = 640, height = 450, minimum_width = 480, minimum_height = 320; };
  virtual ~ToolWindow();
  ToolWindow(const ToolWindow&) = delete;
  ToolWindow& operator=(const ToolWindow&) = delete;
  HWND window() const { return window_; }
  static std::shared_ptr<ToolWindow> Find(const wchar_t* name);
  // `this` must already be owned by a shared_ptr.
  bool Open(HWND owner, const wchar_t* name, const wchar_t* title, Size size, ui::ThemeId theme);
  void Show(ui::ThemeId theme);

 protected:
  ToolWindow() = default;
  virtual void Build() = 0;
  virtual void Arrange(int width, int height) = 0;  // in device-independent pixels
  virtual void Command(int id, int code) = 0;
  virtual std::optional<LRESULT> Message(UINT, WPARAM, LPARAM) { return std::nullopt; }
  virtual void Paint(HDC) {}
  virtual void Themed() {}
  virtual bool KeyDown(HWND, unsigned) { return false; }  // before Tab, Escape and Return
  virtual bool MayClose() { return true; }

  int Px(int value) const { return MulDiv(value, static_cast<int>(dpi_), 96); }
  RECT Box(int x, int y, int width, int height) const { return {Px(x), Px(y), Px(x + width), Px(y + height)}; }
  const ui::ThemePalette& Colors() const { return ui::Palette(theme_); }
  HWND Add(const wchar_t* type, const wchar_t* text, int id, DWORD style, DWORD extended = 0);
  HWND Label(int id, const wchar_t* text = L"", DWORD style = 0) { return Add(L"STATIC", text, id, SS_NOPREFIX | style); }
  HWND Button(int id, const wchar_t* text) { return Add(L"BUTTON", text, id, BS_OWNERDRAW | WS_TABSTOP); }
  HWND Item(int id) const { return GetDlgItem(window_, id); }
  void Place(int id, int x, int y, int width, int height, HFONT font = nullptr);
  void Text(int id, const std::wstring& text);  // only when it changed: no flicker
  void Enable(int id, bool enabled);
  void Visible(int id, bool visible) { ShowWindow(Item(id), visible ? SW_SHOWNA : SW_HIDE); }
  void Mark(int id, bool marked);   // the chosen one of a group
  void Check(int id, bool checked); // drawn as a check box
  bool Checked(int id) const { const auto at = checks_.find(id); return at != checks_.end() && at->second; }
  void Muted(int id) { muted_.insert(id); }
  unsigned Menu(int below, const std::vector<ui::OwnerMenuItem>& items);
  bool Ask(const std::wstring& title, const std::wstring& detail, bool warning);
  void Tell(const std::wstring& title, const std::wstring& detail);
  void Relayout();

  HWND window_ = nullptr;
  unsigned dpi_ = 96;
  ui::ThemeId theme_ = ui::DefaultThemeId();
  ui::SettingsFonts fonts_;
  HBRUSH background_ = nullptr, surface_ = nullptr;

 private:
  static LRESULT CALLBACK Procedure(HWND, UINT, WPARAM, LPARAM);
  static LRESULT CALLBACK ChildProcedure(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
  LRESULT Handle(UINT, WPARAM, LPARAM);
  void ApplyTheme(ui::ThemeId theme);
  void DrawButton(const DRAWITEMSTRUCT& draw);

  std::shared_ptr<ToolWindow> self_;
  std::shared_ptr<ui::SmoothShapesSession> shapes_ = ui::AcquireSmoothShapes();
  std::wstring name_;
  Size size_;
  std::map<int, bool> marks_, checks_;
  std::set<int> muted_;
};
}  // namespace rimes::windows::workbench
