#include "session/shortcut_dip.hpp"
#include <iostream>

using fcitx::ShortcutDip;
static int failed = 0;
static void Check(bool value, const char* what) {
    if (!value) { std::cerr << what << "\n"; failed = 1; }
}
int main() {
    using namespace std::chrono_literals;
    const auto start = ShortcutDip::Clock::now();
    ShortcutDip dip;
    Check(!dip.Take("page", start), "nothing was opened");
    dip.Opened("page", start);
    Check(dip.Take("page", start + 60ms), "the dip after the shortcut");
    Check(!dip.Take("page", start + 80ms), "only once");
    dip.Opened("page", start);
    Check(!dip.Take("other", start + 60ms), "another field");
    dip.Opened("page", start);
    Check(!dip.Take("page", start + 301ms), "too late");
    dip.Opened("page", start);
    dip.Typed();
    Check(!dip.Take("page", start + 60ms), "typing had begun");
    dip.Blurred("page", start);
    dip.Opened("", start + 50ms);
    Check(dip.Take("page", start + 70ms), "the shortcut fell into the dip");
    dip.Blurred("page", start);
    dip.Opened("", start + 400ms);
    Check(!dip.Take("page", start + 420ms), "a field left long ago");
    if (!failed) std::cout << "shortcut dip tests passed\n";
    return failed;
}
