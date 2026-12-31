#include "host_rail.hpp"
#include "launcher_client.hpp"
#include <atomic>
#include <map>

namespace rimes::desktop {
namespace {
constexpr Host kHosts[] = {Host::Buffer, Host::Capsule, Host::Mailbox, Host::Settings};
constexpr int kPageWidth = 48, kPageHeight = 56, kHostHeight = 24;
// One sheet for the row and the column on a screen; each names its theme by a class.
void Wear(GtkWidget *root, const std::string &theme) {
  auto *screen = gtk_widget_has_screen(root) ? gtk_widget_get_screen(root) : gdk_screen_get_default();
  if (screen) {
    static std::map<GdkScreen *, GtkCssProvider *> sheets;
    if (!sheets.count(screen)) {
      std::string rules =
          ".xsime-rail button, .xsime-hosts button { background-image: none; background-color: transparent; border: 0; "
          "box-shadow: none; padding: 0; min-width: 0; min-height: 0; border-radius: 8px; }"
          ".xsime-rail button label { font-size: 11px; font-weight: 400; }"
          ".xsime-hosts button { border-radius: 7px; padding: 0 10px; }"
          ".xsime-hosts button label { font-size: 12px; font-weight: 500; }"
          ".xsime-rail scrolledwindow, .xsime-rail viewport { background: transparent; border: 0; }"
          ".xsime-rail label.xsime-rail-section { font-size: 10px; font-weight: 400; }"
          ".xsime-rail button label.xsime-rail-badge { border-radius: 7px; font-size: 9px; font-weight: 600; }";
      for (const auto &[name, palette] : Visuals().at("palettes").items()) {
        auto c = [&](const char *key) { return palette.at(key).get<std::string>(); };
        const auto text = c("textSecondary"), accent = c("selectedCandidateBackground"), on = c("selectedCandidateText");
        const auto rail = ".xsime-rail.xsime-rail-" + name + " ";
        for (const auto &scope : {rail, ".xsime-hosts.xsime-rail-" + name + " "})
          rules +=
              scope + "button label, " + scope + "button .glyph { color: " + text + "; }" +
              scope + "button:hover { background-color: alpha(" + accent + ", 0.14); }" +
              scope + "button.selected, " + scope + "button.selected:hover { background-color: " + accent + "; }" +
              scope + "button.selected label, " + scope + "button.selected .glyph { color: " + on + "; font-weight: 600; }";
        rules +=
            rail + ".xsime-rail-rule { background-color: alpha(" + text + ", 0.22); }" +
            rail + "label.xsime-rail-section { color: " + text + "; }" +
            rail + "button label.xsime-rail-badge { background-color: " + accent + "; color: " + on + "; }" +
            rail + "button.selected label.xsime-rail-badge { background-color: " + on + "; color: " + accent + "; }";
      }
      auto *sheet = gtk_css_provider_new();
      gtk_css_provider_load_from_data(sheet, rules.c_str(), rules.size(), nullptr);
      // Above the rules of the window around them: they look the same in every one.
      gtk_style_context_add_provider_for_screen(screen, GTK_STYLE_PROVIDER(sheet), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 10);
      sheets[screen] = sheet;
    }
  }
  const auto &palettes = Visuals().at("palettes");
  const auto name = palettes.contains(theme) ? theme : std::string("day");
  auto *style = gtk_widget_get_style_context(root);
  for (const auto &[other, palette] : palettes.items())
    gtk_style_context_remove_class(style, ("xsime-rail-" + other).c_str());
  gtk_style_context_add_class(style, ("xsime-rail-" + name).c_str());
}
void Mark(GtkWidget *widget, bool selected) {
  auto *style = gtk_widget_get_style_context(widget);
  if (selected) gtk_style_context_add_class(style, "selected");
  else gtk_style_context_remove_class(style, "selected");
}
} // namespace

std::string HostTitle(Host host) {
  switch (host) {
  case Host::Buffer: return "缓冲区";
  case Host::Capsule: return "胶囊";
  case Host::Mailbox: return "信箱";
  case Host::Settings: return "设置";
  }
  return "";
}
std::string HostAction(Host host) {
  switch (host) {
  case Host::Buffer: return "buffer";
  case Host::Capsule: return "capsule";
  case Host::Mailbox: return "mailbox";
  case Host::Settings: return "settings";
  }
  return "";
}
void OpenHost(Host host, std::function<void(const std::string &)> failed) {
  LauncherCall("Open", HostAction(host), nullptr, [host, failed = std::move(failed)](plugins::Json result) {
    if (!result.value("ok", false) && failed)
      failed(result.value("message", "无法打开" + HostTitle(host)));
  });
}

struct HostBar::Impl {
  Host current;
  std::function<void(const std::string &)> failed;
  std::function<void(Host)> open;
  GtkWidget *root = nullptr;
  std::string theme = "night";
  std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
  ~Impl() {
    alive->store(false);
    if (root) {
      g_signal_handlers_disconnect_by_data(root, this);
      g_signal_handlers_disconnect_by_data(root, &root);
    }
  }
  void Open(Host host) {
    if (host == current) return;
    if (open) { open(host); return; }
    OpenHost(host, [life = alive, this](const std::string &message) {
      if (life->load() && failed) failed(message);
    });
  }
};
HostBar::HostBar(Host current, std::function<void(const std::string &)> failed, std::function<void(Host)> open)
    : impl_(std::make_unique<Impl>()) {
  impl_->current = current;
  impl_->failed = std::move(failed);
  impl_->open = std::move(open);
  auto *root = impl_->root = Class(Row(2), "xsime-hosts");
  gtk_widget_set_name(root, "xsime-hosts");
  gtk_widget_set_valign(root, GTK_ALIGN_CENTER);
  g_signal_connect(root, "destroy", G_CALLBACK(gtk_widget_destroyed), &impl_->root);
  for (const auto host : kHosts) {
    auto *button = Button(HostTitle(host), [impl = impl_.get(), life = impl_->alive, host] { if (life->load()) impl->Open(host); }, "xsime-host");
    gtk_widget_set_size_request(button, -1, kHostHeight);
    gtk_widget_set_name(button, ("xsime-host-" + HostAction(host)).c_str());
    // 设置 has pages named after the other places: to a screen reader, what opens one says so.
    atk_object_set_name(gtk_widget_get_accessible(button), (host == current ? HostTitle(host) : "打开" + HostTitle(host)).c_str());
    Mark(button, host == current);
    Add(root, button);
  }
  g_signal_connect(root, "screen-changed", G_CALLBACK(+[](GtkWidget *, GdkScreen *, gpointer data) {
    auto *self = static_cast<Impl *>(data);
    if (self->root) Wear(self->root, self->theme);
  }), impl_.get());
  Wear(root, impl_->theme);
  gtk_widget_show_all(root);
}
HostBar::~HostBar() = default;
GtkWidget *HostBar::Widget() const { return impl_->root; }
void HostBar::SetTheme(const std::string &name) {
  impl_->theme = name;
  if (impl_->root) Wear(impl_->root, name);
}

struct HostRail::Impl {
  std::function<void(const std::string &)> select;
  GtkWidget *root = nullptr, *scroll = nullptr, *pages = nullptr, *foot = nullptr;
  std::string theme = "night", selected;
  struct Entry {
    GtkWidget *button = nullptr, *badge = nullptr;
    std::string title;
  };
  std::map<std::string, Entry> entries;
  std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);

