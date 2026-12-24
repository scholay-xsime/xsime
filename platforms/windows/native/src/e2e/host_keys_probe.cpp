// Real TSF hosts, real keyboard messages. The in-process fakes in this folder
// prove the text service's own logic; this program proves what Windows hands to
// an application that only knows IMM32 (Win32 edit controls, Java, games).
//
// It registers nothing. Test-RimesHostKeys.ps1 registers the isolated test text
// service first, starts the isolated Broker and runs this program per host.
#include <Windows.h>
#include <imm.h>
#include <msctf.h>

#include <cstdio>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

#include "tsf/Guids.h"

namespace {

struct Event { std::string name; WPARAM key; LPARAM data; };
std::vector<Event> g_events;
std::wstring g_custom_text;
bool g_record = false;

std::string KeyName(WPARAM key) {
  switch (key) {
    case VK_SHIFT: return "SHIFT";
    case VK_LSHIFT: return "LSHIFT";
    case VK_RSHIFT: return "RSHIFT";
    case VK_PROCESSKEY: return "PROCESSKEY";
    default:
      if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9'))
        return std::string(1, static_cast<char>(key));
      return "VK" + std::to_string(key);
  }
}

void Record(UINT message, WPARAM key, LPARAM data) {
  if (!g_record) return;
  switch (message) {
    case WM_KEYDOWN: g_events.push_back({"down", key, data}); break;
    case WM_KEYUP: g_events.push_back({"up", key, data}); break;
    case WM_SYSKEYDOWN: g_events.push_back({"sysdown", key, data}); break;
    case WM_SYSKEYUP: g_events.push_back({"sysup", key, data}); break;
    default: break;
  }
}

// A window that owns its text and handles only the classic messages, like a
// Java or game window. It never touches TSF itself.
LRESULT CALLBACK ClassicProcedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_CHAR && wparam >= 0x20) {
    g_custom_text.push_back(static_cast<wchar_t>(wparam));
    return 0;
  }
  return DefWindowProcW(window, message, wparam, lparam);
}

void Pump(DWORD millis) {
  const auto end = GetTickCount64() + millis;
  for (;;) {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      Record(message.message, message.wParam, message.lParam);
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
    const auto now = GetTickCount64();
    if (now >= end) return;
    MsgWaitForMultipleObjects(0, nullptr, FALSE, static_cast<DWORD>(end - now), QS_ALLINPUT);
  }
}

void Send(WORD key, bool down) {
  INPUT input{};
  input.type = INPUT_KEYBOARD;
  input.ki.wVk = key;
  input.ki.wScan = static_cast<WORD>(MapVirtualKeyW(key, MAPVK_VK_TO_VSC));
  input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
  if (SendInput(1, &input, sizeof input) != 1)
    std::cerr << "SendInput failed: " << GetLastError() << '\n';
}
void Tap(WORD key, DWORD hold = 40, DWORD after = 60) {
  Send(key, true); Pump(hold); Send(key, false); Pump(after);
}

HRESULT ActivateTestProfile() {
  ITfInputProcessorProfiles* profiles = nullptr;
  auto result = CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
      IID_ITfInputProcessorProfiles, reinterpret_cast<void**>(&profiles));
  if (FAILED(result)) return result;
  ITfInputProcessorProfileMgr* manager = nullptr;
  result = profiles->QueryInterface(IID_ITfInputProcessorProfileMgr, reinterpret_cast<void**>(&manager));
  profiles->Release();
  if (FAILED(result)) return result;
  result = manager->ActivateProfile(TF_PROFILETYPE_INPUTPROCESSOR, rimes::windows::tsf::kLanguageId,
      rimes::windows::tsf::kTextServiceClsid, rimes::windows::tsf::kLanguageProfileGuid, nullptr,
      TF_IPPMF_FORSESSION | TF_IPPMF_ENABLEPROFILE | TF_IPPMF_DONTCARECURRENTINPUTLANGUAGE);
  TF_INPUTPROCESSORPROFILE active{};
  if (SUCCEEDED(manager->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD, &active)))
    std::cout << "active profile is the test service: "
              << (IsEqualGUID(active.clsid, rimes::windows::tsf::kTextServiceClsid) != 0) << '\n';
  manager->Release();
  return result;
}

std::string Utf8(const std::wstring& text) {
  if (text.empty()) return {};
  const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<std::size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
  return out;
}

std::string Describe(const std::vector<Event>& events) {
  std::string out;
  for (const auto& event : events) out += (out.empty() ? "" : " ") + event.name + ":" + KeyName(event.key);
  return out;
}

bool TakeForeground(HWND window) {
  for (int attempt = 0; attempt < 20; ++attempt) {
    ShowWindow(window, SW_SHOWNORMAL);
    const DWORD other = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
    const DWORD own = GetCurrentThreadId();
    if (other && other != own) AttachThreadInput(own, other, TRUE);
    BringWindowToTop(window);
    SetForegroundWindow(window);
    if (other && other != own) AttachThreadInput(own, other, FALSE);
    Pump(100);
    if (GetForegroundWindow() == window) return true;
  }
  return false;
}

}  // namespace

