#pragma once
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>

#include "../../../../../Shared/ServiceCore/device_link.hpp"

namespace rimes::windows::workbench {
// Texts from the user's other devices, kept in Mailbox › 收件 until the user looks at them. They
// are never put into the Buffer or typed from here.
class DeviceInbox final : public xsime::service::DeviceTextInbox {
 public:
  using Clock = std::function<std::chrono::steady_clock::time_point()>;
  explicit DeviceInbox(std::filesystem::path root, Clock clock = std::chrono::steady_clock::now);
  xsime::service::DeviceInboxAnswer Receive(const xsime::service::ReceivedDeviceText& text) override;
  // The name of the device whose text came last, once for all that came since the last call.
  std::optional<std::string> TakeArrival();
  // True once when a text was turned away and there may be room again: 收件 has been switched
  // back on, or a while has passed since writing failed.
  bool HasRoomAgain();

  // The same message always becomes the same record.
  static std::string RecordId(const std::string& message);

 private:
  enum class Left { kNothing, kSwitchedOff, kFailed };
  const std::filesystem::path root_;
  const Clock clock_;
  std::mutex mutex_;
  std::optional<std::string> arrival_;
  std::chrono::steady_clock::time_point left_at_{};
  std::atomic<Left> left_{Left::kNothing};
};
// What a record of the inbox says about where it came from. Empty for one that is not from a device.
std::string RecordDevice(const std::string& source);
}  // namespace rimes::windows::workbench