  ~Impl() {
    alive->store(false);
    if (root) {
      g_signal_handlers_disconnect_by_data(root, this);
      g_signal_handlers_disconnect_by_data(root, &root);
    }
  }
  void Build() {
    root = Class(Column(0), "xsime-rail");
    gtk_widget_set_name(root, "xsime-rail");
    gtk_widget_set_size_request(root, kHostRailWidth, -1);
    g_signal_connect(root, "destroy", G_CALLBACK(gtk_widget_destroyed), &root);
    scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    Add(root, scroll, true);
    pages = Column(4);
    gtk_widget_set_name(pages, "xsime-rail-pages");
    gtk_widget_set_margin_top(pages, 8);
    gtk_widget_set_margin_bottom(pages, 8);
    gtk_widget_set_halign(pages, GTK_ALIGN_CENTER);
    gtk_container_add(GTK_CONTAINER(scroll), pages);
    foot = Column(0);
    gtk_widget_set_halign(foot, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_bottom(foot, 10);
    gtk_widget_set_no_show_all(foot, TRUE);
    Add(root, foot);
    g_signal_connect(root, "screen-changed", G_CALLBACK(+[](GtkWidget *, GdkScreen *, gpointer data) {
      auto *self = static_cast<Impl *>(data);
      if (self->root) Wear(self->root, self->theme);
    }), this);
    Wear(root, theme);
    gtk_widget_show_all(root);
  }
  // 设置 has more pages than a small window is high: the one in front is never left out of sight.
  void Reveal() {
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, +[](gpointer data) -> gboolean {
      auto *call = static_cast<std::pair<Impl *, std::shared_ptr<std::atomic<bool>>> *>(data);
      auto *self = call->first;
      if (call->second->load() && self->root && self->entries.count(self->selected)) {
        auto *button = self->entries.at(self->selected).button;
        int x = 0, y = 0;
        if (gtk_widget_translate_coordinates(button, self->pages, 0, 0, &x, &y)) {
          const int above = gtk_widget_get_margin_top(self->pages), below = gtk_widget_get_margin_bottom(self->pages);
          auto *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(self->scroll));
          gtk_adjustment_clamp_page(adjustment, y, y + above + gtk_widget_get_allocated_height(button) + below);
        }
      }
      return G_SOURCE_REMOVE;
    }, new std::pair<Impl *, std::shared_ptr<std::atomic<bool>>>(this, alive), +[](gpointer data) {
      delete static_cast<std::pair<Impl *, std::shared_ptr<std::atomic<bool>>> *>(data);
    });
  }
};

