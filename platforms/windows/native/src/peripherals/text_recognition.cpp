#include "text_recognition.hpp"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>

#include <objbase.h>

#include "capture_effects.hpp"

namespace rimes::windows::peripherals {
namespace {
using winrt::Windows::Media::Ocr::OcrEngine;
struct Apartment {
  HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  ~Apartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};
OcrEngine Engine() {
  // The Chinese recogniser reads Latin text as well; the other way round fails.
  for (const auto& language : OcrEngine::AvailableRecognizerLanguages())
    if (std::wstring_view(language.LanguageTag()).starts_with(L"zh-Hans"))
      if (auto engine = OcrEngine::TryCreateFromLanguage(language)) return engine;
  return OcrEngine::TryCreateFromUserProfileLanguages();
}
CaptureImage Resize(const CaptureImage& image, int width, int height) {
  CaptureImage out;
  out.width = width;
  out.height = height;
  out.pixels.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
  // Bilinear, in 16.16 steps: enough for enlarging small screen text.
  for (int y = 0; y < height; ++y) {
    const auto sy = static_cast<std::int64_t>(y) * (image.height - 1) * 65536 / (std::max)(1, height - 1);
    const int y0 = static_cast<int>(sy >> 16), y1 = (std::min)(y0 + 1, image.height - 1);
    const auto fy = static_cast<std::uint32_t>(sy >> 8 & 255);
    for (int x = 0; x < width; ++x) {
      const auto sx = static_cast<std::int64_t>(x) * (image.width - 1) * 65536 / (std::max)(1, width - 1);
      const int x0 = static_cast<int>(sx >> 16), x1 = (std::min)(x0 + 1, image.width - 1);
      const auto fx = static_cast<std::uint32_t>(sx >> 8 & 255);
      const auto at = [&](int px, int py) {
        return image.pixels[static_cast<std::size_t>(py) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(px)];
      };
      const auto a = at(x0, y0), b = at(x1, y0), c = at(x0, y1), d = at(x1, y1);
      std::uint32_t pixel = 0xff000000U;
      for (const unsigned shift : {0U, 8U, 16U}) {
        const auto top = (a >> shift & 255U) * (256 - fx) + (b >> shift & 255U) * fx;
        const auto low = (c >> shift & 255U) * (256 - fx) + (d >> shift & 255U) * fx;
        pixel |= ((top * (256 - fy) + low * fy) >> 16) << shift;
      }
      out.pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] = pixel;
    }
  }
  return out;
}
}  // namespace
bool TextRecognitionAvailable() {
  try {
    const Apartment apartment;
    return Engine() != nullptr;
  } catch (const winrt::hresult_error&) {
    return false;
  }
}
std::string RecognizeText(const CaptureImage& source) {
  if (!source.Valid()) throw std::runtime_error("图像处理失败，原图已保留。");
  const Apartment apartment;
  try {
    const auto engine = Engine();
    if (!engine)
      throw std::runtime_error("Windows 还没有安装文字识别。请在系统设置的“时间和语言 › 语言”里，为中文添加“光学字符识别”。");
    const auto limit = static_cast<int>(OcrEngine::MaxImageDimension());
    const int longest = (std::max)(source.width, source.height);
    // Screen text is small for a recogniser made for photographs.
    const double scale = (std::min)(longest <= 1600 ? 2.0 : 1.0, static_cast<double>(limit) / longest);
    const auto image = scale == 1.0 ? source : Resize(source, (std::max)(1, static_cast<int>(source.width * scale)),
        (std::max)(1, static_cast<int>(source.height * scale)));
    const auto size = static_cast<std::uint32_t>(image.pixels.size() * 4);
    winrt::Windows::Storage::Streams::Buffer buffer(size);
    memcpy(buffer.data(), image.pixels.data(), size);
    buffer.Length(size);
    const auto bitmap = winrt::Windows::Graphics::Imaging::SoftwareBitmap::CreateCopyFromBuffer(buffer,
        winrt::Windows::Graphics::Imaging::BitmapPixelFormat::Bgra8, image.width, image.height,
        winrt::Windows::Graphics::Imaging::BitmapAlphaMode::Premultiplied);
    const auto result = engine.RecognizeAsync(bitmap).get();
    std::string text;
    for (const auto& line : result.Lines()) {
      std::vector<std::string> words;
      for (const auto& word : line.Words()) words.push_back(winrt::to_string(word.Text()));
      if (!text.empty()) text += '\n';
      text += effects::JoinWords(words);
    }
    return text;
  } catch (const winrt::hresult_error& error) {
    throw std::runtime_error("文字识别没有完成：" + winrt::to_string(error.message()));
  }
}
}  // namespace rimes::windows::peripherals
