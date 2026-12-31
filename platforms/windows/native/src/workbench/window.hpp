#pragma once
#include <functional>
#include <memory>
#include <mutex>

#include "runtime.hpp"
namespace rimes::windows::workbench {
class AccountService;
class DeviceInbox;
class PhoneClipboard;
class SyncedSettings;
// Broker-owned dispatcher. IPC workers only post commands; all settings UI
// work remains on the window thread. Detaching retires the destination before
// its HWND can be reused.
class UiCommands {
 public:
  void Attach(HWND window);
  bool RequestSettings();
  bool RequestExit();
 private:
  std::mutex mutex_;
  HWND window_ = nullptr;
  bool pending_settings_ = false;
  bool retired_ = false;
};
// What receives texts and settings from the user's other devices. The window tells the user about
// texts, and the account about changed settings.
struct DeviceParts {
  std::shared_ptr<DeviceInbox> inbox;
  std::shared_ptr<SyncedSettings> settings;
  std::shared_ptr<PhoneClipboard> clipboard;
};
void RunWindow(Runtime& runtime, const std::function<void()>& stop,
               const std::function<void()>& deploy,
               UiCommands* commands = nullptr, bool open_settings = false,
               AccountService* account = nullptr, DeviceParts devices = {});
}
