#pragma once

#include <cstdint>

namespace rimes::windows::tsf {

// Recognises a tap of Shift alone from the keys a host shows the text service.
//
// Windows asks a text service about each key first (OnTestKey…) and delivers
// it only when the service claims it. Claiming Shift is not harmless: a window
// served through the IMM32 bridge (Win32 edit controls, Java, many games) then
// receives VK_PROCESSKEY instead of Shift, so a double Shift in IntelliJ IDEA
// and Shift+drag modifiers disappear. Shift is therefore never claimed, and a
// tap is read from the questions alone. A host may ask twice for one event,
// ask and deliver, or only deliver; each of these gives one tap.
class ShiftTap {
 public:
  static constexpr std::uint32_t kLimitMillis = 500;

  struct Event {
    bool right = false;
    std::uint32_t key_data = 0;  // LPARAM of the key message.
    bool other_keys = false;     // Control, Alt, Windows or the other Shift is down.
    std::uint32_t message_time = 0;  // When the key was pressed, if the host tells.
    std::uint64_t now = 0;
  };

  void Down(const Event& event) noexcept {
    // Auto-repeat says nothing new: the time limit decides about long presses,
    // whatever repeat delay the keyboard is set to.
    if ((event.key_data & (1U << 30U)) != 0) return;
    armed_ = !event.other_keys;
    right_ = event.right;
    message_time_ = event.message_time;
    now_ = event.now;
  }
  // True exactly once, for the release that completes a tap.
  bool Up(const Event& event) noexcept {
    const bool tap = armed_ && event.right == right_ && !event.other_keys &&
                     Elapsed(event) < kLimitMillis;
    armed_ = false;
    return tap;
  }
  // Another key was used while Shift was down, or the input field changed.
  void Cancel() noexcept { armed_ = false; }

 private:
  // A busy program may handle both events late but close together, or the second
  // one late. The time of the message is when the key was really used.
  std::uint64_t Elapsed(const Event& event) const noexcept {
    const std::uint32_t used = event.message_time - message_time_;
    return used != 0 ? used : event.now - now_;
  }

  bool armed_ = false;
  bool right_ = false;
  std::uint32_t message_time_ = 0;
  std::uint64_t now_ = 0;
};

}  // namespace rimes::windows::tsf
