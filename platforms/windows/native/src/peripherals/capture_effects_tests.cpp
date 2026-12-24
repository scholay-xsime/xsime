#include "capture_effects.hpp"

#include <cstdlib>
#include <iostream>

using namespace rimes::windows::peripherals::effects;
struct Image { int width = 0, height = 0; std::vector<std::uint32_t> pixels; };
static void Check(bool ok, const char* message) {
  if (!ok) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
static Image Plain(int width, int height, std::uint32_t color) {
  return {width, height, std::vector<std::uint32_t>(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), color)};
}
int main() {
  // Black text strokes on white: nothing sharp may survive.
  auto text = Plain(120, 60, 0xffffffffU);
  for (int y = 10; y < 50; ++y) for (int x = 20; x < 100; x += 4) At(text, x, y) = 0xff000000U;
  auto blocks = text;
  Pixelate(blocks, {100, 50, 20, 10}, 12);
  for (int y = 10; y < 50; ++y) for (int x = 20; x < 100; ++x)
    Check(At(blocks, x, y) == At(blocks, 20 + (x - 20) / 12 * 12, 10 + (y - 10) / 12 * 12), "each block has one colour");
  Check(blocks.pixels[0] == 0xffffffffU && At(blocks, 100, 30) == 0xffffffffU, "outside stays as it was");
  auto soft = text;
  Blur(soft, {20, 10, 100, 50}, 12);
  for (int x = 21; x < 99; ++x)
    Check(std::abs(static_cast<int>(At(soft, x, 30) & 255U) - static_cast<int>(At(soft, x + 1, 30) & 255U)) <= 6, "blur leaves no strokes");
  Check(At(soft, 19, 30) == 0xffffffffU, "blur stays inside");
  Blur(soft, {0, 0, 0, 0}, 12);
  Blur(soft, {-50, -50, 900, 900}, 40);
  auto marked = Plain(4, 1, 0xff000000U);
  marked.pixels[1] = 0xffffffffU;
  Highlight(marked, {0, 0, 2, 1}, 0xffffff00U);
  Check(marked.pixels[0] == 0xff000000U && (marked.pixels[1] & 255U) == 165U && (marked.pixels[1] >> 16 & 255U) == 255U, "marker keeps dark text");
  auto left = Plain(3, 2, 0xff111111U);
  left.pixels = {1, 2, 3, 4, 5, 6};
  const auto joined = Stack(left, Plain(2, 1, 9));
  Check(joined.width == 3 && joined.height == 3 && joined.pixels == std::vector<std::uint32_t>{1, 2, 3, 4, 5, 6, 9, 9, 0xffffffffU}, "joined below");
  const auto turned = RotateRight(left);
  Check(turned.width == 2 && turned.height == 3 && turned.pixels == std::vector<std::uint32_t>{4, 1, 5, 2, 6, 3}, "quarter turn to the right");
  auto four = RotateRight(RotateRight(RotateRight(turned)));
  Check(four.pixels == left.pixels, "four quarter turns");
  Mirror(left);
  Check(left.pixels == std::vector<std::uint32_t>{3, 2, 1, 6, 5, 4}, "mirrored");
  const auto nv12 = [](std::uint32_t color, int width = 1280) {
    const auto image = Plain(width, 2, color);
    std::vector<std::uint8_t> out(static_cast<std::size_t>(width) * 3);
    ToNv12(image.pixels.data(), width, 2, out.data());
    const auto chroma = static_cast<std::size_t>(width) * 2;
    return std::vector<std::uint8_t>{out[0], out[1], out[2], out[3], out[chroma], out[chroma + 1]};
  };
  const auto close_to = [](int a, int b) { return std::abs(a - b) <= 2; };
  const auto white = nv12(0xffffffffU), black = nv12(0xff000000U), red = nv12(0xffff0000U), blue = nv12(0xff0000ffU);
  Check(close_to(white[0], 235) && close_to(white[4], 128) && close_to(white[5], 128), "white");
  Check(close_to(black[0], 16) && close_to(black[4], 128) && close_to(black[5], 128), "black");
  Check(close_to(red[0], 63) && close_to(red[4], 102) && close_to(red[5], 240), "red");
  Check(close_to(blue[0], 32) && close_to(blue[4], 240) && close_to(blue[5], 118), "blue");
  const auto small_red = nv12(0xffff0000U, 2), small_blue = nv12(0xff0000ffU, 2);
  Check(close_to(small_red[0], 82) && close_to(small_red[4], 90) && close_to(small_red[5], 240), "red below high definition");
  Check(close_to(small_blue[0], 41) && close_to(small_blue[4], 240) && close_to(small_blue[5], 110), "blue below high definition");
  Check(JoinWords({"你", "好", "，", "XSIME", "输", "入", "法"}) == "你好，XSIME输入法", "Chinese has no spaces");
  Check(JoinWords({"Hello", "world", "2026", "年"}) == "Hello world 2026年" && JoinWords({"it’s", "…", "“ok”"}) == "it’s … “ok”", "Latin keeps them");
  Check(JoinWords({}).empty() && JoinWords({"", "a"}) == "a", "empty words");
  std::cout << "PASS: blur, pixelate, marker, join, turn, video pixels and recognised lines\n";
}
