#pragma once
#include <windows.h>

#include <string>

#include "../ui/icons.hpp"
#include "../ui/settings_paint.hpp"

// Draws an owner-drawn control in memory first, so a moving picture never flickers.
namespace rimes::windows::workbench {
template <class Draw> void DrawBuffered(const DRAWITEMSTRUCT& item, COLORREF background, Draw draw) {
  const int width = item.rcItem.right - item.rcItem.left, height = item.rcItem.bottom - item.rcItem.top;
  if (width <= 0 || height <= 0) return;
  const auto dc = CreateCompatibleDC(item.hDC);
  const auto bitmap = CreateCompatibleBitmap(item.hDC, width, height);
  const auto old = SelectObject(dc, bitmap);
  const RECT area{0, 0, width, height};
  ui::FillRectColor(dc, area, background);
  SetBkMode(dc, TRANSPARENT);
  draw(dc, area);
  BitBlt(item.hDC, item.rcItem.left, item.rcItem.top, width, height, dc, 0, 0, SRCCOPY);
  SelectObject(dc, old); DeleteObject(bitmap); DeleteDC(dc);
}
inline void DrawIn(HDC dc, RECT area, const std::wstring& text, HFONT font, COLORREF color, UINT align = DT_CENTER) {
  const auto old = SelectObject(dc, font);
  SetTextColor(dc, color);
  DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &area, align | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
  SelectObject(dc, old);
}
}  // namespace rimes::windows::workbench
