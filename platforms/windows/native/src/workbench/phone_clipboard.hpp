#pragma once
#include <Windows.h>

#include <atomic>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>

#include "../../../../../Shared/ServiceCore/device_clipboard.hpp"
#include "../peripherals/media.hpp"

namespace rimes::windows::workbench {
// This computer's clipboard for the user's own phones, when one of them asks and only then:
// docs/architecture/clipboard-fetch.md. Off until the user turns it on in 设置 › 账号 › 我的设备.
// Nothing here watches the clipboard, keeps a text or writes one anywhere.
class PhoneClipboard final : public xsime::service::DeviceClipboardSource {
 public:
  struct Parts {
    // Capsule's folder. The switch is kept in its preferences, which stay on this computer, and
    // the clipboard history is read from it.
    std::filesystem::path library;
    // Where one line is written for every request. No file: no log.
    std::filesystem::path log;
    // A stand-in keeps a fixture away from the user's clipboard.
    peripherals::ClipboardSource clipboard;
  };
  explicit PhoneClipboard(Parts parts);

  // What the switch says. Costs nothing.
  bool Allowed() const { return allowed_; }
  // Moves the switch. False when that could not be kept: then it is as before.
  bool Allow(bool on);
  // The sentence about a phone that was given texts, once.
  std::optional<std::string> TakeNotice();

  bool IsAllowed() override { return allowed_; }
  // The clipboard's text, unless whoever copied it marked it as not to be kept
  // (`ExcludeClipboardContentFromMonitorProcessing`, `CanIncludeInClipboardHistory` 0,
  // `CanUploadToCloudClipboard` 0: Capsule's passwords are copied with all three) or it is files;
  // then the texts of Capsule's 剪贴板 while that is on. No value behind the lock screen.
  std::optional<std::vector<xsime::service::DeviceClipboardItem>> Read(std::size_t limit) override;
  void Gave(const std::string& phone_name, std::size_t count) override;
  void Note(const xsime::service::DeviceClipboardEvent& event) override;

  // The log starts anew once it is larger than this.
  static constexpr std::size_t kLargestLog = 64 * 1024;

 private:
  const Parts parts_;
  std::atomic_bool allowed_{false};
  std::mutex mutex_;
  std::optional<std::string> notice_;
};
}  // namespace rimes::windows::workbench
