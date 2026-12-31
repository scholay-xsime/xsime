#include "phone_clipboard.hpp"

#include <cstdio>
#include <fstream>
#include <utility>

#include "../../../../../Shared/ServiceCore/device_link_text.hpp"
#include "../peripherals/store.hpp"

namespace rimes::windows::workbench {
namespace {
namespace service = xsime::service;
// More than fit into one answer: some are left out for being blank, long or there twice.
constexpr std::size_t kSpare = 20;

// Seconds since 1970 from the library's clock, which counts as the file system does.
std::uint64_t Seconds(std::uint64_t ticks) {
  constexpr std::uint64_t kFrom1601 = 116444736000000000ULL;
  return ticks > kFrom1601 ? (ticks - kFrom1601) / 10'000'000ULL : 0;
}
}  // namespace

PhoneClipboard::PhoneClipboard(Parts parts) : parts_(std::move(parts)) {
  // What cannot be read is off.
  try { allowed_ = peripherals::Store(parts_.library).PhonesFetchClipboard(); } catch (...) {}
}

bool PhoneClipboard::Allow(bool on) {
  try {
    peripherals::Store(parts_.library).SetPhonesFetchClipboard(on);
    allowed_ = on;
    return true;
  } catch (...) {
    return false;
  }
}

std::optional<std::string> PhoneClipboard::TakeNotice() {
  std::lock_guard lock(mutex_);
  return std::exchange(notice_, std::nullopt);
}

std::optional<std::vector<service::DeviceClipboardItem>> PhoneClipboard::Read(std::size_t limit) {
  // Behind the lock screen, on the secure desktop and in a session nobody sits at: nothing.
  if (!parts_.clipboard.interactive || !parts_.clipboard.read || !parts_.clipboard.interactive()) return std::nullopt;
  // Another program may hold the clipboard for a moment.
  peripherals::ClipboardContent now;
  for (int attempt = 0; attempt < 5 && !now.opened; ++attempt) {
    if (attempt) Sleep(40);
    now = parts_.clipboard.read(nullptr);
  }
  if (!now.opened) return std::nullopt;
  std::vector<service::DeviceClipboardItem> texts;
  // The reader gives nothing of what is marked as not to be kept. Files are no text, whatever
  // names the system puts beside them.
  if (now.files.empty() && !now.text.empty()) texts.push_back({now.text, 0});
  try {
    const peripherals::Store store(parts_.library);
    // Empty while 剪贴板 is switched off in Capsule. Passwords are another module, sealed, and
    // never looked at here.
    for (const auto& record : store.List(peripherals::Module::Temporary, "", "text")) {
      if (texts.size() >= limit + kSpare) break;
      if (record.contains("asset") || peripherals::ClipboardHasFiles(record)) continue;
      auto text = record.value("body", "");
      if (text.empty()) continue;
      const auto at = Seconds(record.value("promoted", record.value("updated", 0ULL)));
      // What is on the clipboard now is, as a rule, the newest of the history: then it has a time.
      if (!texts.empty() && texts.front().copied_at == 0 && texts.front().text == text) { texts.front().copied_at = at; continue; }
      texts.push_back({std::move(text), at});
    }
  } catch (...) {
    // A library that cannot be read has no history. The clipboard itself was read.
  }
  return texts;
}

void PhoneClipboard::Gave(const std::string& phone_name, std::size_t) {
  std::lock_guard lock(mutex_);
  notice_ = service::device_link_text::ClipboardTaken(phone_name, true);
}

void PhoneClipboard::Note(const service::DeviceClipboardEvent& event) {
  if (parts_.log.empty()) return;
  try {
    std::error_code ignored;
    std::filesystem::create_directories(parts_.log.parent_path(), ignored);
    const bool is_full = std::filesystem::file_size(parts_.log, ignored) > kLargestLog && !ignored;
    SYSTEMTIME time{};
    GetSystemTime(&time);
    char when[32]{};
    snprintf(when, sizeof(when), "%04u-%02u-%02uT%02u:%02u:%02uZ ", time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond);
    // The kind, the number, how many or why not. Never a text, a length or a program.
    std::ofstream(parts_.log, is_full ? std::ios::trunc : std::ios::app) << when << event.Line() << '\n';
  } catch (...) {}
}
}  // namespace rimes::windows::workbench