int main(int argc, char** argv) {
  const std::string host = argc > 1 ? argv[1] : "edit";
  const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  if (FAILED(com)) return 2;

  // --external <title>: another program owns the window (Java); it writes its
  // own event list. This process only selects the input method and types.
  if (host == "external") {
    std::wstring title(argv[2], argv[2] + strlen(argv[2]));
    HWND window = nullptr;
    for (int i = 0; i < 200 && !window; ++i) { window = FindWindowW(nullptr, title.c_str()); Pump(100); }
    if (!window) { std::cerr << "host window did not appear\n"; return 3; }
    std::cout << "foreground=" << TakeForeground(window) << '\n';
    const auto activated = ActivateTestProfile();
    std::cout << "activate=0x" << std::hex << activated << std::dec << '\n';
    Pump(2500);
  } else {
    HWND window = nullptr, edit = nullptr;
    const auto instance = GetModuleHandleW(nullptr);
    if (host == "rich") LoadLibraryW(L"Msftedit.dll");
    WNDCLASSW type{};
    type.hInstance = instance;
    type.lpfnWndProc = host == "classic" ? ClassicProcedure : DefWindowProcW;
    type.lpszClassName = L"RimesHostKeysProbe";
    type.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    RegisterClassW(&type);
    window = CreateWindowExW(WS_EX_TOPMOST, type.lpszClassName, L"RIMES host keys", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        80, 80, 520, 260, nullptr, nullptr, instance, nullptr);
    if (host != "classic")
      edit = CreateWindowExW(0, host == "rich" ? L"RICHEDIT50W" : L"EDIT", L"",
          WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL, 0, 0, 500, 220, window, nullptr, instance, nullptr);
    std::cout << "foreground=" << TakeForeground(window) << '\n';
    SetFocus(edit ? edit : window);
    const auto activated = ActivateTestProfile();
    std::cout << "activate=0x" << std::hex << activated << std::dec << '\n';
    Pump(2500);

    const auto text = [&] {
      if (!edit) return g_custom_text;
      wchar_t value[256]{};
      GetWindowTextW(edit, value, 256);
      return std::wstring(value);
    };
    const auto clear = [&] { g_custom_text.clear(); if (edit) SetWindowTextW(edit, L""); g_events.clear(); };
    const auto step = [&](const char* name, const std::function<void()>& action) {
      clear(); g_record = true; action(); Pump(150); g_record = false;
      std::cout << name << " | keys: " << Describe(g_events) << " | text: " << Utf8(text()) << std::endl;
    };
    const auto word = [] { Tap('N'); Tap('I'); Tap(VK_SPACE); };
    step("chinese-word", word);
    step("double-left-shift", [] { Tap(VK_LSHIFT); Tap(VK_LSHIFT); });
    step("after-double", word);
    step("double-right-shift", [] { Tap(VK_RSHIFT); Tap(VK_RSHIFT); });
    step("single-left-shift", [] { Tap(VK_LSHIFT); });
    step("after-single", word);
    step("back-to-chinese", [] { Tap(VK_LSHIFT); });
    step("after-back", word);
    // Nothing happens in the window before the tap: no cursor, no mouse.
    step("tap-after-pause", [] { Pump(1200); Tap(VK_LSHIFT); });
    step("after-pause", word);
    step("back-after-pause", [] { Pump(1200); Tap(VK_LSHIFT); });
    step("shift-letter", [] { Send(VK_LSHIFT, true); Pump(30); Tap('A'); Send(VK_LSHIFT, false); Pump(60); });
    step("after-shift-letter", word);
    step("long-shift", [] { Tap(VK_LSHIFT, 700); });
    step("after-long-shift", word);
    // A letter typed at once after the tap must already see the new mode.
    step("tap-then-letter-at-once", [] {
      Send(VK_LSHIFT, true); Send(VK_LSHIFT, false); Send('N', true); Send('N', false);
      Send('I', true); Send('I', false); Send(VK_SPACE, true); Send(VK_SPACE, false); Pump(400); });
    step("tap-while-composing", [] { Tap(VK_LSHIFT); Tap('N'); Tap('I'); Tap(VK_LSHIFT); });
    DestroyWindow(window);
    CoUninitialize();
    return 0;
  }
  const auto word = [] { Tap('N'); Tap('I'); Tap(VK_SPACE); };
  const auto mark = [](WORD key) { Tap(key); Pump(200); };  // F-keys separate the steps in Java's list.
  word(); Pump(1200); mark(VK_F6);
  Tap(VK_LSHIFT); Tap(VK_LSHIFT); mark(VK_F7);
  word(); mark(VK_F8);
  Tap(VK_LSHIFT); mark(VK_F9);
  word(); mark(VK_F11);
  Pump(1200); Tap(VK_LSHIFT); word(); mark(VK_F12);
  CoUninitialize();
  return 0;
}
