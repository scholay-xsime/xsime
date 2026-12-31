#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Pixel work of the capture editor, free of Windows so that it can be tested
// anywhere. Image is anything with width, height and top-down 0xffRRGGBB pixels.
namespace rimes::windows::peripherals::effects {
struct Area { int left = 0, top = 0, right = 0, bottom = 0; };
template <class Image>
Area Clip(const Image& image, Area area) {
  if (area.left > area.right) std::swap(area.left, area.right);
  if (area.top > area.bottom) std::swap(area.top, area.bottom);
  return {std::clamp(area.left, 0, image.width), std::clamp(area.top, 0, image.height),
          std::clamp(area.right, 0, image.width), std::clamp(area.bottom, 0, image.height)};
}
template <class Image>
std::uint32_t& At(Image& image, int x, int y) {
  return image.pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x)];
}
// One colour per block. Every pixel of a block is replaced, so the covered
// text cannot be read back from the exported picture.
template <class Image>
void Pixelate(Image& image, Area area, int block) {
  area = Clip(image, area);
  block = (std::max)(2, block);
  for (int y = area.top; y < area.bottom; y += block)
    for (int x = area.left; x < area.right; x += block) {
      const int right = (std::min)(x + block, area.right), bottom = (std::min)(y + block, area.bottom);
      std::uint64_t r = 0, g = 0, b = 0, count = 0;
      for (int j = y; j < bottom; ++j)
        for (int i = x; i < right; ++i, ++count) {
          const auto pixel = At(image, i, j);
          r += pixel >> 16 & 255U; g += pixel >> 8 & 255U; b += pixel & 255U;
        }
      const auto color = 0xff000000U | static_cast<std::uint32_t>(r / count) << 16 |
          static_cast<std::uint32_t>(g / count) << 8 | static_cast<std::uint32_t>(b / count);
      for (int j = y; j < bottom; ++j) for (int i = x; i < right; ++i) At(image, i, j) = color;
    }
}
// Three box passes in each direction are close to a Gaussian of this radius.
template <class Image>
void Blur(Image& image, Area area, int radius) {
  area = Clip(image, area);
  const int width = area.right - area.left, height = area.bottom - area.top;
  if (width < 1 || height < 1 || radius < 1) return;
  const auto pass = [&](int lines, int length, auto pixel) {
    std::vector<std::uint32_t> line(static_cast<std::size_t>(length));
    const auto count = static_cast<std::uint32_t>(2 * radius + 1);
    for (int n = 0; n < lines; ++n) {
      for (int i = 0; i < length; ++i) line[static_cast<std::size_t>(i)] = pixel(n, i);
      const auto source = [&](int i) { return line[static_cast<std::size_t>(std::clamp(i, 0, length - 1))]; };
      std::uint32_t r = 0, g = 0, b = 0;
      const auto add = [&](std::uint32_t value) { r += value >> 16 & 255U; g += value >> 8 & 255U; b += value & 255U; };
      const auto drop = [&](std::uint32_t value) { r -= value >> 16 & 255U; g -= value >> 8 & 255U; b -= value & 255U; };
      for (int i = -radius; i <= radius; ++i) add(source(i));
      for (int i = 0; i < length; ++i) {
        pixel(n, i) = 0xff000000U | (r / count) << 16 | (g / count) << 8 | b / count;
        add(source(i + radius + 1));
        drop(source(i - radius));
      }
    }
  };
  for (int round = 0; round < 3; ++round) {
    pass(height, width, [&](int y, int x) -> std::uint32_t& { return At(image, area.left + x, area.top + y); });
    pass(width, height, [&](int x, int y) -> std::uint32_t& { return At(image, area.left + x, area.top + y); });
  }
}
// A marker pen: the colour multiplies what is below, dark text stays readable.
template <class Image>
void Highlight(Image& image, Area area, std::uint32_t color) {
  area = Clip(image, area);
  for (int y = area.top; y < area.bottom; ++y)
    for (int x = area.left; x < area.right; ++x) {
      auto& pixel = At(image, x, y);
      std::uint32_t out = 0xff000000U;
      for (const unsigned shift : {0U, 8U, 16U}) {
        const auto below = pixel >> shift & 255U, over = color >> shift & 255U;
        out |= (below * 65U + below * over / 255U * 35U) / 100U << shift;
      }
      pixel = out;
    }
}
// Pictures below one another, left aligned, as when joining on the Mac.
template <class Image>
Image Stack(const Image& top, const Image& below) {
  Image out;
  out.width = (std::max)(top.width, below.width);
  out.height = top.height + below.height;
  out.pixels.assign(static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height), 0xffffffffU);
  int offset = 0;
  for (const auto* part : {&top, &below}) {
    for (int y = 0; y < part->height; ++y)
      std::copy_n(part->pixels.begin() + static_cast<std::ptrdiff_t>(y) * part->width, part->width,
          out.pixels.begin() + static_cast<std::ptrdiff_t>(y + offset) * out.width);
    offset += part->height;
  }
  return out;
}
template <class Image>
Image RotateRight(const Image& in) {
  Image out;
  out.width = in.height;
  out.height = in.width;
  out.pixels.resize(in.pixels.size());
  for (int y = 0; y < in.height; ++y)
    for (int x = 0; x < in.width; ++x)
      At(out, in.height - 1 - y, x) = in.pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(in.width) + static_cast<std::size_t>(x)];
  return out;
}
template <class Image>
void Mirror(Image& image) {
  for (int y = 0; y < image.height; ++y) {
    const auto row = image.pixels.begin() + static_cast<std::ptrdiff_t>(y) * image.width;
    std::reverse(row, row + image.width);
  }
}
// Players that ignore the colour mark of a file go by its size.
inline bool HighDefinition(long width, long height) { return width >= 1280 || height > 576; }
// Studio range, the layout every H.264 encoder takes: BT.709 for high
// definition, BT.601 below. Both sizes even.
inline void ToNv12(const std::uint32_t* pixels, int width, int height, std::uint8_t* out) {
  const bool hd = HighDefinition(width, height);
  auto* chroma = out + static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
  for (int y = 0; y < height; ++y) {
    const auto* row = pixels + static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
    for (int x = 0; x < width; ++x) {
      const int r = row[x] >> 16 & 255U, g = row[x] >> 8 & 255U, b = row[x] & 255U;
      *out++ = static_cast<std::uint8_t>((hd ? 47 * r + 157 * g + 16 * b + 128 : 66 * r + 129 * g + 25 * b + 128) / 256 + 16);
    }
    if (y & 1) continue;
    const auto* next = row + width;
    for (int x = 0; x < width; x += 2) {
      int r = 0, g = 0, b = 0;
      for (const auto pixel : {row[x], row[x + 1], next[x], next[x + 1]}) {
        r += static_cast<int>(pixel >> 16 & 255U); g += static_cast<int>(pixel >> 8 & 255U); b += static_cast<int>(pixel & 255U);
      }
      *chroma++ = static_cast<std::uint8_t>(((hd ? -26 * r - 86 * g : -38 * r - 74 * g) + 112 * b + 512 + 131072) / 1024);
      *chroma++ = static_cast<std::uint8_t>((112 * r - (hd ? 102 * g + 10 * b : 94 * g + 18 * b) + 512 + 131072) / 1024);
    }
  }
}
// The recogniser returns one word per Chinese character. Spaces belong only
// between words that are written with spaces.
inline std::string JoinWords(const std::vector<std::string>& words) {
  const auto wide = [](std::string_view text, bool last) {
    if (text.empty()) return false;
    std::size_t at = 0;
    if (last) { at = text.size() - 1; while (at && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80) --at; }
    // From U+2E80 on: CJK characters, their punctuation and full width forms.
    const auto lead = static_cast<unsigned char>(text[at]);
    return lead > 0xE2 || (lead == 0xE2 && at + 1 < text.size() && static_cast<unsigned char>(text[at + 1]) >= 0xBA);
  };
  std::string out;
  for (const auto& word : words) {
    if (word.empty()) continue;
    if (!out.empty() && !wide(out, true) && !wide(word, false)) out += ' ';
    out += word;
  }
  return out;
}
}  // namespace rimes::windows::peripherals::effects
