#include "shift_tap.hpp"

#include <cstdlib>
#include <iostream>

using rimes::windows::tsf::ShiftTap;

namespace {
int failures = 0;
void Expect(bool ok, const char* what) {
  if (ok) return;
  ++failures;
  std::cerr << "FAIL: " << what << '\n';
}
ShiftTap::Event At(std::uint32_t time, bool right = false, bool other = false,
                   std::uint32_t data = 0x002a0001) {
  return {right, data, other, time, time};
}
}  // namespace

int main() {
  constexpr std::uint32_t kRepeat = 0x402a0001;
  {
    ShiftTap tap;
    tap.Down(At(1000));
    Expect(tap.Up(At(1100)), "a short press alone is a tap");
    Expect(!tap.Up(At(1100)), "the delivery after the question is not a second tap");
  }
  {
    ShiftTap tap;
    tap.Down(At(1000)); tap.Down(At(1000));
    Expect(tap.Up(At(1080)), "a host that asks and delivers gives one tap");
    tap.Down(At(1200));
    Expect(tap.Up(At(1260)), "the second tap of a double tap counts as well");
  }
  {
    ShiftTap tap;
    tap.Down(At(1000));
    tap.Down(At(1250, false, false, kRepeat));
    tap.Down(At(1283, false, false, kRepeat));
    Expect(tap.Up(At(1400)), "a short repeat delay does not turn a tap into a long press");
    tap.Down(At(2000));
    tap.Down(At(2300, false, false, kRepeat));
    Expect(!tap.Up(At(2600)), "a long press is not a tap");
    tap.Down(At(3000, false, false, kRepeat));
    Expect(!tap.Up(At(3010)), "Shift that was already down when the field got focus is not a tap");
  }
  {
    ShiftTap tap;
    tap.Down(At(1000)); tap.Cancel();
    Expect(!tap.Up(At(1100)), "a capital letter is not a tap");
    tap.Down(At(1200, false, true));
    Expect(!tap.Up(At(1250)), "Ctrl+Shift is not a tap");
    tap.Down(At(1300));
    Expect(!tap.Up(At(1350, false, true)), "Shift released under another modifier is not a tap");
    tap.Down(At(1400)); tap.Down(At(1420, true, true));
    Expect(!tap.Up(At(1440, true)) && !tap.Up(At(1460)), "both Shift keys together are not a tap");
    tap.Down(At(1500));
    Expect(tap.Up(At(1550)), "the next tap works again");
  }
  {
    ShiftTap tap;
    tap.Down(At(1000));  // Its release went to another window.
    tap.Down(At(9000));
    Expect(tap.Up(At(9050)), "a lost release does not stop the next tap");
    tap.Down(At(9100, true));
    Expect(!tap.Up(At(9150)), "the release belongs to the same Shift");
  }
  {
    ShiftTap tap;
    ShiftTap::Event down{false, 0x002a0001, false, 1000, 50'000};
    ShiftTap::Event up{false, 0xc02a0001, false, 1090, 51'500};
    tap.Down(down);
    Expect(tap.Up(up), "a busy program that handles the release late still sees a tap");
    up.input_time = 2500;
    tap.Down(down);
    Expect(!tap.Up(up), "a long press stays one");
    up.input_time = 0;
    tap.Down(down);
    Expect(!tap.Up(up), "without input times the clock decides");
    up.input_time = 1000;
    tap.Down(down);
    Expect(!tap.Up(up), "no new input since the press leaves the clock");
    down.input_time = 0xffffffc0U; up.input_time = 0x20U;
    tap.Down(down);
    Expect(tap.Up(up), "the input clock may wrap");
    down.input_time = 1000; up.input_time = 900; up.now = 50'080;
    tap.Down(down);
    Expect(tap.Up(up), "an input time that goes backwards leaves the clock");
  }
  if (failures) return EXIT_FAILURE;
  std::cout << "Shift tap tests passed\n";
  return EXIT_SUCCESS;
}
