#pragma once
#include <functional>
#include <memory>

#include "media.hpp"

namespace rimes::windows::peripherals {
struct CaptureImage {
  int width = 0, height = 0;
  std::vector<std::uint32_t> pixels;  // top-down, opaque BGRA
  bool Valid() const;
};
RECT CaptureSelection(POINT a, POINT b, int width, int height);
CaptureImage CropCapture(const CaptureImage&, RECT);
CaptureImage LoadCapture(const std::filesystem::path&);
std::string EncodeCapture(const CaptureImage&);
// Both PNG and DIB are published so editors and chat applications receive
// pixels.
ClipboardWriteResult CopyCapture(HWND, const CaptureImage&);
ClipboardWriteResult CopyCapsuleAsset(HWND, Store&, const Json&);
// Pictures that were joined below the first one are looked up by asset name.
using CaptureAssets = std::function<CaptureImage(const std::string&)>;
CaptureImage RenderCapture(const CaptureImage&, const Json& operations, const CaptureAssets& = {});

class CaptureWindows {
 public:
  using Screenshot = std::function<std::pair<CaptureImage, RECT>()>;
  using Copy = std::function<ClipboardWriteResult(HWND, Store&, const Json&)>;
  struct Services {
    std::function<ClipboardWriteResult(HWND, const std::string&)> text;
    std::function<void(const std::wstring&, HWND)> notify;
    std::function<std::string(const CaptureImage&)> recognize;
    // Stands in for the screen while recording in tests.
    std::function<bool(std::vector<std::uint32_t>&)> frames;
  };
  CaptureWindows(Store&, std::function<void()> changed,
                 std::function<std::string()> theme, Screenshot = {}, Copy = {}, Services = {});
  ~CaptureWindows();
  void Start();
  // Choose an area, then record it as a video.
  void Record();
  void Edit(const Json&);
  // Puts pictures below the one that is being edited.
  void Join(const std::vector<std::filesystem::path>&);
  // Reads the text of a picture, keeps it with the record and copies it.
  void Recognize(const Json&);
  void Pin(const Json&);
  bool AnyLockedPin() const;
  void UnlockPins();
  void Protect();
  void Resume();
  bool HandleMessage(MSG*);
  HWND SelectionWindow() const;
  HWND StackWindow() const;
  HWND EditorWindow() const;
  HWND RecordingWindow() const;
  HWND PinWindow(const std::string& id) const;
  bool Recording() const;
  bool Recognizing() const;
  bool Preparing() const;
  void RefreshTheme();
  std::set<std::string> ActiveRecords() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
}  // namespace rimes::windows::peripherals
