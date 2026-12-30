#include "device_inbox.hpp"

#include "../../../../../Shared/ServiceCore/crypto.hpp"
#include "../peripherals/store.hpp"

namespace rimes::windows::workbench {
namespace {
namespace service = xsime::service;
using Answer = service::DeviceInboxAnswer;
constexpr char kSource[] = "device:";
constexpr std::size_t kLargest = 256 * 1024;  // what one record of the library holds
constexpr auto kTryAgain = std::chrono::minutes(1);

// The first line, for a text that has no title of its own.
std::string TitleOf(const std::string& text) {
  const auto first = text.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) return "收到的文字";
  std::size_t end = first;
  for (int count = 0; end < text.size() && text[end] != '\r' && text[end] != '\n'; ++end)
    // A new character begins at every byte that does not continue one.
    if ((static_cast<unsigned char>(text[end]) & 0xC0) != 0x80 && ++count > 44) break;
  return text.substr(first, end - first);
}
}  // namespace

DeviceInbox::DeviceInbox(std::filesystem::path root, Clock clock) : root_(std::move(root)), clock_(std::move(clock)) {}

std::string DeviceInbox::RecordId(const std::string& message) {
  const auto hash = service::TheCrypto().Sha256(std::string("xsime-device-text\0", 18) + message);
  std::string id;
  for (std::size_t i = 0; i < 16; ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10) id += '-';
    const auto byte = static_cast<unsigned char>(hash[i]);
    id += "0123456789abcdef"[byte >> 4];
    id += "0123456789abcdef"[byte & 15];
  }
  return id;
}

Answer DeviceInbox::Receive(const service::ReceivedDeviceText& text) {
  if (text.text.size() > kLargest) return Answer::TooLarge;
  try {
    peripherals::Store store(root_);
    if (!store.Enabled(peripherals::Module::Inbox)) {
      left_ = Left::kSwitchedOff;
      return Answer::Later;
    }
    const auto id = RecordId(text.id);
    // It comes again where the program ended before the service heard that it had arrived.
    if (std::filesystem::exists(store.Root() / L"records" / (Wide(id) + L".json"))) return Answer::Accepted;
    const auto name = text.device_name.empty() ? std::string("我的设备") : text.device_name;
    store.Save({{"module", "inbox"}, {"id", id}, {"title", text.title.empty() ? TitleOf(text.text) : text.title},
                {"body", text.text}, {"format", "plain"}, {"kind", "text"}, {"source", kSource + text.device.text()},
                {"source_name", name}, {"unread", true}, {"review", "pending"}});
    std::lock_guard lock(mutex_);
    arrival_ = name;
    return Answer::Accepted;
  } catch (...) {
    {
      std::lock_guard lock(mutex_);
      left_at_ = clock_();
    }
    left_ = Left::kFailed;
    return Answer::Later;
  }
}

std::optional<std::string> DeviceInbox::TakeArrival() {
  std::lock_guard lock(mutex_);
  return std::exchange(arrival_, std::nullopt);
}

bool DeviceInbox::HasRoomAgain() {
  const auto left = left_.load();
  if (left == Left::kNothing) return false;
  try {
    if (!peripherals::Store(root_).Enabled(peripherals::Module::Inbox)) return false;
  } catch (...) { return false; }
  if (left == Left::kFailed) {
    std::lock_guard lock(mutex_);
    if (clock_() - left_at_ < kTryAgain) return false;
  }
  left_ = Left::kNothing;
  return true;
}

std::string RecordDevice(const std::string& source) {
  const std::string prefix(kSource);
  return source.starts_with(prefix) ? source.substr(prefix.size()) : std::string();
}
}  // namespace rimes::windows::workbench
