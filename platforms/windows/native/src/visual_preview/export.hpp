#pragma once
#include <wincodec.h>
#include <wrl/client.h>
#include <filesystem>
#include <stdexcept>
#include <tuple>

#include "../../../../../Shared/ServiceCore/service_ai.hpp"
#include "../workbench/account_page.hpp"
#include "../workbench/tool_window.hpp"
#include "../workbench/window_picture.hpp"

// Offscreen fixture rendering using the production painters and child controls.
// No desktop capture, input synthesis, user preferences, or IME registration.
namespace parity_render {
using Microsoft::WRL::ComPtr;
inline void Require(HRESULT result) { if (FAILED(result)) throw std::runtime_error("render failed"); }
struct Canvas {
  HDC dc = CreateCompatibleDC(nullptr);
  HBITMAP bitmap = nullptr;
  HGDIOBJ previous = nullptr;
  RECT rect{};
  Canvas(int width, int height) : rect{0, 0, width, height} {
    BITMAPINFO info{}; info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width; info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!bitmap || !dc) throw std::runtime_error("canvas unavailable");
    previous = SelectObject(dc, bitmap);
  }
  ~Canvas() { SelectObject(dc, previous); DeleteObject(bitmap); DeleteDC(dc); }
  void Save(const std::filesystem::path& path, IWICImagingFactory* factory) {
    ComPtr<IWICBitmap> source; ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder; ComPtr<IWICBitmapFrameEncode> frame;
    Require(factory->CreateBitmapFromHBITMAP(bitmap, nullptr, WICBitmapIgnoreAlpha, &source));
    Require(factory->CreateStream(&stream)); Require(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE));
    Require(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder));
    Require(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache));
    Require(encoder->CreateNewFrame(&frame, nullptr)); Require(frame->Initialize(nullptr));
    Require(frame->SetSize(rect.right, rect.bottom));
    auto format = GUID_WICPixelFormat24bppBGR; Require(frame->SetPixelFormat(&format));
    Require(frame->WriteSource(source.Get(), nullptr)); Require(frame->Commit()); Require(encoder->Commit());
  }
};
// The buttons of a page are drawn by the page itself, also under a window nobody sees.
inline void PrintAccountPage(HWND page, HDC dc) {
  RECT client{}; GetClientRect(page, &client);
  IntersectClipRect(dc, 0, 0, client.right, client.bottom);
  SendMessageW(page, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
  for (HWND child = GetWindow(page, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
    wchar_t kind[32]{}; GetClassNameW(child, kind, 32);
    if (!(GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE) || _wcsicmp(kind, L"BUTTON") != 0) continue;
    DRAWITEMSTRUCT draw{};
    draw.CtlType = ODT_BUTTON; draw.CtlID = static_cast<UINT>(GetDlgCtrlID(child)); draw.itemAction = ODA_DRAWENTIRE;
    draw.itemState = IsWindowEnabled(child) ? 0 : ODS_DISABLED; draw.hwndItem = child; draw.hDC = dc;
    RECT box{}; GetWindowRect(child, &box); MapWindowPoints(nullptr, page, reinterpret_cast<POINT*>(&box), 2);
    GetClientRect(child, &draw.rcItem);
    const int saved = SaveDC(dc); POINT origin{}; GetViewportOrgEx(dc, &origin);
    SetViewportOrgEx(dc, origin.x + box.left, origin.y + box.top, nullptr);
    SendMessageW(page, WM_DRAWITEM, draw.CtlID, reinterpret_cast<LPARAM>(&draw));
    RestoreDC(dc, saved);
  }
}
// The settings window with the page in it, and once more from its end where it is longer.
inline HWND SaveAccountPage(HWND settings, const std::filesystem::path& directory, const std::wstring& name, IWICImagingFactory* imaging) {
  const auto page = FindWindowExW(settings, nullptr, L"Rimes.AccountPage", nullptr);
  if (!page) throw std::runtime_error("account page missing");
  for (const bool end : {false, true}) {
    SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE};
    const auto bar = GetDlgItem(page, 7200);
    GetScrollInfo(bar, SB_CTL, &info);
    if (end && info.nMax < static_cast<int>(info.nPage)) break;
    if (end) SendMessageW(page, WM_VSCROLL, SB_BOTTOM, 0);
    RECT rect{}; GetClientRect(settings, &rect); Canvas canvas(rect.right, rect.bottom);
    SendMessageW(settings, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(canvas.dc), PRF_CLIENT);
    RECT box{}; GetWindowRect(page, &box); MapWindowPoints(nullptr, settings, reinterpret_cast<POINT*>(&box), 2);
    const int saved = SaveDC(canvas.dc); SetViewportOrgEx(canvas.dc, box.left, box.top, nullptr);
    PrintAccountPage(page, canvas.dc);
    RestoreDC(canvas.dc, saved);
    canvas.Save(directory / (name + (end ? L"-end" : L"") + L".png"), imaging);
  }
  return page;
}
// 设置 > 账号 with an invented account, in every state a user can meet.
inline void ExportAccount(const std::filesystem::path& directory, IWICImagingFactory* imaging) {
  using namespace rimes::windows;
  namespace service = xsime::service;
  using Phase = service::ServiceAccountState::Phase;
  workbench::AccountView out;
  out.state.loaded = out.state.ai_checked = true;
  auto waiting = out;
  waiting.state.phase = Phase::SigningIn; waiting.state.busy = true;
  auto offline = out;
  offline.state.error = service::ServiceError::StoreLocked();
  auto deleted = out;
  deleted.state.account_deleted = true;
  auto member = out;
  member.state.phase = Phase::SignedIn;
  service::ServiceCredentials credentials;
  credentials.email = "name@example.com"; credentials.improvement = true;
  member.state.credentials = credentials;
  member.state.ai = "https://service.example/api/ai/v1";
  const auto now = service::Now();
  member.state.ai_allowance = service::ServiceAiAllowance(100, 86, std::vector<service::ServiceAiWindow>{
      {service::ServiceAiPeriod::FiveHours, 100, 86, now + 3 * 3600}, {service::ServiceAiPeriod::Week, 1000, 640, now + 4 * 86400}});
  member.membership = service::ServiceMembership{"member", {}, {"ai"}};
  member.host = "xsime.com"; member.account_page = "https://service.example/account/"; member.privacy_page = "https://service.example/privacy/";
  member.uses_service_ai = true;
  auto plain = member;
  plain.membership.reset(); plain.uses_service_ai = false; plain.state.credentials->email.clear();
  plain.state.credentials->identities = {{"google", "somebody"}};
  plain.state.ai_allowance = service::ServiceAiAllowance(20, 0, std::vector<service::ServiceAiWindow>{{service::ServiceAiPeriod::Month, 20, 0, now + 9 * 86400}});
  const std::pair<const wchar_t*, workbench::AccountView> states[] = {
      {L"signed-out", out}, {L"waiting", waiting}, {L"unreadable", offline}, {L"deleted", deleted}, {L"member", member}, {L"used-up", plain}};
  for (const unsigned dpi : {96U, 144U}) for (const int theme : {0, 1}) for (const auto& [name, view] : states) {
    workbench::SettingsUiCallbacks callbacks;
    callbacks.load = [theme] { workbench::Settings s; s.theme = ui::ThemeIdString(static_cast<ui::ThemeId>(theme)); return s; };
    callbacks.account.view = [&view] { return view; };
    workbench::SettingsUiHost settings(callbacks);
    settings.OpenPage(nullptr, ui::SettingsPage::kAccount, 0, false);
    RECT outer{0, 0, MulDiv(ui::SettingsMetrics{}.client_width_dip, dpi, 96), MulDiv(ui::SettingsMetrics{}.client_height_dip, dpi, 96)};
    AdjustWindowRectExForDpi(&outer, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
    RECT place{0, 0, outer.right - outer.left, outer.bottom - outer.top};
    settings.FixScale(dpi);
    SetWindowPos(settings.hwnd(), nullptr, 0, 0, place.right, place.bottom, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    const auto page = SaveAccountPage(settings.hwnd(), directory, L"account-" + std::wstring(name) + (theme ? L"-day" : L"-night") + (dpi == 96 ? L"-100" : L"-150"), imaging);
    if (view.state.phase != Phase::SignedIn) continue;
    // Deleting the account, with a password to type and without one.
    const int button = workbench::AccountPage::ControlId(workbench::AccountCommand::kDeleteAccount);
    SendMessageW(page, WM_COMMAND, MAKEWPARAM(button, BN_CLICKED), reinterpret_cast<LPARAM>(GetDlgItem(page, button)));
    const auto deleting = workbench::ToolWindow::Find(L"Rimes.AccountDeletion");
    if (!deleting) throw std::runtime_error("deletion window missing");
    const auto window = deleting->window();
    const int own = static_cast<int>(GetDpiForWindow(window)), wanted = static_cast<int>(dpi);
    RECT box{}; GetWindowRect(window, &box);
    box.right = box.left + MulDiv(box.right - box.left, wanted, own);
    box.bottom = box.top + MulDiv(box.bottom - box.top, wanted, own);
    SendMessageW(window, WM_DPICHANGED, MAKEWPARAM(dpi, dpi), reinterpret_cast<LPARAM>(&box));
    // A new window reaches the desktop's own picture of it a moment later.
    for (const auto until = GetTickCount64() + 400; GetTickCount64() < until; Sleep(5))
      for (MSG next{}; PeekMessageW(&next, nullptr, 0, 0, PM_REMOVE);) { TranslateMessage(&next); DispatchMessageW(&next); }
    workbench::SaveWindowPicture(window, directory / (L"account-delete-" + std::wstring(view.state.credentials->HasPassword() ? L"password" : L"on-site") +
                                                      (theme ? L"-day" : L"-night") + (dpi == 96 ? L"-100" : L"-150") + L".png"));
    DestroyWindow(window);
  }
}
// 设置 > 账号 > 我的设备 and 设置同步, with invented devices.
inline void ExportDevices(const std::filesystem::path& directory, IWICImagingFactory* imaging) {
  using namespace rimes::windows;
  namespace service = xsime::service;
  using Pairing = service::DevicePairingState;
  using Failure = service::DevicePairingFailure;
  const auto now = service::Now();
  workbench::AccountView paired;
  paired.state.loaded = true;
  paired.state.phase = service::ServiceAccountState::Phase::SignedIn;
  auto& own = paired.devices;
  own.is_loaded = own.is_signed_in = own.can_send = own.can_sync = true;
  own.name = "书房的电脑";
  const auto phone = service::DeviceIdentity::Create().id();
  own.devices = {{phone, "口袋里的手机", service::Platform::Ios, service::LinkedDevice::Status::Paired, now - 20 * 86400, now - 300},
                 {service::DeviceIdentity::Create().id(), "办公室的电脑", service::Platform::MacOs, service::LinkedDevice::Status::Away, now - 60 * 86400, now - 5 * 86400}};
  own.unpaired = {{service::DeviceIdentity::Create().id(), "平板", service::Platform::Android, service::LinkedDevice::Status::Unpaired}};
  own.sync.kind = service::SettingsSyncState::Kind::UpToDate;
  own.sync.at = now - 120;
  auto alone = paired;
  alone.devices.devices.clear(); alone.devices.unpaired.clear(); alone.devices.sync = {};
  auto plain = alone;
  plain.devices.can_send = plain.devices.can_sync = false;
  auto code = paired;
  // Nothing that could let anybody in: it only has the length of a real one.
  code.devices.pairing = Pairing::Showing("preview:" + std::string(71, 'x'), now + 108);
  auto asking = paired;
  asking.devices.pairing = Pairing::Asking("新的手机", service::Platform::Ios); asking.may_allow = true;
  auto expired = alone;
  expired.devices.pairing = Pairing::Failed(Failure::Kind::Expired);
  auto no_key = paired;
  no_key.devices.sync.kind = service::SettingsSyncState::Kind::WaitingForKey;
  // The switch for the phones, turned on, with few rows above it so that it is in the picture.
  auto giving = alone;
  giving.gives_clipboard = true;
  const std::tuple<const wchar_t*, int, workbench::AccountView> states[] = {
      {L"devices-paired", 1, paired}, {L"devices-none", 1, alone}, {L"devices-no-member", 1, plain}, {L"devices-code", 1, code},
      {L"devices-asking", 1, asking}, {L"devices-expired", 1, expired}, {L"devices-clipboard-on", 1, giving}, {L"sync-on", 2, paired}, {L"sync-off", 2, alone}, {L"sync-no-key", 2, no_key}, {L"sync-no-member", 2, plain}};
  for (const unsigned dpi : {96U, 144U, 192U}) for (const int theme : {0, 1}) for (const auto& [name, tab, view] : states) {
    // At 200% the rows that are new: the page without a phone, with the switch off and on.
    if (dpi == 192 && std::wstring_view(name) != L"devices-none" && std::wstring_view(name) != L"devices-clipboard-on") continue;
    workbench::SettingsUiCallbacks callbacks;
    callbacks.load = [theme] { workbench::Settings s; s.theme = ui::ThemeIdString(static_cast<ui::ThemeId>(theme)); return s; };
    callbacks.account.view = [&view = view] { return view; };
    workbench::SettingsUiHost settings(callbacks);
    settings.OpenPage(nullptr, ui::SettingsPage::kAccount, tab, false);
    RECT outer{0, 0, MulDiv(ui::SettingsMetrics{}.client_width_dip, dpi, 96), MulDiv(ui::SettingsMetrics{}.client_height_dip, dpi, 96)};
    AdjustWindowRectExForDpi(&outer, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
    settings.FixScale(dpi);
    SetWindowPos(settings.hwnd(), nullptr, 0, 0, outer.right - outer.left, outer.bottom - outer.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    SaveAccountPage(settings.hwnd(), directory, std::wstring(name) + (theme ? L"-day" : L"-night") + (dpi == 96 ? L"-100" : dpi == 144 ? L"-150" : L"-200"), imaging);
  }
}
inline int Export(const std::filesystem::path& directory) {
  using namespace rimes::windows;
  try {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ComPtr<IWICImagingFactory> imaging;
    Require(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&imaging)));
    ComPtr<ID2D1Factory> factory; ComPtr<IDWriteFactory> write;
    Require(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf()));
    Require(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(write.GetAddressOf())));
    ComPtr<IDWriteTextFormat> body, label;
    Require(write->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12, L"zh-CN", &body));
    Require(write->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 10, L"zh-CN", &label));
    body->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP); label->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    std::filesystem::create_directories(directory);
    // Actual embedded icons, including the tray variant selected by Windows.
    // Render on both taskbar backgrounds to catch missing/incorrect resources.
      Canvas icons(420, 80);
    for (int row = 0; row < 2; ++row) {
        ui::FillRectColor(icons.dc, RECT{0, row * 40, 420, (row + 1) * 40},
                        row ? RGB(245, 245, 245) : RGB(32, 32, 32));
      int column = 0;
      for (const int resource : {IDI_RIMES_HORN_BLACK, IDI_RIMES_HORN_WHITE,
                                    IDI_RIMES_HORN_CONTRAST, 0, IDI_RIMES_MODE_ZH,
                                    IDI_RIMES_MODE_EN, IDI_RIMES_MODE_DISABLED}) {
        const HICON icon = resource
            ? static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),
                MAKEINTRESOURCEW(resource), IMAGE_ICON, 24, 24, 0))
            : ui::CreateTrayIcon(24);
        if (!icon) throw std::runtime_error("tray icon resource unavailable");
        DrawIconEx(icons.dc, column++ * 60 + 18, row * 40 + 8, icon, 24, 24,
                    0, nullptr, DI_NORMAL);
        DestroyIcon(icon);
      }
    }
    icons.Save(directory / L"tray-icons.png", imaging.Get());
    for (int theme = 0; theme < 4; ++theme) {
      for (const int dpi : {96, 144, 192}) {
        Canvas canvas(MulDiv(760, dpi, 96), MulDiv(580, dpi, 96));
        ComPtr<ID2D1DCRenderTarget> target; ComPtr<ID2D1SolidColorBrush> brush;
        const auto properties = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), static_cast<float>(dpi), static_cast<float>(dpi));
        Require(factory->CreateDCRenderTarget(&properties, &target));
        Require(target->BindDC(canvas.dc, &canvas.rect)); Require(target->CreateSolidColorBrush(D2D1::ColorF(0), &brush));
        target->BeginDraw(); target->Clear(ui::ColorF(ui::Palette(static_cast<ui::ThemeId>(theme)).settings_background));
        float top = 8;
        for (int scenario = 0; scenario < 6; ++scenario) {
          ui::BufferPaintState state; state.theme = static_cast<ui::ThemeId>(theme);
          state.visible = true; state.bound = true; state.capturing = true;
          state.source_blocks = {{L"现在可以在块之间插入", false}, {L"新的内容。", false}};
          state.insertion = 1; state.status = L"已关联输入框";
          if (scenario == 0) { state.preedit = L"nihao"; state.preedit_caret = 5; }
          if (scenario == 1 || scenario == 2) {
            state.mode = ui::BufferMode::kGenerate; state.busy = scenario == 1; state.ai_text = true;
            if (state.busy) { state.preview = L"正在整理你的想法…"; state.status = L"生成中…"; }
            else { state.result_blocks = {{L"这是生成的结果。", false}, {L"按快捷键逐块发送。", false}}; state.status = L"结果就绪"; }
          }
          state.show_phone = scenario == 0 || scenario == 2 || scenario == 3; state.phone_enabled = scenario != 0;
          if (scenario == 3) { state.mode = ui::BufferMode::kTranslate; state.translate = true;
            state.result_blocks = {{L"You can now insert ", false}, {L"text between blocks. ", false}};
            state.translation_speech = true;
            state.status = L"2 秒后上屏"; state.auto_send_seconds = 2; state.close_after_send = true; }
          if (scenario == 4) { state.mode = ui::BufferMode::kGenerate; state.status = L"等待生成"; }
          if (scenario == 5) { state.send_hold_progress = 0.55f; state.status = L"长按发送"; }
          const auto layout = ui::LayoutBuffer(state, 760);
          target->SetTransform(D2D1::Matrix3x2F::Translation(0, top));
          ui::DrawBufferWorkbench({target.Get(), write.Get(), body.Get(), label.Get(), brush.Get(), static_cast<float>(dpi)}, state, layout);
          top += layout.height_dip + 14;
        }
        Require(target->EndDraw());
        canvas.Save(directory / (L"buffer-" + std::to_wstring(theme) + L"-" + std::to_wstring(dpi) + L".png"), imaging.Get());
        for (const int width : {520, 680}) {
          Canvas translation(MulDiv(width, dpi, 96), MulDiv(105, dpi, 96));
          Require(target->BindDC(translation.dc, &translation.rect));
          target->BeginDraw(); target->SetTransform(D2D1::Matrix3x2F::Identity());
          target->Clear(ui::ColorF(ui::Palette(static_cast<ui::ThemeId>(theme)).settings_background));
          ui::BufferPaintState state; state.theme = static_cast<ui::ThemeId>(theme);
          state.mode = ui::BufferMode::kTranslate; state.translate = true;
          state.bound = state.capturing = state.translation_speech = true;
          state.source_blocks = {{L"我们下午去公园散步。", false}};
          state.ai_text = state.show_phone = state.phone_enabled = true;
          state.result_blocks = {{L"Let's take a walk ", false}, {L"in the park this ", false}, {L"afternoon. ", false}};
          state.status = L"结果就绪";
          ui::DrawBufferWorkbench({target.Get(), write.Get(), body.Get(), label.Get(), brush.Get(), static_cast<float>(dpi)},
              state, ui::LayoutBuffer(state, static_cast<float>(width)));
          Require(target->EndDraw());
          translation.Save(directory / (L"translation-" + std::to_wstring(theme) + L"-" + std::to_wstring(width) + L"-" + std::to_wstring(dpi) + L".png"), imaging.Get());
        }
      }
      workbench::SettingsUiCallbacks callbacks;
      callbacks.load = [theme] { workbench::Settings s; s.theme = ui::ThemeIdString(static_cast<ui::ThemeId>(theme)); s.auto_send_seconds = 2; s.close_after_send = true; return s; };
      callbacks.plugins = [] {
        std::vector<workbench::PluginView> entries;
        for (const auto& [id, name, kind] : std::vector<std::tuple<std::string, std::string, std::string>>{
                 {"builtin.apple-translation", "实时翻译", "buffer"},
                 {"builtin.fly-chord-learning", "并击", "extension"},
                 {"builtin.capsule.notes", "笔记", "capsule"},
                 {"builtin.mailbox.chat", "对话", "mailbox"},
                 {"builtin.mailbox.inbox", "收件", "mailbox"}}) {
          workbench::PluginView item;
          item.id = id; item.name = name; item.kind = kind;
          item.installed = item.enabled = item.bundled = true;
          item.can_install = kind == "buffer" || kind == "extension";
          entries.push_back(item);
        }
        return entries;
      };
      workbench::SettingsUiHost settings(callbacks);
      const auto save = [&](const std::wstring& name) {
        RECT rect{}; GetClientRect(settings.hwnd(), &rect); Canvas canvas(rect.right, rect.bottom);
        SendMessageW(settings.hwnd(), WM_PRINTCLIENT, reinterpret_cast<WPARAM>(canvas.dc), PRF_CLIENT);
        for (HWND child = GetWindow(settings.hwnd(), GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
          if (!(GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE)) continue;
          RECT child_rect{}; GetWindowRect(child, &child_rect);
          MapWindowPoints(nullptr, settings.hwnd(), reinterpret_cast<POINT*>(&child_rect), 2);
          const int saved = SaveDC(canvas.dc); SetViewportOrgEx(canvas.dc, child_rect.left, child_rect.top, nullptr);
          const int before_print = SaveDC(canvas.dc);
          SendMessageW(child, WM_PRINT, reinterpret_cast<WPARAM>(canvas.dc), PRF_CLIENT | PRF_NONCLIENT);
          RestoreDC(canvas.dc, before_print);
          // Native EDIT skips glyph painting under a hidden top-level window.
          // Render its actual text/font into its own client area in this fixture.
          wchar_t kind[32]{}; GetClassNameW(child, kind, 32);
          if (_wcsicmp(kind, L"EDIT") == 0) {
            std::wstring text(GetWindowTextLengthW(child) + 1, L'\0');
            GetWindowTextW(child, text.data(), static_cast<int>(text.size())); text.resize(wcslen(text.c_str()));
            if (GetWindowLongPtrW(child, GWL_STYLE) & ES_PASSWORD) text.assign(text.size(), L'•');
            RECT edit{}; GetClientRect(child, &edit);
            const auto font = reinterpret_cast<HFONT>(SendMessageW(child, WM_GETFONT, 0, 0));
            if (font) SelectObject(canvas.dc, font);
            SetBkMode(canvas.dc, TRANSPARENT); SetTextColor(canvas.dc, ui::ToColorRef(ui::Palette(static_cast<ui::ThemeId>(theme)).text_primary));
            DrawTextW(canvas.dc, text.c_str(), -1, &edit, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
          }
          RestoreDC(canvas.dc, saved);
        }
        canvas.Save(directory / (name + L".png"), imaging.Get());
      };
      for (const auto page : ui::kSettingsNavOrder) {
        for (int subpage=0;subpage<ui::SettingsTabCount(page);++subpage) {
          settings.OpenPage(nullptr, page, subpage, false);
          save(L"settings-" + std::to_wstring(theme) + L"-" + std::to_wstring(static_cast<int>(page)) + L"-" + std::to_wstring(subpage));
        }
      }
      // The rail of the host windows at the scales this computer's screen does not
      // have, at the usual size and at the smallest the window can take.
      if (theme < 2) for (const unsigned scale : {96U, 144U, 192U}) for (const bool smallest : {false, true}) {
        const ui::SettingsMetrics sizes;
        RECT outer{0, 0, MulDiv(smallest ? sizes.min_client_width_dip : sizes.client_width_dip, scale, 96),
                   MulDiv(smallest ? sizes.min_client_height_dip : sizes.client_height_dip, scale, 96)};
        AdjustWindowRectExForDpi(&outer, WS_OVERLAPPEDWINDOW, FALSE, 0, scale);
        settings.FixScale(scale);
        SetWindowPos(settings.hwnd(), nullptr, 0, 0, outer.right - outer.left, outer.bottom - outer.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        settings.OpenPage(nullptr, ui::SettingsPage::kCapsule, 0, false);
        save(L"hosts-settings-" + std::to_wstring(theme) + L"-" + std::to_wstring(scale) + (smallest ? L"-smallest" : L""));
      }
    }
    ExportAccount(directory, imaging.Get());
    ExportDevices(directory, imaging.Get());
    return 0;
  } catch (...) { return 1; }
}
}