HostRail::HostRail(std::function<void(const std::string &)> select) : impl_(std::make_unique<Impl>()) {
  impl_->select = std::move(select);
  impl_->Build();
}
HostRail::~HostRail() = default;
GtkWidget *HostRail::Widget() const { return impl_->root; }
void HostRail::SetPages(const std::vector<Page> &pages) {
  if (!impl_->root) return;
  Clear(impl_->pages);
  impl_->entries.clear();
  for (const auto &page : pages) {
    if (!page.section.empty()) {
      auto *rule = Class(gtk_event_box_new(), "xsime-rail-rule");
      gtk_widget_set_size_request(rule, kPageWidth - 8, 1);
      gtk_widget_set_halign(rule, GTK_ALIGN_CENTER);
      gtk_widget_set_margin_top(rule, 4);
      Add(impl_->pages, rule);
      auto *caption = Label(page.section, "xsime-rail-section");
      gtk_label_set_xalign(GTK_LABEL(caption), 0.5);
      Add(impl_->pages, caption);
      gtk_widget_show_all(rule);
      gtk_widget_show_all(caption);
    }
    auto *button = Button("", [impl = impl_.get(), life = impl_->alive, id = page.id] { if (life->load() && impl->select) impl->select(id); }, "xsime-rail-page");
    gtk_widget_set_name(button, (page.name.empty() ? "xsime-page-" + page.id : page.name).c_str());
    gtk_container_remove(GTK_CONTAINER(button), gtk_bin_get_child(GTK_BIN(button)));
    auto *face = gtk_overlay_new();
    auto *column = Column(5);
    gtk_widget_set_valign(column, GTK_ALIGN_CENTER);
    Add(column, Icon(page.icon, 18));
    auto *label = Label(page.title);
    gtk_label_set_xalign(GTK_LABEL(label), 0.5);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    Add(column, label);
    gtk_container_add(GTK_CONTAINER(face), column);
    auto *badge = Class(Label(""), "xsime-rail-badge");
    gtk_label_set_xalign(GTK_LABEL(badge), 0.5);
    gtk_widget_set_size_request(badge, 16, 14);
    gtk_widget_set_halign(badge, GTK_ALIGN_END);
    gtk_widget_set_valign(badge, GTK_ALIGN_START);
    gtk_widget_set_margin_top(badge, 5);
    gtk_widget_set_no_show_all(badge, TRUE);
    gtk_overlay_add_overlay(GTK_OVERLAY(face), badge);
    gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(face), badge, TRUE);
    gtk_container_add(GTK_CONTAINER(button), face);
    gtk_widget_set_size_request(button, kPageWidth, kPageHeight);
    atk_object_set_name(gtk_widget_get_accessible(button), page.title.c_str());
    Mark(button, page.id == impl_->selected);
    Add(impl_->pages, button);
    gtk_widget_show_all(button);
    impl_->entries[page.id] = {button, badge, page.title};
  }
}
void HostRail::Select(const std::string &id) {
  impl_->selected = id;
  if (!impl_->root) return;
  for (const auto &[name, entry] : impl_->entries) Mark(entry.button, name == id);
  impl_->Reveal();
}
void HostRail::SetFoot(const std::string &icon, const std::string &title, std::function<void()> action) {
  if (!impl_->root) return;
  Clear(impl_->foot);
  auto *button = IconButton(icon, title, std::move(action));
  gtk_widget_set_name(button, "xsime-rail-foot");
  gtk_widget_set_size_request(button, 28, 28);
  Add(impl_->foot, button);
  gtk_widget_show_all(button);
  gtk_widget_show(impl_->foot);
}
GtkWidget *HostRail::PageButton(const std::string &id) const {
  const auto found = impl_->entries.find(id);
  return found == impl_->entries.end() || !impl_->root ? nullptr : found->second.button;
}
void HostRail::Badge(const std::string &id, const std::string &text, const std::string &spoken) {
  const auto found = impl_->entries.find(id);
  if (found == impl_->entries.end() || !impl_->root) return;
  gtk_label_set_text(GTK_LABEL(found->second.badge), text.c_str());
  gtk_widget_set_visible(found->second.badge, !text.empty());
  atk_object_set_name(gtk_widget_get_accessible(found->second.button),
                      (spoken.empty() ? found->second.title : spoken).c_str());
}
void HostRail::SetTheme(const std::string &name) {
  impl_->theme = name;
  if (impl_->root) Wear(impl_->root, name);
}
} // namespace rimes::desktop
