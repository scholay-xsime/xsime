#include "reference_window.hpp"

#include <commctrl.h>
#include <windowsx.h>

#include "appearance.hpp"
#include "reference.hpp"

namespace rimes::windows::peripherals {
using workbench::Utf8;
using workbench::Wide;
namespace {
constexpr int kTitle = 100, kType = 101, kFirstField = 110, kStyle = 130, kCopy = 200, kSave = 201;
constexpr int kLabelWidth = 112, kRow = 32, kWidth = 560;
constexpr int kRows = 3 + static_cast<int>(reference::kFields.size());
constexpr int kPreviewTop = 14 + kRows * kRow + 6, kPreviewHeight = 74;
constexpr int kHeight = kPreviewTop + kPreviewHeight + 56;
std::string Style(const Store& store) {
  const auto saved = store.Preferences().value("reference_style", "gbt7714");
  for (const auto& style : reference::kStyles) if (saved == style.id) return saved;
  return reference::kStyles[0].id;
}
std::wstring WindowText(HWND window) {
  std::wstring value(static_cast<std::size_t>(GetWindowTextLengthW(window)) + 1, L'\0');
  value.resize(static_cast<std::size_t>(GetWindowTextW(window, value.data(), static_cast<int>(value.size()))));
  return value;
}
}  // namespace
std::optional<std::string> Citation(const Store& store, const Json& item) {
  return reference::Format(item.value("title", ""), reference::Read(item), Style(store));
}
struct ReferenceWindow::Impl {
  Store& store;
  std::function<void(const Json&)> saved;
  Copy copy;
  std::function<ui::ThemeId()> theme;
  HWND hwnd = nullptr;
  HFONT font = nullptr;
  Json item;
  std::wstring preview, notice;
  bool ready = false, dirty = false, loading = false;
  Impl(Store& s, std::function<void(const Json&)> done, Copy writer, std::function<ui::ThemeId()> t)
      : store(s), saved(std::move(done)), copy(std::move(writer)), theme(std::move(t)) {}
  ~Impl() {
    if (hwnd) DestroyWindow(hwnd);
    if (font) DeleteObject(font);
  }
  int S(int value) const { return MulDiv(value, static_cast<int>(GetDpiForWindow(hwnd)), 96); }
  HWND C(int id) const { return GetDlgItem(hwnd, id); }
  std::string Get(int id) const { return Utf8(WindowText(C(id))); }
  appearance::Colors Colors() const { return appearance::Palette(theme(), true); }
  void Make(int id, const wchar_t* type, DWORD style, const wchar_t* text = L"") {
    CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style, 0, 0, 1, 1, hwnd,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
  }
  void Create() {
    WNDCLASSW type{};
    type.lpfnWndProc = Proc;
    type.hInstance = GetModuleHandleW(nullptr);
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.lpszClassName = L"XSIME.Reference.Window";
    RegisterClassW(&type);
    hwnd = CreateWindowExW(WS_EX_APPWINDOW, type.lpszClassName, L"文献引用", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, 1, 1, nullptr, nullptr, type.hInstance, this);
    if (!hwnd) throw std::runtime_error("无法打开文献引用。");
    Make(kTitle, L"EDIT", ES_AUTOHSCROLL);
    Make(kType, L"COMBOBOX", CBS_DROPDOWNLIST | WS_VSCROLL);
    for (const auto& value : reference::kTypes)
      SendMessageW(C(kType), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Wide(value.title).c_str()));
    for (std::size_t i = 0; i < reference::kFields.size(); ++i) {
      const int id = kFirstField + static_cast<int>(i);
      Make(id, L"EDIT", ES_AUTOHSCROLL);
      SendMessageW(C(id), EM_SETLIMITTEXT, 1024, 0);
      SendMessageW(C(id), EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(Wide(reference::kFields[i].hint).c_str()));
    }
    Make(kStyle, L"COMBOBOX", CBS_DROPDOWNLIST | WS_VSCROLL);
    for (const auto& value : reference::kStyles)
      SendMessageW(C(kStyle), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Wide(value.title).c_str()));
    Make(kCopy, L"BUTTON", BS_OWNERDRAW, L"复制参考文献");
    Make(kSave, L"BUTTON", BS_OWNERDRAW, L"保存");
    Layout();
  }
  void Layout() {
    if (font) DeleteObject(font);
    font = CreateFontW(-S(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    RECT frame{0, 0, S(kWidth), S(kHeight)};
    AdjustWindowRectExForDpi(&frame, static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE)), FALSE,
        static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)), GetDpiForWindow(hwnd));
    SetWindowPos(hwnd, nullptr, 0, 0, frame.right - frame.left, frame.bottom - frame.top,
        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    int row = 0;
    const auto place = [&](int id, int height) {
      SetWindowPos(C(id), nullptr, S(16 + kLabelWidth), S(14 + row * kRow), S(kWidth - 32 - kLabelWidth), S(height),
          SWP_NOZORDER | SWP_NOACTIVATE);
      SendMessageW(C(id), WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
      ++row;
    };
    place(kTitle, 24);
    place(kType, 200);
    for (int i = 0; i < static_cast<int>(reference::kFields.size()); ++i) place(kFirstField + i, 24);
    place(kStyle, 200);
    SetWindowPos(C(kSave), nullptr, S(kWidth - 16 - 76), S(kHeight - 44), S(76), S(30), SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(C(kCopy), nullptr, S(kWidth - 16 - 76 - 8 - 120), S(kHeight - 44), S(120), S(30),
        SWP_NOZORDER | SWP_NOACTIVATE);
  }
  reference::Reference Fields() const {
    reference::Reference value;
    const auto type = SendMessageW(C(kType), CB_GETCURSEL, 0, 0);
    if (type >= 0) value.type = reference::kTypes.at(static_cast<std::size_t>(type)).id;
    for (std::size_t i = 0; i < reference::kFields.size(); ++i)
      value.fields[reference::kFields[i].id] = Get(kFirstField + static_cast<int>(i));
    return value;
  }
  std::optional<std::string> Text() const {
    const auto style = SendMessageW(C(kStyle), CB_GETCURSEL, 0, 0);
    return reference::Format(Get(kTitle), Fields(),
        reference::kStyles.at(style < 0 ? 0 : static_cast<std::size_t>(style)).id);
  }
  void Refresh() {
    const auto text = Text();
    ready = text.has_value();
    if (text) preview = Wide(*text);
    else {
      std::string missing;
      for (const auto& name : Fields().Missing()) missing += (missing.empty() ? "" : "、") + name;
      preview = Wide("补齐" + (missing.empty() ? std::string("标题") : missing) + "后可生成引用");
    }
    EnableWindow(C(kCopy), ready);
    InvalidateRect(hwnd, nullptr, FALSE);
  }
  void Load(const Json& next) {
    loading = true;
    item = next;
    notice.clear();
    const auto value = reference::Read(item);
    SetWindowTextW(C(kTitle), Wide(item.value("title", "")).c_str());
    for (std::size_t i = 0; i < reference::kTypes.size(); ++i)
      if (value.type == reference::kTypes[i].id) SendMessageW(C(kType), CB_SETCURSEL, i, 0);
    for (std::size_t i = 0; i < reference::kFields.size(); ++i)
      SetWindowTextW(C(kFirstField + static_cast<int>(i)), Wide(value.Get(reference::kFields[i].id)).c_str());
    const auto style = Style(store);
    for (std::size_t i = 0; i < reference::kStyles.size(); ++i)
      if (style == reference::kStyles[i].id) SendMessageW(C(kStyle), CB_SETCURSEL, i, 0);
    loading = dirty = false;
    Refresh();
  }
  void Save() {
    auto value = store.Get(item.at("id"));
    value["title"] = Get(kTitle);
    value["reference"] = reference::Write(Fields());
    item = store.Save(value, item.at("revision"));
    dirty = false;
    notice = L"已保存";
    if (saved) saved(item);
    InvalidateRect(hwnd, nullptr, FALSE);
  }
  bool Leave() {
    if (!hwnd || !IsWindowVisible(hwnd) || !dirty) return true;
    const auto answer = MessageBoxW(hwnd, L"保存对文献信息的修改？", L"文献引用", MB_YESNOCANCEL);
    if (answer == IDCANCEL) return false;
    if (answer == IDYES) Save();
    dirty = false;
    return true;
  }
  void Command(int id, int code) {
    if (id == kSave && code == BN_CLICKED) return Save();
    if (id == kCopy && code == BN_CLICKED) {
      const auto text = Text();
      if (!text) return;
      if (!copy(hwnd, *text)) throw std::runtime_error("剪贴板忙，请重试。");
      notice = L"已复制";
      InvalidateRect(hwnd, nullptr, FALSE);
      return;
    }
    if (loading) return;
    if (id == kStyle && code == CBN_SELCHANGE) {
      auto preferences = store.Preferences();
      preferences["reference_style"] =
          reference::kStyles.at(static_cast<std::size_t>(SendMessageW(C(kStyle), CB_GETCURSEL, 0, 0))).id;
      store.Preferences(preferences);
      notice.clear();
      Refresh();
    } else if (code == EN_CHANGE || (id == kType && code == CBN_SELCHANGE)) {
      dirty = true;
      notice.clear();
      Refresh();
    }
  }
  void Paint(HDC dc) {
    const appearance::Paint p(dc, GetDpiForWindow(hwnd));
    const auto c = Colors();
    RECT client{};
    GetClientRect(hwnd, &client);
    p.Fill(client, c.background);
    int row = 0;
    const auto label = [&](const wchar_t* text) {
      p.Text(text, p.R(16, 14 + row * kRow, kLabelWidth - 10, 24), 12, c.secondary);
      ++row;
    };
    label(L"标题");
    label(L"文献类型");
    for (const auto& field : reference::kFields) label(Wide(field.title).c_str());
    label(L"引用格式");
    p.Fill(p.R(16, kPreviewTop, kWidth - 32, kPreviewHeight), c.sidebar, 6);
    p.Text(preview, p.R(26, kPreviewTop + 8, kWidth - 52, kPreviewHeight - 14), 12, ready ? c.text : c.secondary,
        FW_NORMAL, DT_WORDBREAK | DT_END_ELLIPSIS);
    p.Text(notice, p.R(16, kHeight - 44, 260, 30), 12, c.secondary);
  }
  static LRESULT CALLBACK Proc(HWND h, UINT message, WPARAM w, LPARAM l) {
    auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
      self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
      self->hwnd = h;
      SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(h, message, w, l);
    try {
      switch (message) {
        case WM_COMMAND: self->Command(LOWORD(w), HIWORD(w)); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PRINTCLIENT: self->Paint(reinterpret_cast<HDC>(w)); return 0;
        case WM_PAINT: {
          PAINTSTRUCT paint{};
          auto dc = BeginPaint(h, &paint);
          self->Paint(dc);
          EndPaint(h, &paint);
          return 0;
        }
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
        case WM_CTLCOLORSTATIC: {
          const auto c = self->Colors();
          auto dc = reinterpret_cast<HDC>(w);
          SetTextColor(dc, ui::ToColorRef(c.text));
          SetBkColor(dc, ui::ToColorRef(c.field));
          SetDCBrushColor(dc, ui::ToColorRef(c.field));
          return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
        }
        case WM_DRAWITEM: {
          const auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(l);
          const appearance::Paint p(item->hDC, GetDpiForWindow(h));
          const auto c = self->Colors();
          p.Fill(item->rcItem, c.background);
          p.Fill(item->rcItem, item->itemState & ODS_SELECTED ? c.selection : c.sidebar, 6);
          p.Stroke(item->rcItem, item->itemState & ODS_FOCUS ? c.accent : c.border, 6);
          p.Text(WindowText(item->hwndItem), item->rcItem, 12, item->itemState & ODS_DISABLED ? c.secondary : c.text,
              FW_NORMAL, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
          return TRUE;
        }
        case WM_DPICHANGED: {
          const auto* r = reinterpret_cast<RECT*>(l);
          SetWindowPos(h, nullptr, r->left, r->top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
          self->Layout();
          InvalidateRect(h, nullptr, TRUE);
          return 0;
        }
        case WM_CLOSE:
          if (self->Leave()) ShowWindow(h, SW_HIDE);
          return 0;
        case WM_NCDESTROY: self->hwnd = nullptr; break;
        default: break;
      }
    } catch (const std::exception& e) {
      self->notice = Wide(e.what());
      InvalidateRect(h, nullptr, FALSE);
      return 0;
    }
    return DefWindowProcW(h, message, w, l);
  }
};
ReferenceWindow::ReferenceWindow(Store& store, std::function<void(const Json&)> saved, Copy copy,
                                 std::function<ui::ThemeId()> theme)
    : impl_(std::make_unique<Impl>(store, std::move(saved), std::move(copy), std::move(theme))) {}
ReferenceWindow::~ReferenceWindow() = default;
void ReferenceWindow::Open(const Json& item) {
  if (!impl_->Leave()) return;
  if (!impl_->hwnd) impl_->Create();
  impl_->Load(impl_->store.Get(item.at("id")));
  ShowWindow(impl_->hwnd, SW_SHOWNORMAL);
  SetForegroundWindow(impl_->hwnd);
  SetFocus(impl_->C(kFirstField));
}
void ReferenceWindow::Protect() {
  if (impl_->hwnd) ShowWindow(impl_->hwnd, SW_HIDE);
}
HWND ReferenceWindow::Handle() const { return impl_->hwnd; }
std::wstring ReferenceWindow::Preview() const { return impl_->preview; }
bool ReferenceWindow::HandleMessage(MSG* message) {
  const auto window = impl_->hwnd;
  if (!window || (message->hwnd != window && !IsChild(window, message->hwnd))) return false;
  if (message->message == WM_KEYDOWN && message->wParam == VK_ESCAPE) {
    SendMessageW(window, WM_CLOSE, 0, 0);
    return true;
  }
  if (message->message == WM_KEYDOWN && message->wParam == 'S' && (GetKeyState(VK_CONTROL) & 0x8000)) {
    SendMessageW(window, WM_COMMAND, MAKEWPARAM(kSave, BN_CLICKED), 0);
    return true;
  }
  return IsDialogMessageW(window, message) != FALSE;
}
}  // namespace rimes::windows::peripherals
