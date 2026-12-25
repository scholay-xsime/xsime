#include "music_keys.hpp"
#include <cstring>
#include <linux/input-event-codes.h>

namespace rimes::music {
namespace {
constexpr unsigned kOffset = 8;
constexpr struct { unsigned key; const char* code; } kKeys[] = {
    {KEY_1, "Digit1"}, {KEY_2, "Digit2"}, {KEY_3, "Digit3"}, {KEY_4, "Digit4"}, {KEY_5, "Digit5"},
    {KEY_6, "Digit6"}, {KEY_7, "Digit7"}, {KEY_8, "Digit8"}, {KEY_9, "Digit9"}, {KEY_0, "Digit0"},
    {KEY_Q, "KeyQ"}, {KEY_W, "KeyW"}, {KEY_E, "KeyE"}, {KEY_R, "KeyR"}, {KEY_T, "KeyT"},
    {KEY_Y, "KeyY"}, {KEY_U, "KeyU"}, {KEY_I, "KeyI"}, {KEY_O, "KeyO"}, {KEY_P, "KeyP"},
    {KEY_A, "KeyA"}, {KEY_S, "KeyS"}, {KEY_D, "KeyD"}, {KEY_F, "KeyF"}, {KEY_G, "KeyG"},
    {KEY_H, "KeyH"}, {KEY_J, "KeyJ"}, {KEY_K, "KeyK"}, {KEY_L, "KeyL"}, {KEY_SEMICOLON, "Semicolon"},
    {KEY_Z, "KeyZ"}, {KEY_X, "KeyX"}, {KEY_C, "KeyC"}, {KEY_V, "KeyV"}, {KEY_B, "KeyB"},
    {KEY_N, "KeyN"}, {KEY_M, "KeyM"}, {KEY_COMMA, "Comma"}, {KEY_DOT, "Period"}, {KEY_SLASH, "Slash"},
    {KEY_TAB, "Tab"}, {KEY_SPACE, "Space"}, {KEY_ESC, "Escape"}, {KEY_ENTER, "Enter"}, {KEY_KPENTER, "NumpadEnter"},
};
} // namespace
const char* CodeForHardwareKey(unsigned keycode) {
    for (const auto& entry : kKeys) if (entry.key + kOffset == keycode) return entry.code;
    return nullptr;
}
unsigned HardwareKeyForCode(const char* code) {
    for (const auto& entry : kKeys) if (!std::strcmp(entry.code, code)) return entry.key + kOffset;
    return 0;
}
} // namespace rimes::music
