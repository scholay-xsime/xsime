#pragma once
// What 缓冲区, 胶囊, 信箱 and 设置 share on the desktop: the row of the four places to go at the
// top of a window, and the left column with what the place in front offers. Content is at the right.
#include "desktop.hpp"
#include <memory>
#include <string>
#include <vector>

namespace rimes::desktop {
enum class Host { Buffer, Capsule, Mailbox, Settings };
inline constexpr int kHostRailWidth = 64;
// 缓冲区, 胶囊, 信箱, 设置.
std::string HostTitle(Host host);
// The name the launcher knows a place by.
std::string HostAction(Host host);
// Opens a place as its shortcut does. `failed` hears why it could not, on the caller's GLib context.
void OpenHost(Host host, std::function<void(const std::string &message)> failed);

// The four places by name; the one in front is filled, the others open theirs as the shortcut does.
class HostBar {
public:
  // `failed` hears why a place could not be opened. `open` replaces OpenHost, for tests.
  explicit HostBar(Host current, std::function<void(const std::string &message)> failed = {},
                   std::function<void(Host)> open = {});
  ~HostBar();
  HostBar(const HostBar &) = delete;
  HostBar &operator=(const HostBar &) = delete;
  GtkWidget *Widget() const;
  void SetTheme(const std::string &name);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// The pages of a window: icon over name, the one in front white on the accent.
class HostRail {
public:
  struct Page {
    std::string id, title, icon;
    std::string name = {};    // of the button, for those who look for it; "xsime-page-<id>" when empty
    std::string section = {}; // a line and this caption stand before the page
  };
  // `select` hears the page that was clicked.
  explicit HostRail(std::function<void(const std::string &id)> select);
  ~HostRail();
  HostRail(const HostRail &) = delete;
  HostRail &operator=(const HostRail &) = delete;
  GtkWidget *Widget() const;
  void SetPages(const std::vector<Page> &pages);
  void Select(const std::string &id);
  // One button under the pages, at the foot of the column (the plug-ins of the place). Named "xsime-rail-foot".
  void SetFoot(const std::string &icon, const std::string &title, std::function<void()> action);
  // Null when there is no such page.
  GtkWidget *PageButton(const std::string &id) const;
  // A count on a page; an empty text hides it. `spoken` is what a screen reader says for the page.
  void Badge(const std::string &id, const std::string &text, const std::string &spoken);
  void SetTheme(const std::string &name);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
} // namespace rimes::desktop
