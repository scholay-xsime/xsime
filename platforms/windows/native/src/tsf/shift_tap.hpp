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
    // When the keyboard or mouse was last used, as GetTickCount; 0 if unknown.
    std::uint32_t input_time = 0;
    std::uint64_t now = 0;
  };

  void Down(const Event& event) noexcept {
    // Auto-repeat says nothing new: the time limit decides about long presses,
    // whatever repeat delay the keyboard is set to.
    if ((event.key_data & (1U << 30U)) != 0) return;
    armed_ = !event.other_keys;
    right_ = event.right;
    input_time_ = event.input_time;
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
  // A busy program may handle the release late. The time of the last input is
  // then still when the key was really released. GetMessageTime is no help: a
  // host that asks before it has taken the message shows the previous one's
  // time, so a tap after a pause looks long and a long press looks short.
  std::uint64_t Elapsed(const Event& event) const noexcept {
    const auto by_clock = event.now - now_;
    if (event.input_time == 0 || input_time_ == 0) return by_clock;
    const std::uint32_t used = event.input_time - input_time_;
    // Nothing new since the press: the release was waiting already, or it did
    // not come from a keyboard. Only the clock can tell then.
    return used != 0 && used < by_clock ? used : by_clock;
  }

  bool armed_ = false;
  bool right_ = false;
  std::uint32_t input_time_ = 0;
  std::uint64_t now_ = 0;
};

}  // namespace rimes::windows::tsf
