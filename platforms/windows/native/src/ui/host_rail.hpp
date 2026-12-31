#pragma once

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

#include "candidate_strip.hpp"
#include "fluent_icons.hpp"
#include "icons.hpp"
#include "theme.hpp"

// What every host window shares: a top row with the four destinations by name
// (缓冲区, 胶囊, 信箱, 设置; the window's own one filled) to go from one to another,
// and below it a left icon rail with the pages of the window itself.
// Geometry is in DIP and has no window of its own, so each host places either
// child buttons or painted rows on the same rectangles.
namespace rimes::windows::ui {

enum class Host { kBuffer = 0, kCapsule, kMailbox, kSettings };
inline constexpr int kHostCount = 4;
inline constexpr const wchar_t* kHostNames[] = {L"缓冲区", L"胶囊", L"信箱", L"设置"};
inline constexpr FluentIcon kHostIcons[] = {FluentIcon::kBuffer, FluentIcon::kCapsule,
                                            FluentIcon::kMailbox, FluentIcon::kSettings};

// The top row. It has the same place in every host window.
inline constexpr int kHostBarHeight = 34;
struct HostBarLayout {
  DipRect bar{};
  DipRect line{};  // under the row
  std::array<DipRect, kHostCount> hosts{};
};
[[nodiscard]] inline HostBarLayout LayoutHostBar(float width_dip) {
  HostBarLayout layout;
  layout.bar = {0, 0, width_dip, static_cast<float>(kHostBarHeight)};
  layout.line = {0, static_cast<float>(kHostBarHeight - 1), width_dip, static_cast<float>(kHostBarHeight)};
  float left = 8;
  for (int i = 0; i < kHostCount; ++i) {
    // 12 for each character and 10 on either side, as the names are drawn.
    const auto width = 20.0f + 12.0f * static_cast<float>(std::wstring_view(kHostNames[i]).size());
    layout.hosts[static_cast<std::size_t>(i)] = {left, 6, left + width, 28};
    left += width + 2;
  }
  return layout;
}

struct HostRailMetrics {
  int width_dip = 64;
  int top_dip = kHostBarHeight;  // the rail begins under the top row
  int pages_top_dip = 8;         // from there
  int page_left_dip = 8;
  int page_width_dip = 48;
  int page_pitch_dip = 60;      // 48 x 56 with a gap of 4, as the Mac Mailbox rail
  int page_min_pitch_dip = 30;
  int group_gap_dip = 18;       // a named group of pages starts after this
  int footer_dip = 28;
  int bottom_dip = 8;
};

struct HostRailLayout {
  DipRect rail{};
  DipRect divider{};    // the line between the rail and the content
  std::vector<DipRect> pages;
  DipRect group{};      // where the name of the group stands; empty without one
  DipRect footer{};     // empty without one
};

// `height_dip` is the window's; `group_before`: the page a named group starts with, or -1.
[[nodiscard]] inline HostRailLayout LayoutHostRail(float height_dip, int pages, int group_before = -1,
                                                   bool footer = false, const HostRailMetrics& m = {}) {
  HostRailLayout layout;
  const auto width = static_cast<float>(m.width_dip);
  const auto rail_top = static_cast<float>(m.top_dip);
  layout.rail = {0, rail_top, width, height_dip};
  layout.divider = {width, rail_top, width + 1, height_dip};
  const auto top = rail_top + static_cast<float>(m.pages_top_dip);
  auto bottom = height_dip - static_cast<float>(m.bottom_dip);
  if (footer) {
    const auto size = static_cast<float>(m.footer_dip);
    layout.footer = {(width - size) / 2, height_dip - 12 - size, (width + size) / 2, height_dip - 12};
    bottom = layout.footer.top - static_cast<float>(m.bottom_dip);
  }
  if (pages <= 0) return layout;
  const bool grouped = group_before > 0 && group_before < pages;
  const auto gap = grouped ? static_cast<float>(m.group_gap_dip) : 0.0f;
  // Whole DIPs: every row then has the same height at every scale, and the same look.
  const auto pitch = std::floor((std::clamp)((bottom - top - gap) / static_cast<float>(pages),
                                             static_cast<float>(m.page_min_pitch_dip),
                                             static_cast<float>(m.page_pitch_dip)));
  const auto item = pitch - (pitch >= 48 ? 4.0f : 2.0f);
  const auto left = static_cast<float>(m.page_left_dip);
  auto y = top;
  layout.pages.reserve(static_cast<std::size_t>(pages));
  for (int i = 0; i < pages; ++i) {
    if (grouped && i == group_before) {
      layout.group = {2, y, width - 2, y + gap - 2};
      y += gap;
    }
    layout.pages.push_back({left, y, left + static_cast<float>(m.page_width_dip), y + item});
    y += pitch;
  }
  return layout;
}

struct HostRailState {
  bool selected = false, hot = false, focused = false;
};

namespace host_rail_detail {
inline int Scale(int value, unsigned dpi) { return MulDiv(value, static_cast<int>(dpi), 96); }
inline void Frame(HDC dc, const RECT& box, int radius, const ThemePalette& p, const HostRailState& state, unsigned dpi) {
  if (state.selected) FillRoundRect(dc, box, Scale(radius, dpi), ToColorRef(p.selection));
  else if (state.hot) FillRoundRect(dc, box, Scale(radius, dpi), ToColorRef(p.surface_tertiary));
  if (state.focused) {
    RECT ring = box;
    InflateRect(&ring, -1, -1);
    StrokeRoundRect(dc, ring, Scale(radius, dpi), ToColorRef(state.selected ? p.selection_text : p.accent));
  }
}
}  // namespace host_rail_detail

inline void FillHostRail(HDC dc, const RECT& rail, const ThemePalette& p) {
  FillRectColor(dc, rail, ToColorRef(p.surface_secondary));
}

// One of the four destinations, by name; the window's own one is `selected`.
// `box` is in the pixels of `dc`.
inline void DrawHostBarName(HDC dc, const RECT& box, unsigned dpi, const ThemePalette& p, Host host,
                            const HostRailState& state) {
  using host_rail_detail::Scale;
  host_rail_detail::Frame(dc, box, 6, p, state, dpi);
  const auto font = CreateFontW(-Scale(12, dpi), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
                                L"Microsoft YaHei UI");
  const auto old = SelectObject(dc, font);
  const auto old_mode = SetBkMode(dc, TRANSPARENT);
  const auto old_color = SetTextColor(dc, ToColorRef(state.selected ? p.selection_text : p.text_secondary));
  RECT text = box;
  DrawTextW(dc, kHostNames[static_cast<int>(host)], -1, &text, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
  SetTextColor(dc, old_color);
  SetBkMode(dc, old_mode);
  SelectObject(dc, old);
  DeleteObject(font);
}

// One page of the window: its icon over its name, white on the selection colour when chosen.
inline void DrawHostRailPage(HDC dc, const RECT& box, unsigned dpi, const ThemePalette& p, FluentIcon icon,
                             const std::wstring& label, const HostRailState& state, std::size_t badge = 0) {
  using host_rail_detail::Scale;
  host_rail_detail::Frame(dc, box, 8, p, state, dpi);
  const int height = box.bottom - box.top;
  const bool compact = height * 192 < 79 * static_cast<int>(dpi);  // lower than 39.5 DIP
  const int icon_size = Scale(compact ? 16 : 18, dpi), gap = Scale(compact ? 1 : 3, dpi),
            text_height = Scale(compact ? 13 : 15, dpi);
  const int top = box.top + (std::max)(0, (height - icon_size - gap - text_height) / 2);
  const auto color = ToColorRef(state.selected ? p.selection_text : p.text_secondary);
  const int middle = (box.left + box.right) / 2;
  DrawFluentIcon(dc, icon, RECT{middle - icon_size / 2, top, middle - icon_size / 2 + icon_size, top + icon_size}, color);
  const auto font = CreateFontW(-Scale(compact ? 10 : 11, dpi), 0, 0, 0, state.selected ? FW_SEMIBOLD : FW_NORMAL, FALSE,
                                FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
  const auto old = SelectObject(dc, font);
  const auto old_mode = SetBkMode(dc, TRANSPARENT);
  const auto old_color = SetTextColor(dc, color);
  RECT text{box.left, top + icon_size + gap, box.right, top + icon_size + gap + text_height};
  DrawTextW(dc, label.c_str(), static_cast<int>(label.size()), &text,
            DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);
  if (badge) {
    RECT pill{box.left + Scale(30, dpi), box.top + Scale(3, dpi), box.left + Scale(46, dpi), box.top + Scale(17, dpi)};
    FillRoundRect(dc, pill, Scale(7, dpi), ToColorRef(state.selected ? p.selection_text : p.accent));
    const auto count = badge > 9 ? std::wstring(L"9+") : std::to_wstring(badge);
    const auto badge_font = CreateFontW(-Scale(9, dpi), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                   OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
                                   L"Microsoft YaHei UI");
    SelectObject(dc, badge_font);
    SetTextColor(dc, ToColorRef(state.selected ? p.selection : p.accent_foreground));
    DrawTextW(dc, count.c_str(), static_cast<int>(count.size()), &pill, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, font);
    DeleteObject(badge_font);
  }
  SetTextColor(dc, old_color);
  SetBkMode(dc, old_mode);
  SelectObject(dc, old);
  DeleteObject(font);
}

// The name over a group of pages, in the muted colour of a caption.
inline void DrawHostRailGroup(HDC dc, const RECT& box, unsigned dpi, const ThemePalette& p, const wchar_t* name) {
  using host_rail_detail::Scale;
  const auto font = CreateFontW(-Scale(10, dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
                                L"Microsoft YaHei UI");
  const auto old = SelectObject(dc, font);
  const auto old_mode = SetBkMode(dc, TRANSPARENT);
  const auto old_color = SetTextColor(dc, ToColorRef(p.text_muted));
  RECT text = box;
  DrawTextW(dc, name, -1, &text, DT_CENTER | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);
  SetTextColor(dc, old_color);
  SetBkMode(dc, old_mode);
  SelectObject(dc, old);
  DeleteObject(font);
}

}  // namespace rimes::windows::ui
