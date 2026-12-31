#pragma once

namespace rimes::music {
// The place of a key as W3C KeyboardEvent.code, from the hardware keycode GDK
// reports. On X11 and Wayland that is the kernel's code plus 8, whatever layout
// or input method is chosen. Null for keys the instrument does not use.
const char* CodeForHardwareKey(unsigned keycode);
unsigned HardwareKeyForCode(const char* code); // 0 when unknown
} // namespace rimes::music
