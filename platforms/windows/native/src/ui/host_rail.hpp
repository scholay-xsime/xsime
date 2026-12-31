#pragma once

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

#include "candidate_strip.hpp"
#include "fluent_icons.hpp"
#include "icons.hpp"
#include "theme.hpp"

// The left icon rail every host window shares: 缓冲区, 胶囊, 信箱 and 设置 pinned at
// the top to go from one to another, the pages of the window itself below them.
// Geometry is in DIP and has no window of its own, so each host places either
// child buttons or painted rows on the same rectangles.
namespace rimes::windows::ui {

enum class Host { kBuffer = 0, kCapsule, kMailbox, kSettings };
inline constexpr int kHostCount = 4;
inline constexpr const wchar_t* kHostNames[] = {L"缓冲区", L"胶囊", L"信箱", L"设置"};
inline constexpr FluentIcon kHostIcons[] = {FluentIcon::kBuffer, FluentIcon::kCapsule,
                                            FluentIcon::kMailbox, FluentIcon::kSettings};

struct HostRailMetrics {
  int width_dip = 64;
  int host_cell_dip = 24;
  int host_left_dip = 6;
  int host_top_dip = 8;
  int host_gap_dip = 4;
  int host_icon_dip = 16;
  int pages_top_dip = 72;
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
  std::array<DipRect, kHostCount> hosts{};
  DipRect separator{};  // the line between the hosts and the pages
  std::vector<DipRect> pages;
  DipRect group{};      // where the name of the group stands; empty without one
  DipRect footer{};     // empty without one
};

// `group_before`: the page a named group starts with, or -1.
[[nodiscard]] inline HostRailLayout LayoutHostRail(float height_dip, int pages, int group_before = -1,
                                                   bool footer = false, const HostRailMetrics& m = {}) {
  HostRailLayout layout;
  const auto width = static_cast<float>(m.width_dip);
  layout.rail = {0, 0, width, height_dip};
  layout.divider = {width, 0, width + 1, height_dip};
  for (int i = 0; i < kHostCount; ++i) {
    const auto left = static_cast<float>(m.host_left_dip + (i % 2) * (m.host_cell_dip + m.host_gap_dip));
    const auto top = static_cast<float>(m.host_top_dip + (i / 2) * (m.host_cell_dip + m.host_gap_dip));
    layout.hosts[static_cast<std::size_t>(i)] = {left, top, left + static_cast<float>(m.host_cell_dip),
                                                 top + static_cast<float>(m.host_cell_dip)};
  }
  const auto top = static_cast<float>(m.pages_top_dip);
  layout.separator = {12, top - 6, width - 12, top - 5};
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

// One of the four pinned destinations. `box` is in the pixels of `dc`.
inline void DrawHostRailHost(HDC dc, const RECT& box, unsigned dpi, const ThemePalette& p, Host host,
                             const HostRailState& state) {
  using host_rail_detail::Scale;
  host_rail_detail::Frame(dc, box, 6, p, state, dpi);
  const int size = Scale(16, dpi);
  RECT icon{box.left + (box.right - box.left - size) / 2, box.top + (box.bottom - box.top - size) / 2, 0, 0};
  icon.right = icon.left + size;
  icon.bottom = icon.top + size;
  DrawFluentIcon(dc, kHostIcons[static_cast<int>(host)], icon,
                 ToColorRef(state.selected ? p.selection_text : p.text_secondary));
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
