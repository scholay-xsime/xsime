#pragma once
#include <chrono>
#include <string>
#include <utility>

namespace fcitx {
// Firefox lets go of the focus for some 20 ms whenever Alt is pressed. If that
// falls on the shortcut which opens a window, the field that comes straight
// back is the one the person is typing in, not another one.
class ShortcutDip {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::chrono::milliseconds kSpan{300};

    void Blurred(std::string token, Clock::time_point now = Clock::now()) {
        blurred_ = std::move(token);
        blurred_at_ = now;
    }
    // An empty token: the shortcut came while no field had the focus.
    void Opened(const std::string& token, Clock::time_point now = Clock::now()) {
        opened_ = !token.empty() ? token : now - blurred_at_ <= kSpan ? blurred_ : std::string();
        opened_at_ = now;
    }
    // Whoever has begun to type can also have changed the field.
    void Typed() { opened_.clear(); }
    // True once, for the field that opened the window and is back at once.
    bool Take(const std::string& token, Clock::time_point now = Clock::now()) {
        const bool same = !opened_.empty() && opened_ == token && now - opened_at_ <= kSpan;
        opened_.clear();
        return same;
    }

private:
    std::string opened_, blurred_;
    Clock::time_point opened_at_{}, blurred_at_{};
};
} // namespace fcitx
