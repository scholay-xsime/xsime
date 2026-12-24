#pragma once
#include <functional>
#include <memory>

#include "clipboard_actions.hpp"

namespace rimes::windows::peripherals {
// Data of one book or paper with a live citation in the chosen style.
class ReferenceWindow {
 public:
  using Copy = std::function<ClipboardWriteResult(HWND, const std::string&)>;
  ReferenceWindow(Store&, std::function<void(const Json&)> saved, Copy, std::function<ui::ThemeId()> theme);
  ~ReferenceWindow();
  void Open(const Json& item);
  void Protect();
  bool HandleMessage(MSG*);
  HWND Handle() const;
  // The preview line as shown; also what the tests read.
  std::wstring Preview() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
// The citation in the remembered style, or nothing while data is missing.
std::optional<std::string> Citation(const Store&, const Json& item);
}  // namespace rimes::windows::peripherals
