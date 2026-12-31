#pragma once
// The left column that 缓冲区, 胶囊, 信箱 and 设置 share on the desktop: on top the four
// places to go, below them what the place in front offers, and its content to the right.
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

class HostRail {
public:
  struct Page {
    std::string id, title, icon;
    std::string name = {}; // of the button, for those who look for it; "xsime-page-<id>" when empty
  };
  struct Choice {
    std::string id, title;
  };
  // `select` hears the page that was clicked. `open` replaces OpenHost, for tests.
  HostRail(Host current, std::function<void(const std::string &id)> select,
           std::function<void(const std::string &message)> failed = {},
           std::function<void(Host)> open = {});
  ~HostRail();
  HostRail(const HostRail &) = delete;
  HostRail &operator=(const HostRail &) = delete;
  GtkWidget *Widget() const;
  void SetPages(const std::vector<Page> &pages);
  void Select(const std::string &id);
  // The narrower choices of the page in front (the kinds of a Capsule page); under its button.
  void SetChoices(const std::vector<Choice> &choices, const std::string &selected,
                  std::function<void(const std::string &id)> choose);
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
