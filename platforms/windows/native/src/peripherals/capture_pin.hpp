#pragma once
#include <functional>
#include <memory>
#include <set>

#include "capture.hpp"
#include "../ui/theme.hpp"

namespace rimes::windows::peripherals {
// Pictures that stay on top of all windows: drag to move, wheel to zoom,
// Ctrl + wheel for transparency, right click for everything else.
class PinBoard {
 public:
  struct Actions {
    std::function<void(HWND, const std::string&)> copy, edit;
    std::function<void(const std::wstring&)> notify;
    std::function<ui::ThemeId()> theme;
  };
  explicit PinBoard(Actions);
  ~PinBoard();
  void Show(const std::string& id, CaptureImage image, POINT near_point);
  // A saved edit appears in place.
  void Update(const std::string& id, CaptureImage image);
  void Close(const std::string& id);
  // A locked picture lets every click through to what lies below it.
  void Lock(const std::string& id);
  bool AnyLocked() const;
  void Unlock();
  void Hide();
  void Restore();
  std::set<std::string> Records() const;
  HWND Window(const std::string& id) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
}  // namespace rimes::windows::peripherals
