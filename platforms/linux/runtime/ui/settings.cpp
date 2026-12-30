#include "translation_resources.hpp"
#include "application_update.hpp"
#include "native_buffer_metrics.hpp"
#include "desktop.hpp"
#include "official_catalog.hpp"
#include "reference_core.hpp"
#include "shortcuts.hpp"
#include "cloud_settings.hpp"
#include "account_pane.hpp"
#include "built_in_ai.hpp"
#include "launcher_client.hpp"
#include "gateway_access.hpp"
#include "codex_channel.hpp"
#include "claude_channel.hpp"
#include "chord_editor.hpp"
#include "chord_core.hpp"
#include "statistics_pane.hpp"
#include "practice_pane.hpp"
#include "lexicon_pane.hpp"
#include "lexicon_review.hpp"
#include "scheme_import.hpp"
#include <yaml-cpp/yaml.h>
#include "../../../../Shared/InputHabits/rime_options.hpp"
#ifdef RIMES_GATEWAY_CLIPBOARD
#include "clipboard_desktop.hpp"
#include "capsule_password.hpp"
#endif
#include <algorithm>
#include <atomic>
#include <cstring>
#include <fstream>
#include "rimes_product_documents.hpp"
#include <iostream>
#include <memory>

namespace {
using namespace rimes::desktop;
using namespace rimes::runtime;
using namespace rimes::plugins;
struct Settings {
  static int Metric(const char *key) { return Visuals().at("metrics").at(key); }
  ConfigurationStore config{UserRoot() / "configuration"};
  PackageStore packages{UserRoot() / "plugins", OfficialCatalog(),
                        BundledPackages(), CompiledAdapters(),
                        RIMES_PRODUCT_VERSION};
  Json saved = config.Load();
  Json routes = [] { auto value = Visuals().at("routes"); value.push_back(rimes::chord::Contract().at("route"));
    value.push_back({{"id", "extension.statistics"}, {"title", "统计"}, {"icon", "chart.bar.xaxis"}, {"group", "extensions"},
                    {"subpages", Json::array({{"daily", "每日"}, {"history", "热力图"}})}});
    value.push_back({{"id", "extension.typing-speed"}, {"title", "打字测速"}, {"icon", "speedometer"}, {"group", "extensions"},
                    {"subpages", Json::array({{"overview", "文章跟打"}, {"history", "成绩"}})}});
    value.push_back({{"id", "extension.lexicon-review"}, {"title", "词库学习"}, {"icon", "book.closed"}, {"group", "extensions"},
                    {"subpages", Json::array({Json::array({"lexicons", "学习词库"})})}}); return value; }();
  std::unique_ptr<ChordPane> chord_pane;
  std::unique_ptr<StatisticsPane> statistics_pane;
  std::unique_ptr<PracticePane> practice_pane;
  std::unique_ptr<LexiconHost> lexicon_host; // outlives the page: the review window and a round of scoring go on
  std::unique_ptr<LexiconReview> lexicon_review;
  std::unique_ptr<LexiconPane> lexicon_pane;
  GtkWidget *window = nullptr, *root = nullptr, *content = nullptr,
            *sidebar = nullptr, *feedback = nullptr;
  std::string route = "core.rimes", subpage = "about", message;
  std::string gateway_client = "cursor";
  ClaudeWorker claude_worker;
  std::shared_ptr<std::atomic<bool>> claude_cancel;
  bool claude_busy = false, claude_login_running = false, claude_checked = false, claude_feedback_error = false;
  std::optional<bool> claude_authenticated;
  ClaudeError claude_error = ClaudeError::Missing;
  std::filesystem::path claude_test_executable;
  std::uint64_t claude_generation = 0;
  std::string claude_feedback;
  CodexWorker codex_worker;
  std::shared_ptr<std::atomic<bool>> codex_cancel;
  bool codex_busy = false, codex_login_running = false, codex_checked = false, codex_credential = false;
  bool codex_test_no_browser = false, codex_feedback_error = false;
  std::filesystem::path codex_test_executable;
  CodexError codex_error = CodexError::Missing;
  std::uint64_t codex_generation = 0;
  std::string codex_feedback, codex_url;
#ifdef RIMES_GATEWAY_CLIPBOARD
  std::unique_ptr<rimes::capsule::DesktopClipboard> gateway_clipboard;
#endif
  std::map<std::string, GtkWidget *> navigation;
  std::map<std::string, GtkWidget *> shortcut_buttons;
  GtkWidget *shortcut_status = nullptr;
  std::string recording_action, recording_token;
  bool recording_ready = false;
  uint64_t page_revision = 0;
  guint shortcut_poll = 0;
  std::unique_ptr<rimes::capsule::cloud::SettingsSection> capsule_sync;
  std::unique_ptr<rimes::account::AccountPane> account_pane;
  bool rendering = false, busy = false;
  bool application_window = false;
  GSubprocess *operation = nullptr;
  GCancellable *cancel = g_cancellable_new();
  std::shared_ptr<std::atomic<bool>> alive =
      std::make_shared<std::atomic<bool>>(true);
  ~Settings() {
    alive->store(false);
    capsule_sync.reset();
    account_pane.reset();
    chord_pane.reset();
    statistics_pane.reset();
    practice_pane.reset();
    CloseLexicon();
    codex_worker.Shutdown();
    claude_worker.Shutdown();
#ifdef RIMES_GATEWAY_CLIPBOARD
    gateway_clipboard.reset();
#endif
    if (window) {
      g_signal_handlers_disconnect_by_data(window, this);
      gtk_widget_destroy(window);
      window = nullptr;
    }
    if (shortcut_poll) g_source_remove(shortcut_poll);
    if (operation) {
      g_subprocess_force_exit(operation);
      g_object_unref(operation);
    }
    g_cancellable_cancel(cancel);
    g_object_unref(cancel);
  }
  // The label ellipsizes, so its tooltip carries the full message; both are
  // written together so the tooltip never shows an older message.
  static void SetFeedbackTooltip(GtkWidget *label, const std::string &text) {
    gtk_widget_set_tooltip_text(label, text.empty() ? nullptr : text.c_str());
  }
  void Message(const std::string &text) {
    message = text;
    if (feedback) {
      gtk_label_set_text(GTK_LABEL(feedback), text.c_str());
      SetFeedbackTooltip(feedback, text);
    }
  }
  template <class F> void Try(F action) {
    try {
      action();
    } catch (const std::exception &) {
      Message("操作未完成，请检查设置、权限或网络后重试；原数据已保留。");
    }
  }
  void Save(Json next, const std::map<std::string, std::string> &secrets = {}) {
    const bool cleaned = config.Save(next, saved.at("revision"), secrets);
    saved = config.Load();
    Theme(saved.at("theme"));
    if (lexicon_review) lexicon_review->Refresh();
    Message(cleaned ? "已保存" : "已保存；旧密钥清理未完成，请检查目录权限。");
  }
  void Build(bool offscreen, GtkApplication *application = nullptr) {
    rendering = offscreen;
    application_window = application != nullptr;
    if (offscreen)
      g_object_set(gtk_settings_get_default(), "gtk-enable-animations", FALSE,
                   nullptr);
    Theme(saved.at("theme"));
#ifdef RIMES_GATEWAY_CLIPBOARD
    gateway_clipboard = std::make_unique<rimes::capsule::DesktopClipboard>([](auto, auto, auto) {}, [](auto) {});
    gateway_clipboard->Configure(false, false);
#endif
    window = offscreen ? gtk_offscreen_window_new()
                       : application ? gtk_application_window_new(application) : gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window), "XSIME 设置");
    gtk_window_set_default_size(GTK_WINDOW(window), Metric("settingsWidth"),
                                Metric("settingsHeight"));
    gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
    g_signal_connect(window, "delete-event", G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer data) -> gboolean {
      auto* self = static_cast<Settings*>(data);
      return (self->chord_pane && !self->chord_pane->CanLeave()) || (self->practice_pane && !self->practice_pane->CanLeave());
    }), this);
    // GtkOffscreenWindow can allocate its minimum instead of the requested
    // default after a page switch. A render fixture has an exact canvas;
    // interactive windows retain their independent resizable minimum.
    gtk_widget_set_size_request(window, offscreen ? Metric("settingsWidth") : 860,
                                offscreen ? Metric("settingsHeight") : 600);
    GdkGeometry geometry{};
    geometry.min_width = 860;
    geometry.min_height = 600;
    gtk_window_set_geometry_hints(GTK_WINDOW(window), nullptr, &geometry,
                                  GDK_HINT_MIN_SIZE);
    g_signal_connect(window, "destroy",
                     G_CALLBACK(+[](GtkWidget *, gpointer p) {
                       auto *self = static_cast<Settings *>(p);
                       self->alive->store(false);
                       self->capsule_sync.reset();
                       if (self->account_pane) self->account_pane->OutOfSight();
                       self->account_pane.reset();
                       self->chord_pane.reset();
                       self->statistics_pane.reset();
                       self->practice_pane.reset();
                       self->CloseLexicon();
                       self->window = nullptr;
                       if (!self->rendering && !self->application_window)
                         gtk_main_quit();
                     }),
                     this);
    root = Class(Column(0), "settings");
    gtk_container_add(GTK_CONTAINER(window), root);
    auto *titlebar = gtk_event_box_new();
    gtk_widget_set_size_request(titlebar, -1, 28);
    gtk_widget_add_events(titlebar, GDK_BUTTON_PRESS_MASK);
    g_signal_connect(
        titlebar, "button-press-event",
        G_CALLBACK(+[](GtkWidget *, GdkEventButton *e, gpointer p) -> gboolean {
          if (e->button == 1)
            gtk_window_begin_move_drag(
                GTK_WINDOW(static_cast<Settings *>(p)->window), 1, e->x_root,
                e->y_root, e->time);
          return TRUE;
        }),
        this);
    if (!offscreen) {
      auto *bar = Row(6);
      gtk_widget_set_margin_start(bar, 10);
      gtk_widget_set_valign(bar, GTK_ALIGN_CENTER);
      Add(bar, IconButton("xmark", "关闭设置",
                          [this] { if ((!chord_pane || chord_pane->CanLeave()) && (!practice_pane || practice_pane->CanLeave())) gtk_widget_destroy(window); }));
      Add(bar, Label("XSIME 设置", "tiny"), true);
      gtk_container_add(GTK_CONTAINER(titlebar), bar);
    }
    Add(root, titlebar);
    auto *body = Row(0);
    Add(root, body, true);
    auto *scroll = Class(gtk_scrolled_window_new(nullptr, nullptr), "sidebar");
    gtk_widget_set_size_request(scroll, Metric("sidebarWidth") + 1, -1);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    Add(body, scroll);
    sidebar = Column(4);
    gtk_widget_set_margin_top(sidebar, 16);
    gtk_widget_set_margin_start(sidebar, 12);
    gtk_widget_set_margin_end(sidebar, 12);
    gtk_widget_set_margin_bottom(sidebar, 16);
    gtk_container_add(GTK_CONTAINER(scroll), sidebar);
    auto *group = Label("设置", "sidebar-heading");
    gtk_widget_set_margin_start(group, 8);
    gtk_widget_set_size_request(group, -1, 19);
    Add(sidebar, group);
    for (const auto &r : routes) {
      const std::string id = r.at("id"), title = r.at("title"),
                        icon = r.at("icon");
      auto *button = Button("", [this, id] { Select(id); }, "navigation");
      gtk_container_remove(GTK_CONTAINER(button),
                           gtk_bin_get_child(GTK_BIN(button)));
      auto *row = Row(8);
      gtk_widget_set_margin_start(row, 10);
      gtk_widget_set_margin_end(row, 10);
      auto *glyph = Icon(icon);
      gtk_widget_set_valign(glyph, GTK_ALIGN_CENTER);
      Add(row, glyph);
      Add(row, Label(title), true);
      gtk_container_add(GTK_CONTAINER(button), row);
      atk_object_set_name(gtk_widget_get_accessible(button), title.c_str());
      Add(sidebar, button);
      navigation[id] = button;
    }
    content = Column(0);
    Add(body, content, true);
    Select(route, subpage);
    if (!offscreen) shortcut_poll = g_timeout_add_seconds(2, +[](gpointer data) -> gboolean {
      auto* self = static_cast<Settings*>(data);
      if (self->alive->load() && self->route == "core.buffer") self->ShortcutStatus();
      if (self->alive->load() && self->capsule_sync) self->capsule_sync->Refresh();
      if (self->alive->load()) self->FollowProviders();
      return G_SOURCE_CONTINUE;
    }, this);
  }
  // Signing in and out changes the Provider list, whichever page is open.
  void FollowProviders() {
    try {
      auto now = config.Load();
      if (now.at("revision") == saved.at("revision")) return;
      const auto is_there = [](const Json &value) {
        const auto &list = value.at("providers");
        return std::any_of(list.begin(), list.end(), IsBuiltInAI);
      };
      const bool is_shown = route == "core.connectors" && subpage == "ai-model" && is_there(now) != is_there(saved);
      saved = std::move(now);
      if (is_shown) Select(route, subpage);
    } catch (const std::exception &) {
    } // the next look may see it
  }
  const Json &Route() const {
    for (const auto &r : routes)
      if (r.at("id") == route)
        return r;
    throw std::runtime_error("Unknown route");
  }
  void Select(std::string next, std::string page = "") {
    if (chord_pane && !chord_pane->CanLeave()) return;
    if (practice_pane && !practice_pane->CanLeave()) return;
    chord_pane.reset();
    statistics_pane.reset();
    practice_pane.reset();
    capsule_sync.reset();
    using rimes::account::AccountPane;
    // The same page may only be drawn anew.
    if (account_pane && (next != "core.account" || AccountPane::PageNamed(page) != account_pane->Shown())) account_pane->OutOfSight();
    account_pane.reset();
    lexicon_pane.reset();
    if (lexicon_review && !packages.Inspect(rimes::lexicon::kPluginID).enabled) lexicon_review.reset();
    StopShortcutRecording();
#ifdef RIMES_GATEWAY_CLIPBOARD
    if (gateway_clipboard) gateway_clipboard->CancelWrites();
#endif
    ++page_revision;
    shortcut_buttons.clear(); shortcut_status = nullptr;
    if (next == "extension.statistics" && page == "test-results") { next = "extension.typing-speed"; page = "history"; }
    route = std::move(next);
    const auto &r = Route();
    subpage = page.empty() ? r.at("subpages")[0][0].get<std::string>() : page;
    for (const auto &[id, button] : navigation) {
      auto *style = gtk_widget_get_style_context(button);
      if (id == route)
        gtk_style_context_add_class(style, "selected");
      else
        gtk_style_context_remove_class(style, "selected");
    }
    Clear(content);
    feedback = nullptr;
    auto *tabs = Class(Row(0), "tabs");
    gtk_widget_set_size_request(tabs, -1, Metric("tabsHeight"));
    auto *segments = Row(0);
    gtk_widget_set_margin_start(segments, 24);
    gtk_widget_set_valign(segments, GTK_ALIGN_CENTER);
    Add(tabs, segments);
    for (const auto &p : r.at("subpages")) {
      const std::string id = p[0], title = p[1];
      auto *b = Button(title, [this, id] { Select(route, id); }, "segment");
      if (id == subpage)
        Class(b, "selected");
      Add(segments, b);
    }
    std::string breadcrumb = r.at("title");
    for (const auto& page : r.at("subpages")) if (page[0] == subpage && page[1] != r.at("title")) breadcrumb += " · " + page[1].get<std::string>();
    feedback = Label(message.empty() ? breadcrumb : message, "tiny");
    gtk_label_set_xalign(GTK_LABEL(feedback), 1);
    // A long validation message must not change the native window geometry.
    gtk_label_set_ellipsize(GTK_LABEL(feedback), PANGO_ELLIPSIZE_END);
    SetFeedbackTooltip(feedback, message);
    gtk_widget_set_margin_start(feedback, 16);
    gtk_widget_set_margin_end(feedback, 24);
    Add(tabs, feedback, true);
    Add(content, tabs);
    auto *scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    Add(content, scroll, true);
    auto *body = Column(8);
    gtk_widget_set_halign(body, GTK_ALIGN_START);
    gtk_widget_set_size_request(body, Metric("contentWidth"), -1);
    gtk_widget_set_margin_start(body, 24);
    gtk_widget_set_margin_end(body, 24);
    gtk_widget_set_margin_bottom(body, 22);
    gtk_widget_set_margin_top(body, route.rfind("extension.", 0) == 0 ? 0 : 18);
    gtk_container_add(GTK_CONTAINER(scroll), body);
    if (route == "extension.fly-chord-learning") {
      chord_pane = std::make_unique<ChordPane>(GTK_WINDOW(window), subpage, rendering,
          [this] { saved = config.Load(); });
      Add(body, chord_pane->Widget());
    } else if (route == "extension.typing-speed" || (route == "extension.statistics" && subpage == "test-results")) {
      gtk_widget_set_margin_start(body, 0); gtk_widget_set_margin_end(body, 0); gtk_widget_set_margin_bottom(body, 0);
      gtk_widget_set_size_request(body, 698, -1);
      practice_pane = std::make_unique<PracticePane>(GTK_WINDOW(window), subpage, saved.at("theme"), rendering);
      Add(body, practice_pane->Widget());
    } else if (route == "extension.statistics") {
      statistics_pane = std::make_unique<StatisticsPane>(GTK_WINDOW(window), subpage, saved.at("theme"), rendering,
          Json::object(), [this] { saved = config.Load(); });
      Add(body, statistics_pane->Widget());
    } else if (route == "extension.lexicon-review") {
      Lexicon();
      lexicon_pane = std::make_unique<LexiconPane>(GTK_WINDOW(window), *lexicon_host, [this](const std::string& dictionary) {
        if (!lexicon_review) lexicon_review = std::make_unique<LexiconReview>(*lexicon_host);
        lexicon_review->Show(dictionary);
      }, [this](const std::string& text) { Message(text); });
      Add(body, lexicon_pane->Widget());
    } else if (route == "core.account") {
      account_pane = std::make_unique<rimes::account::AccountPane>(GTK_WINDOW(window), rimes::account::AccountPane::PageNamed(subpage), rimes::account::AccountPane::Host{
          [this] { return UseOfBuiltInAI(saved, [this](const std::string& id) { return packages.Inspect(id).enabled; }); },
          [this] { Try([&] { auto next = saved; UseBuiltInAI(next); Save(next); }); },
          [this] { Select("core.plugins", "buffer-plugins"); },
          [this] { FollowProviders(); }}, rendering);
      Add(body, account_pane->Widget());
    } else if (route == "core.plugins")
      Plugins(body);
    else if (route == "core.connectors" && subpage == "ai-model")
      Connectors(body);
    else if (route == "core.connectors" && subpage == "local-gateway")
      Gateway(body);
    else if (route == "core.appearance")
      Appearance(body);
    else if (route == "core.capsule")
        Capsule(body);
    else if (route == "core.buffer")
      Buffer(body);
    else if (route == "core.input-method") {
      Add(body, Label(subpage == "encoding" ? "输入方案" : "词库", "section"));
      Add(body, Button("导入与管理…", [this] { Launch("rimes-schemes"); }));
      Add(body, Label("导入方案和移除方案均保留学习记录。", "caption"));
      if (subpage == "encoding") { BuiltInSchemes(body); InputHabits(body); }
    } else if (route == "core.rimes" && (subpage == "readme" || subpage == "license")) {
      auto* document = gtk_text_view_new();
      gtk_text_view_set_editable(GTK_TEXT_VIEW(document), FALSE);
      gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(document), FALSE);
      gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(document), GTK_WRAP_WORD_CHAR);
      gtk_widget_set_size_request(document, Metric("contentWidth"), -1);
      const auto& text = subpage == "license" ? rimes::documents::License() : rimes::documents::Readme();
      gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(document)), text.c_str(), -1);
      auto* document_scroll = gtk_scrolled_window_new(nullptr, nullptr);
      gtk_widget_set_size_request(document_scroll, Metric("contentWidth"), 500);
      gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(document_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
      gtk_container_add(GTK_CONTAINER(document_scroll), document);
      Add(body, document_scroll, true);
    } else if (route == "core.rimes") {
      auto* hero = Class(Row(20), "settings-hero");
      auto* logo = gtk_image_new_from_icon_name("rimes", GTK_ICON_SIZE_DIALOG);
      gtk_image_set_pixel_size(GTK_IMAGE(logo), 88); Add(hero, logo);
      auto* identity = Column(6);
      Add(identity, Label("XSIME", "heading"));
      Add(identity, Label("世界对智者太过挑剔\n好奇的人需要朋友", "section"));
      Add(identity, Label("The world is too hard on the wise.\nCurious minds need friends.", "caption"));
      Add(hero, identity, true); Add(body, hero);
      Add(body, Label(std::string("版本 ") + RIMES_PRODUCT_VERSION + " · 学术海 · librime", "caption"));
      for (const auto& link : std::vector<std::pair<const char*, const char*>>{
            {"官网 · xsime.com", "https://xsime.com"}, {"邮箱 · pm@scholay.com", "mailto:pm@scholay.com"},
            {"开源项目 · scholay-xsime / xsime", "https://github.com/scholay-xsime/xsime"},
            {"README", "https://github.com/scholay-xsime/xsime/blob/main/README.md"},
            {"Apache License 2.0", "https://github.com/scholay-xsime/xsime/blob/main/LICENSE"}})
        Add(body, gtk_link_button_new_with_label(link.second, link.first));
      Add(body, Button("检查更新…", [this] { ShowApplicationUpdate(GTK_WINDOW(window)); }));
    } else if (route == "core.maintenance" && subpage == "logs-data") {
      Add(body, Label("用户词库、学习记录和工作台数据", "section"));
      Add(body, Button("打开数据目录…", [this] { OpenPath(UserRoot()); }));
      Add(body, Button("重新加载设置", [this] {
            Try([&] {
              saved = config.Load();
              Select(route, subpage);
              Message("已重新加载");
            });
          }));
    } else {
      Add(body, Label("此页面随对应 Linux 模块接入。", "caption"));
    }
    gtk_widget_show_all(content);
  }
  void Lexicon() {
    if (lexicon_host) return;
    lexicon_host = std::make_unique<LexiconHost>(UserRoot());
    lexicon_host->rendering = rendering;
    lexicon_host->enabled = [this](const std::string& id) { return packages.Inspect(id).enabled; };
    lexicon_host->preferences.changed = [this] {
      saved = config.Load();
      if (lexicon_review) lexicon_review->Refresh();
    };
  }
  void CloseLexicon() {
    lexicon_pane.reset();
    lexicon_review.reset();
    lexicon_host.reset();
  }
  void BuiltInSchemes(GtkWidget* body) {
    auto* grid = gtk_grid_new(); gtk_grid_set_row_spacing(GTK_GRID(grid), 8); gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    const std::vector<std::pair<const char*, const char*>> schemes = {{"rime_ice", "雾凇全拼"}, {"double_pinyin", "自然码双拼"}, {"double_pinyin_flypy", "小鹤双拼"},
      {"wubi86", "五笔 86"}, {"lingxi_wubi", "犀术五笔"}, {"english", "英文"}, {"isaac2026", "isaac2026"}};
    const auto revision = page_revision; auto life = alive;
    std::vector<std::pair<std::string, GtkWidget*>> buttons;
    int index = 0;
    for (const auto& scheme : schemes) {
      const std::string id = scheme.first;
      auto* card = Button(scheme.second, [this, id, life, revision] {
        if (rendering) return;
        ChordCall({{"op", "selectBuiltin"}, {"schema", id}}, cancel, [this, life, revision](Json value) {
          if (!life->load() || revision != page_revision) return;
          Message(value.value("ok", false) ? "已选择方案，当前组字完成后切换" : value.value("message", std::string("输入法服务暂不可用，请先启用输入法")));
          if (value.value("ok", false)) Select(route, subpage);
        });
      }, "choice-card");
      gtk_widget_set_size_request(card, 210, 68);
      gtk_grid_attach(GTK_GRID(grid), card, index % 3, index / 3, 1, 1); ++index;
      buttons.emplace_back(id, card);
    }
    Add(body, grid);
    if (!rendering) ChordCall({{"op", "status"}}, cancel, [this, life, revision, buttons](Json value) {
      if (!life->load() || revision != page_revision || !value.value("ok", false)) return;
      auto selected = value.value("selectedSchema", std::string("rime_ice"));
      if (selected.empty()) selected = "rime_ice";
      for (const auto& [id, card] : buttons)
        if (id == selected || (id == "isaac2026" && rimes::chord::IsChordSchema(selected))) Class(card, "selected");
    });
  }
  void InputHabits(GtkWidget* body) {
    Add(body, Label("方案输入习惯", "section"));
    Add(body, Label("按方案独立保存，组字结束后应用。“跟随方案”撤销覆盖，原 YAML 文件保持不变。", "caption"));
    try {
      auto build = UserRoot() / "build";
      std::string prefix = "builtin";
      if (auto active = rimes::schemes::Library(UserRoot() / "schemes").Active()) {
        build = active->resources / "build"; prefix = active->package.id;
      }
      if (!std::filesystem::is_directory(build)) { Add(body, Label("完成方案部署后可在这里调整输入习惯。", "caption")); return; }
      std::size_t profiles = 0;
      for (const auto& entry : std::filesystem::directory_iterator(build)) {
        const auto filename = entry.path().filename().string();
        if (!entry.is_regular_file() || filename.size() < 13 || filename.substr(filename.size() - 12) != ".schema.yaml" || entry.file_size() > 1024 * 1024) continue;
        if (++profiles > 64) break;
        const auto schema = YAML::LoadFile(entry.path().string());
        const auto id = schema["schema"]["schema_id"].as<std::string>("");
        const auto switches = schema["switches"];
        if (!rimes::schemes::ValidID(id) || !switches.IsSequence()) continue;
        const auto scope = prefix + ":" + id;
        bool heading = false;
        std::set<std::string> names;
        for (std::size_t i = 0; i < switches.size() && i < 128; ++i) {
          const auto option = switches[i], states = option["states"];
          const auto name = option["name"].as<std::string>("");
          if (!xsime::input::ConfigurableName(name) || !states.IsSequence() || states.size() != 2 || !names.insert(name).second) continue;
          const auto off = states[0].as<std::string>(""), on = states[1].as<std::string>("");
          if (off.empty() || on.empty()) continue;
          if (!heading) { Add(body, Label(schema["schema"]["name"].as<std::string>(id), "section")); heading = true; }
          auto* row = Row(); Add(row, Label(off + " / " + on), true);
          auto* combo = gtk_combo_box_text_new();
          for (const auto& title : {std::string("跟随方案"), off, on}) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), title.c_str());
          const auto values = saved.at("inputOptions").value(scope, Json::object());
          gtk_combo_box_set_active(GTK_COMBO_BOX(combo), values.contains(name) ? (values.at(name).get<bool>() ? 2 : 1) : 0);
          struct Context { Settings* owner; std::string scope, name; };
          auto* context = new Context{this, scope, name};
          g_signal_connect_data(combo, "changed", G_CALLBACK(+[](GtkComboBox* control, gpointer data) {
            auto* item = static_cast<Context*>(data); auto* self = item->owner;
            const auto before = self->saved.at("inputOptions").value(item->scope, Json::object());
            try {
              auto next = self->saved;
              auto& values = next["inputOptions"][item->scope];
              if (!values.is_object()) values = Json::object();
              const auto selected = gtk_combo_box_get_active(control);
              if (selected == 0) values.erase(item->name); else values[item->name] = selected == 2;
              self->Save(next);
            } catch (...) {
              self->Message("设置未保存，请重新加载后再试。原配置保持不变。");
              g_signal_handlers_block_matched(control, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, data);
              gtk_combo_box_set_active(control, before.contains(item->name) ? (before.at(item->name).get<bool>() ? 2 : 1) : 0);
              g_signal_handlers_unblock_matched(control, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, data);
            }
          }), context, +[](gpointer data, GClosure*) { delete static_cast<Context*>(data); }, GConnectFlags(0));
          Add(row, combo); Add(body, row);
        }
      }
    } catch (...) { Add(body, Label("无法读取已部署方案；现有输入不受影响。", "caption")); }
  }

  void OpenPath(const std::filesystem::path &path) {
    gchar *uri = g_filename_to_uri(path.c_str(), nullptr, nullptr);
    if (!uri) {
      Message("无法打开目录");
      return;
    }
    GError *error = nullptr;
    if (!g_app_info_launch_default_for_uri(uri, nullptr, &error))
      Message("未找到可用的文件管理器");
    g_clear_error(&error);
    g_free(uri);
  }
  void Launch(const char *program) {
    GError *error = nullptr;
    auto *proc = g_subprocess_new(G_SUBPROCESS_FLAGS_STDERR_SILENCE, &error,
                                  program, nullptr);
    if (!proc)
      Message("功能尚未安装，请检查程序版本");
    else
      g_object_unref(proc);
    g_clear_error(&error);
  }
  void PackageAction(const std::string &id, const std::string &action) {
    if (busy)
      return;
    Try([&] {
      const auto view = packages.Inspect(id);
      const auto command =
          Json{{"op", action}, {"id", id}, {"grant", view.grant}}.dump();
      auto binary =
          std::filesystem::read_symlink("/proc/self/exe").parent_path() /
          "rimes-plugins";
      GError *error = nullptr;
      operation =
          g_subprocess_new(GSubprocessFlags(G_SUBPROCESS_FLAGS_STDIN_PIPE |
                                            G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                            G_SUBPROCESS_FLAGS_STDERR_SILENCE),
                           &error, binary.c_str(), "--request", nullptr);
      if (!operation) {
        g_clear_error(&error);
        throw std::runtime_error("Companion unavailable");
      }
      busy = true;
      Message("正在处理…");
      struct Completion {
        Settings *owner;
        std::shared_ptr<std::atomic<bool>> alive;
      };
      auto *completion = new Completion{this, alive};
      g_subprocess_communicate_utf8_async(
          operation, command.c_str(), cancel,
          +[](GObject *source, GAsyncResult *result, gpointer data) {
            std::unique_ptr<Completion> done(static_cast<Completion *>(data));
            gchar *output = nullptr;
            GError *error = nullptr;
            bool ok = g_subprocess_communicate_utf8_finish(
                G_SUBPROCESS(source), result, &output, nullptr, &error);
            if (done->alive->load()) {
              auto *self = done->owner;
              self->busy = false;
              g_clear_object(&self->operation);
              try {
                ok = ok && output && strlen(output) < 2 * 1024 * 1024 &&
                     Json::parse(output).value("ok", false);
              } catch (...) {
                ok = false;
              }
              self->message =
                  ok ? "插件状态已更新" : "操作未完成，请刷新状态后重试";
              self->Select(self->route, self->subpage);
            }
            g_clear_error(&error);
            g_free(output);
          },
          completion);
    });
  }
  void Configure(const std::string &id) {
    if (id == rimes::lexicon::kPluginID) return Select("extension.lexicon-review"); // names the receiver of the words
    Try([&] {
      auto *dialog = gtk_dialog_new_with_buttons(
          "插件设置", GTK_WINDOW(window), GTK_DIALOG_MODAL, "恢复默认", 1,
          "取消", GTK_RESPONSE_CANCEL, "保存", GTK_RESPONSE_ACCEPT, nullptr);
      gtk_window_set_default_size(GTK_WINDOW(dialog), 610, 240);
      Form form(PluginFields(id, saved), config.Plugin(id));
      gtk_widget_set_margin_start(form.Widget(), 18);
      gtk_widget_set_margin_end(form.Widget(), 18);
      gtk_widget_set_margin_top(form.Widget(), 18);
      gtk_widget_set_margin_bottom(form.Widget(), 18);
      gtk_container_add(
          GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))),
          form.Widget());
      if (id == "builtin.apple-translation") {
        auto* resources = Button("语言资源…", [dialog] { TranslationResources(GTK_WINDOW(dialog)); });
        gtk_widget_set_margin_start(resources, 18);
        gtk_widget_set_margin_end(resources, 18);
        gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), resources);
      }
      for (const auto &field : PluginFields(id))
        if (field.kind == FieldKind::Secret) {
          auto *clear = Button("清除密钥…", [this, dialog, id, field = field.id] {
            if (Confirm(GTK_WINDOW(dialog), "清除此插件的 API Key？", "其他设置不变。"))
              Try([&] { config.SavePluginSecret(id, field, ""); Save(saved); });
          });
          gtk_widget_set_margin_start(clear, 18);
          gtk_widget_set_margin_end(clear, 18);
          gtk_widget_set_sensitive(clear, !config.PluginSecret(id, field.id).empty());
          gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), clear);
        }
      gtk_widget_show_all(dialog);
      const auto response = gtk_dialog_run(GTK_DIALOG(dialog));
      try {
        if (response == GTK_RESPONSE_ACCEPT) {
          auto next = saved;
          next["plugins"][id] = form.Values();
          for (const auto &field : PluginFields(id))
            if (field.kind == FieldKind::Secret && !form.Secret(field.id).empty()) {
              if (id == "builtin.scholay")
                if (const auto problem = rimes::reference::KeyProblem(form.Secret(field.id)))
                  throw std::runtime_error(*problem);
              config.SavePluginSecret(id, field.id, form.Secret(field.id));
            }
          Save(next);
        } else if (response == 1 &&
                   Confirm(GTK_WINDOW(dialog), "恢复此插件的默认设置？",
                           "连接器与已保存的 API Key 保留。")) {
          auto next = saved;
          next["plugins"].erase(id);
          Save(next);
        }
      } catch (...) {
        gtk_widget_destroy(dialog);
        throw;
      }
      gtk_widget_destroy(dialog);
    });
  }
  void PickPackage(bool uninstall) {
    auto *dialog = gtk_dialog_new_with_buttons(
        uninstall ? "卸载官方插件" : "安装官方插件", GTK_WINDOW(window),
        GTK_DIALOG_MODAL, "取消", GTK_RESPONSE_CANCEL, "确认",
        GTK_RESPONSE_ACCEPT, nullptr);
    auto *choice = gtk_combo_box_text_new();
    int count = 0;
    for (const auto &p : packages.Entries())
      if (p.available && p.installed == uninstall) {
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(choice), p.id.c_str(),
                                  p.name.c_str());
        ++count;
      }
    gtk_combo_box_set_active(GTK_COMBO_BOX(choice), 0);
    atk_object_set_name(gtk_widget_get_accessible(choice), "官方插件");
    gtk_container_add(
        GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), choice);
    gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT,
                                      count > 0);
    gtk_widget_show_all(dialog);
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
      const char *value = gtk_combo_box_get_active_id(GTK_COMBO_BOX(choice));
      if (value) {
        const std::string id = value;
        if (uninstall)
          PackageAction(id, "uninstall");
        else {
          const auto catalog = OfficialCatalog();
          bool bundled = false;
          for (const auto &e : catalog.at("plugins"))
            if (e.at("id") == id)
              bundled =
                  e.at("platforms").at("linux").at("distribution") == "bundled";
          PackageAction(id, bundled ? "restore-bundled" : "install");
        }
      }
    }
    gtk_widget_destroy(dialog);
  }
  GtkWidget *Card(const PackageView &p) {
    const auto &identity = Visuals().at("plugins").at(p.id);
    auto *box = Class(Column(5), "card");
    gtk_widget_set_size_request(box, 211, Metric("cardHeight"));
    auto *inner = Column(5);
    gtk_widget_set_margin_start(inner, 10);
    gtk_widget_set_margin_end(inner, 10);
    gtk_widget_set_margin_top(inner, 9);
    gtk_widget_set_margin_bottom(inner, 9);
    Add(box, inner, true);
    auto *top = Row(4);
    auto *tile = Class(gtk_event_box_new(), "icon-tile");
    gtk_widget_set_size_request(tile, 30, 30);
    auto *icon = Icon(identity.at("icon"), 19);
    gtk_widget_set_halign(icon, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(icon, GTK_ALIGN_CENTER);
    gtk_container_add(GTK_CONTAINER(tile), icon);
    Add(top, tile);
    Add(top, Label(""), true);
    Add(top, IconButton("info.circle", "查看" + p.name + "详情", [this, p] {
          Message(
              p.name + " · " + p.version + " · " +
              (p.available ? (p.installed ? "已安装" : "未安装") : p.error));
        }));
    if (p.id == "builtin.apple-translation" && !p.installed)
      Add(top, IconButton("gearshape", "本地翻译语言资源", [this] { TranslationResources(GTK_WINDOW(window)); }));
    if (p.installed && !PluginFields(p.id).empty())
      Add(top, IconButton("gearshape", "配置" + p.name,
                          [this, p] { Configure(p.id); }));
    Add(inner, top);
    Add(inner, Label(identity.at("name"), "name"));
    Add(inner, Label("出品方 · " + identity.at("producer").get<std::string>(),
                     "tiny"));
    auto *bottom = Row(6);
    Add(bottom,
        Label(!p.available   ? "尚未适配 Linux"
              : !p.installed ? "未安装"
              : p.enabled    ? "已启用"
                             : "已停用",
              "tiny"),
        true);
    if (p.installed) {
      auto *toggle = gtk_switch_new();
      gtk_widget_set_valign(toggle, GTK_ALIGN_CENTER);
      gtk_switch_set_active(GTK_SWITCH(toggle), p.enabled);
      atk_object_set_name(gtk_widget_get_accessible(toggle),
                          ("启用" + p.name).c_str());
      struct Toggle {
        Settings *self;
        PackageView view;
      };
      auto *data = new Toggle{this, p};
      g_signal_connect_data(
          toggle, "state-set",
          G_CALLBACK(
              +[](GtkSwitch *, gboolean state, gpointer pointer) -> gboolean {
                auto data = *static_cast<Toggle *>(pointer);
                data.self->PackageAction(data.view.id,
                                         state ? "enable" : "disable");
                return TRUE;
              }),
          data,
          +[](gpointer p, GClosure *) { delete static_cast<Toggle *>(p); },
          GConnectFlags(0));
      Add(bottom, toggle);
    } else {
      auto *install =
          IconButton("arrow.down.circle", "安装" + p.name, [this, p] {
            PackageAction(p.id, p.bundled ? "restore-bundled" : "install");
          });
      gtk_widget_set_sensitive(install, p.available && !busy);
      Add(bottom, install);
    }
    Add(inner, bottom);
    return box;
  }
  void Plugins(GtkWidget *body) {
    if (subpage == "all" || subpage == "buffer-plugins") {
      auto *actions = Row(6);
      Add(actions, Label(""), true);
      Add(actions, Button("安装…", [this] { PickPackage(false); }));
      Add(actions, Button("卸载…", [this] { PickPackage(true); }));
      Add(actions,
          Button("管理…", [this] { OpenPath(UserRoot() / "plugins"); }));
      gtk_widget_set_size_request(actions, Metric("contentWidth"), 16);
      gtk_widget_set_margin_bottom(actions, 8);
      Add(body, actions);
    }
    const std::vector<std::pair<std::string, std::string>> kinds{
        {"mailbox", "Mailbox 插件"},
        {"capsule", "Capsule 插件"},
        {"extension", "内置扩展"},
        {"buffer", "缓冲插件"}};
    const std::map<std::string, std::string> tabs{
        {"mailbox", "mailbox-plugins"},
        {"capsule", "capsule-plugins"},
        {"extension", "built-in-extensions"},
        {"buffer", "buffer-plugins"}};
    auto entries = packages.Entries();
    std::sort(entries.begin(), entries.end(),
              [](const PackageView &a, const PackageView &b) {
                auto folded = [](const std::string &text) {
                  gchar *value = g_utf8_casefold(text.c_str(), -1);
                  std::string result(value);
                  g_free(value);
                  return result;
                };
                return folded(a.name) < folded(b.name);
              });
    for (const auto &[kind, title] : kinds) {
      if (subpage != "all" && subpage != tabs.at(kind))
        continue;
      auto *label = Label(title, "section");
      gtk_widget_set_margin_top(label, 8);
      Add(body, label);
      auto *grid = gtk_grid_new();
      gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
      gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
      gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
      gtk_widget_set_size_request(grid, 650, -1);
      int index = 0;
      for (const auto &p : entries)
        if (p.kind == kind) {
          gtk_grid_attach(GTK_GRID(grid), Card(p), index % 3, index / 3, 1, 1);
          ++index;
        }
      Add(body, grid);
    }
  }
  void ProviderEditor(GtkWidget *body) {
    auto *panel = Class(Column(10), "panel");
    gtk_widget_set_size_request(panel, 650, -1);
    Add(body, panel);
    auto *row = Row(8);
    auto *choice = gtk_combo_box_text_new();
    for (const auto &p : saved.at("providers"))
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(choice),
                                p.at("id").get<std::string>().c_str(),
                                p.at("name").get<std::string>().c_str());
    gtk_combo_box_set_active_id(
        GTK_COMBO_BOX(choice),
        saved.at("activeProvider").get<std::string>().c_str());
    gtk_widget_set_size_request(choice, 236, -1);
    atk_object_set_name(gtk_widget_get_accessible(choice), "当前 Provider");
    Add(row, choice);
    Add(row, Button("新增", [this] {
          Try([&] {
            auto next = saved;
            auto p = FieldDefaults(ProviderFields());
            p["name"] = "新 Provider";
            p["id"] = RandomID();
            next["activeProvider"] = p["id"];
            next["providers"].push_back(p);
            Save(next);
            Select(route, subpage);
          });
        }));
    const bool built_in = AsksBuiltInAI(saved);
    auto *remove = Button("移除", [this] {
          Try([&] {
            if (!Confirm(GTK_WINDOW(window), "移除此 Provider？",
                         "此 Provider 的已保存密钥也会删除。"))
              return;
            auto next = saved;
            auto &list = next["providers"];
            list.erase(std::remove_if(list.begin(), list.end(),
                                      [&](const Json &p) {
                                        return p.at("id") ==
                                               saved.at("activeProvider");
                                      }),
                       list.end());
            next["activeProvider"] = list.empty() ? Json("") : list[0]["id"];
            Save(next);
            Select(route, subpage);
          });
        });
    gtk_widget_set_sensitive(remove, !built_in); // it is there for as long as the user is signed in
    Add(row, remove);
    Add(panel, row);
    g_signal_connect(choice, "changed",
                     G_CALLBACK(+[](GtkComboBox *combo, gpointer p) {
                       auto *self = static_cast<Settings *>(p);
                       const auto *id = gtk_combo_box_get_active_id(combo);
                       if (id)
                         self->Try([&] {
                           auto next = self->saved;
                           next["activeProvider"] = id;
                           self->Save(next);
                           self->Select(self->route, self->subpage);
                         });
                     }),
                     this);
    auto found = std::find_if(saved.at("providers").begin(),
                              saved.at("providers").end(), [&](const Json &p) {
                                return p.at("id") == saved.at("activeProvider");
                              });
    if (found == saved.at("providers").end()) {
      Add(panel,
          Label("添加 Provider 后配置 API 地址、模型和密钥。", "caption"));
      return;
    }
    if (built_in) {
      Add(panel, Label("使用登录的账号，不用填 API Key。", "caption"));
      auto *actions = Row(8);
      Add(actions, Button("账号…", [this] { Select("core.account"); }));
      Add(panel, actions);
      return;
    }
    const auto id = found->at("id").get<std::string>();
    auto form = std::make_shared<Form>(ProviderFields(), *found);
    Add(panel, form->Widget());
    auto *actions = Row(8);
    Add(actions, Button("保存", [this, id, form] {
          Try([&] {
            auto next = saved;
            for (auto &p : next["providers"])
              if (p.at("id") == id) {
                auto fields = form->Values();
                for (auto it = fields.begin(); it != fields.end(); ++it)
                  p[it.key()] = it.value();
              }
            std::map<std::string, std::string> secret;
            const auto key = form->Secret("apiKey");
            if (!key.empty())
              secret[id] = key;
            Save(next, secret);
            form->ClearSecrets();
          });
        }));
    Add(actions, Button("清除密钥…", [this, id, form] {
          if (Confirm(GTK_WINDOW(window), "清除此 Provider 的 API Key？",
                      "普通设置和其他 Provider 不变。"))
            Try([&] {
              Save(saved, {{id, ""}});
              form->ClearSecrets();
            });
        }));
    Add(panel, actions);
    Add(panel, Label(found->contains("credential")
                         ? "密钥已保存；留空保持不变。"
                         : "尚未保存密钥；支持无需密钥的本机服务。",
                     "caption"));
  }
  void CopyGateway(bool supplementary) {
#ifdef RIMES_GATEWAY_CLIPBOARD
    Try([&] {
      saved = config.Load();
      if (!saved.at("gatewayEnabled").get<bool>()) { Message("本地网关已关闭"); return; }
      auto bearer = GatewayAccess().Current();
      auto value = GatewayConfiguration(gateway_client, saved.at("gatewayPort"), bearer, supplementary);
      auto life = alive;
      const auto revision = saved.at("revision").get<std::string>();
      const auto directory = UserRoot();
      const auto page = page_revision;
      const rimes::capsule::ClipboardArchive archive{
        {{"text/plain;charset=utf-8", value}, {"UTF8_STRING", value}}};
      bool queued = gateway_clipboard && gateway_clipboard->Restore(
        archive, true,
        [this, life, page](bool success) {
          auto* callback = new std::function<void()>([this, life, page, success] {
            if (life->load() && page_revision == page)
              Message(success ? "已复制配置，60 秒后清理本次复制" : "复制未完成，请检查桌面剪贴板权限或重新复制");
          });
          g_idle_add_full(G_PRIORITY_DEFAULT, +[](gpointer raw)->gboolean {
            (*static_cast<std::function<void()>*>(raw))(); return G_SOURCE_REMOVE;
          }, callback, +[](gpointer raw) { delete static_cast<std::function<void()>*>(raw); });
        }, [directory, revision, bearer, life](const auto& publish) {
          if (!life->load()) return;
          GatewayAccess(directory / "gateway").WithBearer(bearer, [&] {
            ConfigurationStore(directory / "configuration", false).WithGateway(revision, [&] {
              if (life->load()) publish();
            });
          });
        });
      rimes::capsule::EraseSecret(bearer);
      rimes::capsule::EraseSecret(value);
      Message(queued ? "正在复制配置…" : "复制未完成，请检查桌面剪贴板权限或重试");
    });
#else
    (void)supplementary;
    Message("复制网关配置需要 Linux 完整版的桌面剪贴板组件。");
#endif
  }
  void Gateway(GtkWidget* body) {
    const bool enabled = saved.at("gatewayEnabled");
    auto* row = Class(Row(10), "shortcut-row");
    gtk_widget_set_size_request(row, 650, 46);
    auto* tile = Class(gtk_event_box_new(), "gateway-icon-tile");
    gtk_widget_set_size_request(tile, 30, 30);
    gtk_widget_set_valign(tile, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_start(tile, 11);
    auto* glyph = Icon("network", 19);
    gtk_widget_set_halign(glyph, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(glyph, GTK_ALIGN_CENTER);
    gtk_container_add(GTK_CONTAINER(tile), glyph);
    Add(row, tile);
    auto* label = Label("启用本地网关", "name");
    gtk_widget_set_tooltip_text(label, "允许本机智能体通过标准 MCP / HTTP 推送待确认内容；配置仅指向 127.0.0.1。");
    Add(row, label, true);
    auto* toggle = gtk_switch_new();
    gtk_widget_set_valign(toggle, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_end(toggle, 10);
    atk_object_set_name(gtk_widget_get_accessible(toggle), "启用本地网关");
    gtk_switch_set_active(GTK_SWITCH(toggle), enabled);
    g_signal_connect(toggle, "state-set", G_CALLBACK(+[](GtkSwitch*, gboolean state, gpointer raw)->gboolean {
      auto* self = static_cast<Settings*>(raw);
      self->Try([&] { auto next = self->saved; next["gatewayEnabled"] = bool(state); self->Save(next); });
      // Rebuild after the emitting widget returns to GTK.
      auto life = self->alive;
      auto* callback = new std::function<void()>([self, life] { if (life->load() && self->route == "core.connectors" && self->subpage == "local-gateway") self->Select(self->route, self->subpage); });
      g_idle_add_full(G_PRIORITY_DEFAULT, +[](gpointer p)->gboolean { (*static_cast<std::function<void()>*>(p))(); return G_SOURCE_REMOVE; }, callback, +[](gpointer p) { delete static_cast<std::function<void()>*>(p); });
      return FALSE;
    }), this);
    Add(row, toggle);
    Add(body, row);
    auto* panel = Class(Column(10), "panel");
    gtk_widget_set_size_request(panel, 650, -1);
    gtk_widget_set_opacity(panel, enabled ? 1 : 0.55);
    auto* tabs = Class(Row(0), "gateway-tabs");
    gtk_box_set_homogeneous(GTK_BOX(tabs), TRUE);
    gtk_widget_set_size_request(tabs, 626, -1);
    for (const auto& client : GatewayClients()) {
      const std::string id = client.at("id"), title = client.at("title");
      auto* button = Button(title, [this, id] { gateway_client = id; Select(route, subpage); }, "segment");
      if (id == gateway_client) Class(button, "selected");
      gtk_widget_set_sensitive(button, enabled);
      Add(tabs, button, true);
    }
    Add(panel, tabs);
    std::string description;
    for (const auto& client : GatewayClients()) if (client.at("id") == gateway_client) description = client.at("detail");
    auto* detail = Class(Label(description, "caption"), "gateway-detail");
    gtk_widget_set_size_request(detail, 626, -1);
    gtk_label_set_line_wrap(GTK_LABEL(detail), TRUE);
    Add(panel, detail);
    auto section = [&](const char* title, const char* copy, bool supplementary) {
      auto* header = Row(12);
      gtk_widget_set_size_request(header, 626, -1);
      Add(header, Label(title, "name"), true);
      auto* button = Button(copy, [this, supplementary] { CopyGateway(supplementary); }, "gateway-copy");
      gtk_widget_set_sensitive(button, enabled);
      Add(header, button);
      Add(panel, header);
      // The preview never opens the token file.
      auto* preview = Class(Label(GatewayConfiguration(gateway_client, saved.at("gatewayPort"), "••••••••", supplementary)), "gateway-config");
      gtk_widget_set_size_request(preview, 626, -1);
      gtk_label_set_line_wrap(GTK_LABEL(preview), TRUE);
      gtk_label_set_line_wrap_mode(GTK_LABEL(preview), PANGO_WRAP_CHAR);
      gtk_label_set_selectable(GTK_LABEL(preview), TRUE);
      gtk_label_set_max_width_chars(GTK_LABEL(preview), 100);
      atk_object_set_name(gtk_widget_get_accessible(preview), supplementary ? "附加配置预览" : "网关配置预览");
      Add(panel, preview);
    };
    section("配置预览（令牌已脱敏）", "复制配置", false);
    if (gateway_client == "codex") section("环境变量（当前预览已脱敏）", "复制环境变量", true);
    if (gateway_client == "claudeCode") section("终端命令（可选，当前预览已脱敏）", "复制终端命令", true);
    Add(body, panel);
  }
  void StartClaude(bool login) {
    if (rendering) return;
    if (claude_cancel) claude_cancel->store(true);
    if (login && claude_login_running) {
      claude_feedback = "正在取消 Claude 登录…";
      if (route == "core.connectors") Select(route, subpage);
      return;
    }
    claude_cancel = std::make_shared<std::atomic<bool>>(false);
    claude_busy = true; claude_login_running = login;
    claude_feedback = login ? "正在启动 Claude Code 登录" : ""; claude_feedback_error = false;
    const auto generation = ++claude_generation;
    ClaudeRequest request; request.mode = login ? ClaudeMode::Login : ClaudeMode::Probe;
    request.timeout = login ? std::chrono::minutes(5) : std::chrono::seconds(4);
    request.executable = claude_test_executable;
    claude_worker.Run(request, claude_cancel, [this, life = alive, generation, login](ClaudeEvent event) {
      auto* callback = new std::function<void()>([this, life, generation, login, event = std::move(event)] {
        if (!life->load() || generation != claude_generation) return;
        if (login && !event.activity.empty()) claude_feedback = event.activity;
        if (event.finished) {
          claude_busy = claude_login_running = false; claude_checked = true;
          if (!login || event.error == ClaudeError::None || event.error == ClaudeError::LoginRequired) {
            claude_error = event.error;
            claude_authenticated = event.error == ClaudeError::None ? std::optional<bool>(true) :
              event.error == ClaudeError::LoginRequired ? std::optional<bool>(false) : std::nullopt;
          }
          if (login) {
            claude_feedback = event.error == ClaudeError::None ? "Claude 登录成功。" :
              event.error == ClaudeError::Timeout ? "等待 Claude 登录超时，请重新发起授权。" :
              event.error == ClaudeError::Cancelled ? "已取消 Claude 登录。" : ClaudeErrorMessage(event.error);
            claude_feedback_error = event.error != ClaudeError::None;
          }
        }
        if (route == "core.connectors" && subpage == "ai-model") Select(route, subpage);
      });
      g_idle_add_full(G_PRIORITY_DEFAULT, +[](gpointer value)->gboolean {
        (*static_cast<std::function<void()>*>(value))(); return G_SOURCE_REMOVE;
      }, callback, +[](gpointer value) { delete static_cast<std::function<void()>*>(value); });
    });
  }
  void ClaudePanel(GtkWidget* body) {
    auto* panel = Class(Column(10), "panel"); gtk_widget_set_size_request(panel, 650, -1);
    auto* top = Class(Row(10), "shortcut-row"); gtk_widget_set_size_request(top, 626, 46);
    auto* icon = Class(gtk_event_box_new(), "gateway-icon-tile");
    gtk_widget_set_size_request(icon, 30, 30); gtk_widget_set_valign(icon, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_start(icon, 11);
    gtk_container_add(GTK_CONTAINER(icon), Icon("rimes.brand.claude", 19)); Add(top, icon);
    auto* title = Label("Claude Code CLI", "name");
    const bool ready = claude_checked && claude_error == ClaudeError::None;
    const std::string detail = ready ? "使用本机已登录的 claude 命令行；工具调用与会话持久化被关闭。" :
      !claude_checked && claude_busy ? "正在检查 Claude Code CLI 与登录状态…" : ClaudeErrorMessage(claude_error);
    gtk_widget_set_tooltip_text(title, detail.c_str()); Add(top, title, true);
    auto* badge = Label(ready ? "可用" : "不可用", ready ? "connector-ready" : "connector-unavailable");
    gtk_widget_set_margin_end(badge, 10); Add(top, badge); Add(panel, top);
    auto* actions = Row(8);
    const auto title_text = claude_login_running ? "取消登录" : !claude_authenticated ? "授权 Claude" : *claude_authenticated ? "重新授权 Claude" : "登录 Claude";
    Add(actions, Button(title_text, [this] { StartClaude(true); Select(route, subpage); }, "connector-action"));
    if (claude_busy) { auto* spinner = gtk_spinner_new(); gtk_widget_set_size_request(spinner, 16, 16); gtk_spinner_start(GTK_SPINNER(spinner)); Add(actions, spinner); }
    Add(panel, actions);
    if (!claude_feedback.empty()) { auto* label = Label(claude_feedback, "connector-feedback"); if (claude_feedback_error) Class(label, "error"); Add(panel, label); }
    Add(body, panel);
    if (!rendering && !claude_checked && !claude_busy) StartClaude(false);
  }
  void StartCodex(bool login) {
    if (rendering) return;
    if (codex_cancel) codex_cancel->store(true);
    if (login && codex_login_running) {
      codex_feedback = "正在取消 Codex 登录…";
      if (route == "core.connectors") Select(route, subpage);
      return;
    }
    codex_cancel = std::make_shared<std::atomic<bool>>(false);
    codex_busy = true; codex_login_running = login; codex_url.clear();
    codex_feedback = login ? "正在启动 Codex 登录" : ""; codex_feedback_error = false;
    const auto generation = ++codex_generation;
    CodexRequest request; request.mode = login ? CodexMode::Login : CodexMode::Probe;
    request.timeout = login ? std::chrono::minutes(5) : std::chrono::seconds(4);
    request.executable = codex_test_executable;
    const auto directory = request.root;
    codex_worker.Run(request, codex_cancel, [this, life = alive, generation, login, directory](CodexEvent event) {
      const bool credential = event.finished && HasCodexCredential(directory);
      auto* callback = new std::function<void()>([this, life, generation, login, credential, event = std::move(event)] {
        if (!life->load() || generation != codex_generation) return;
        if (!event.authorization_url.empty()) {
          codex_url = event.authorization_url; codex_feedback = "等待浏览器完成 ChatGPT 授权…";
          if (!codex_test_no_browser) {
            GError* error = nullptr;
            if (!g_app_info_launch_default_for_uri(codex_url.c_str(), nullptr, &error))
              codex_feedback = "无法打开浏览器，请复制登录链接后继续授权。";
            g_clear_error(&error);
          }
        }
        if (event.finished) {
          codex_busy = false; codex_login_running = false; codex_checked = true;
          codex_error = event.error; codex_credential = credential; codex_url.clear();
          if (login) { codex_feedback = event.error == CodexError::None ? "Codex 登录成功。" : CodexErrorMessage(event.error); codex_feedback_error = event.error != CodexError::None; }
        }
        if (route == "core.connectors" && subpage == "ai-model") Select(route, subpage);
      });
      g_idle_add_full(G_PRIORITY_DEFAULT, +[](gpointer value)->gboolean {
        (*static_cast<std::function<void()>*>(value))(); return G_SOURCE_REMOVE;
      }, callback, +[](gpointer value) { delete static_cast<std::function<void()>*>(value); });
    });
  }
  void CopyCodexURL() {
    if (!codex_login_running || !SafeCodexAuthorizationURL(codex_url)) return;
#ifdef RIMES_GATEWAY_CLIPBOARD
    const auto operation = codex_cancel;
    if (gateway_clipboard && operation) gateway_clipboard->Restore(
      rimes::capsule::ClipboardArchive{{{"text/plain;charset=utf-8", codex_url}, {"UTF8_STRING", codex_url}}}, true,
      [](bool) {}, [life = alive, operation](const auto& publish) {
        if (life->load() && !operation->load()) publish();
      });
#else
    gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), codex_url.c_str(), -1);
#endif
  }
  void CodexPanel(GtkWidget* body) {
    auto* panel = Class(Column(10), "panel"); gtk_widget_set_size_request(panel, 650, -1);
    auto* top = Class(Row(10), "shortcut-row"); gtk_widget_set_size_request(top, 626, 46);
    auto* icon = Class(gtk_event_box_new(), "gateway-icon-tile");
    gtk_widget_set_size_request(icon, 30, 30); gtk_widget_set_valign(icon, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_start(icon, 11);
    gtk_container_add(GTK_CONTAINER(icon), Icon("rimes.brand.chatgpt", 19)); Add(top, icon);
    auto* title = Label("Codex CLI", "name");
    const bool ready = codex_checked && codex_error == CodexError::None;
    const std::string detail = ready ? CodexContract().at("presentation").at("ready").get<std::string>() :
      !codex_checked && codex_busy ? CodexContract().at("presentation").at("checking").get<std::string>() : CodexErrorMessage(codex_error);
    gtk_widget_set_tooltip_text(title, detail.c_str()); Add(top, title, true);
    auto* badge = Label(ready ? "可用" : "不可用", ready ? "connector-ready" : "connector-unavailable");
    gtk_widget_set_margin_end(badge, 10); Add(top, badge); Add(panel, top);
    auto* actions = Row(8);
    Add(actions, Button(codex_login_running ? "取消登录" : codex_credential ? "重新授权 Codex" : "登录 Codex", [this] {
      StartCodex(true); Select(route, subpage);
    }, "connector-action"));
    if (!codex_url.empty()) Add(actions, Button("复制登录链接", [this] { CopyCodexURL(); }, "connector-action"));
    if (codex_busy) { auto* spinner = gtk_spinner_new(); gtk_widget_set_size_request(spinner, 16, 16); gtk_spinner_start(GTK_SPINNER(spinner)); Add(actions, spinner); }
    Add(panel, actions);
    if (!codex_feedback.empty()) { auto* label = Label(codex_feedback, "connector-feedback"); if (codex_feedback_error) Class(label, "error"); Add(panel, label); }
    Add(body, panel);
    if (!rendering && !codex_checked && !codex_busy) StartCodex(false);
  }
  void Connectors(GtkWidget *body) {
    auto *row = Row(8);
    gtk_widget_set_size_request(row, 650, 68);
    gtk_box_set_homogeneous(GTK_BOX(row), TRUE);
    for (const auto &entry : std::vector<std::pair<std::string, std::string>>{
             {"codex-cli", "ChatGPT"},
             {"claude-code-cli", "Claude"},
             {"openai-compatible", "AI Provider"}}) {
      const auto id = entry.first;
      auto *b = Button(
          entry.second,
          [this, id] {
            Try([&] {
              auto next = saved;
              next["activeConnector"] = id;
              Save(next);
              if (id == "codex-cli" && !codex_busy) codex_checked = false;
              if (id == "claude-code-cli" && !claude_busy) claude_checked = false;
              Select(route, subpage);
            });
          },
          "choice");
      if (saved.at("activeConnector") == id)
        Class(b, "selected");
      auto* content = Row(9);
      gtk_widget_set_margin_start(content, 10); gtk_widget_set_margin_end(content, 10);
      auto* tile = gtk_event_box_new();
      gtk_widget_set_size_request(tile, 24, 24); gtk_widget_set_valign(tile, GTK_ALIGN_CENTER);
      gtk_container_add(GTK_CONTAINER(tile), Icon(id == "codex-cli" ? "rimes.brand.chatgpt" : id == "claude-code-cli" ? "rimes.brand.claude" : "network", 18));
      Add(content, tile); Add(content, Label(entry.second, "name"), true);
      auto* radio = gtk_drawing_area_new();
      gtk_widget_set_size_request(radio, 16, 16); gtk_widget_set_valign(radio, GTK_ALIGN_CENTER);
      g_signal_connect(radio, "draw", G_CALLBACK(+[](GtkWidget* widget, cairo_t* cr, gpointer raw)->gboolean {
        const bool selected = GPOINTER_TO_INT(raw);
        auto color = [&](const char* name) {
          GdkRGBA rgba{}; gtk_style_context_lookup_color(gtk_widget_get_style_context(widget), name, &rgba);
          gdk_cairo_set_source_rgba(cr, &rgba);
        };
        const double x = gtk_widget_get_allocated_width(widget) / 2.0;
        const double y = gtk_widget_get_allocated_height(widget) / 2.0;
        cairo_arc(cr, x, y, 7.5, 0, 6.283185307179586);
        color("xsime_choice_surface"); cairo_fill_preserve(cr);
        color(selected ? "xsime_switch_on" : "xsime_choice_border");
        cairo_set_line_width(cr, selected ? 1.5 : 1); cairo_stroke(cr);
        if (selected) { color("xsime_switch_on"); cairo_arc(cr, x, y, 16 * .22, 0, 6.283185307179586); cairo_fill(cr); }
        return FALSE;
      }), GINT_TO_POINTER(saved.at("activeConnector") == id));
      Add(content, radio);
      gtk_container_remove(GTK_CONTAINER(b), gtk_bin_get_child(GTK_BIN(b)));
      gtk_container_add(GTK_CONTAINER(b), content);
      Add(row, b, true);
    }
    Add(body, row);
    if (saved.at("activeConnector") == "openai-compatible")
      ProviderEditor(body);
    else if (saved.at("activeConnector") == "codex-cli") CodexPanel(body);
    else ClaudePanel(body);
  }
  void Appearance(GtkWidget *body) {
    if (subpage == "size") {
      auto form = std::make_shared<Form>(
          std::vector<Field>{{"bufferWidth",
                              "工作台宽度",
                              "逻辑像素",
                              FieldKind::Number,
                              760,
                              {},
                              rimes::native::bufferMinimumWidth,
                              rimes::native::bufferMaximumWidth}},
          Json{{"bufferWidth", saved.at("bufferWidth")}});
      Add(body, form->Widget());
      Add(body, Button("应用修改", [this, form] {
            Try([&] {
              auto next = saved;
              next["bufferWidth"] = form->Values().at("bufferWidth");
              Save(next);
            });
          }));
      return;
    }
    Add(body, Label("选择主题", "section"));
    auto *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
    gtk_widget_set_size_request(grid, 650, -1);
    int index = 0;
    for (const auto &[id, title] :
         std::vector<std::pair<std::string, std::string>>{
             {"night", "墨竹"},
             {"day", "翡翠"},
             {"quiet", "静谧"},
             {"rasta", "拉斯塔"},
             {"liquidGlass", "Liquid Glass"}}) {
      auto *b = ThemeCard(id, title, saved.at("theme") == id, [this, id] {
        Try([&] {
          auto next = saved;
          next["theme"] = id;
          Save(next);
          Select(route, subpage);
        });
      });
      gtk_widget_set_size_request(b, 321, Metric("cardHeight"));
      if (saved.at("theme") == id)
        Class(b, "selected");
      gtk_grid_attach(GTK_GRID(grid), b, index % 2, index / 2, 1, 1);
      ++index;
    }
    Add(body, grid);
  }
  void Capsule(GtkWidget* body) {
      const std::string id = "builtin.capsule.temporary";
      auto form = std::make_shared<Form>(PluginFields(id), config.Plugin(id));
      Add(body, form->Widget());
      Add(body, Button("应用修改", [this, form, id] {
              Try([&] {
                  auto next = saved;
                  next["plugins"][id] = form->Values();
                  Save(next);
              });
          }));
      Add(body,
          Label("文字通过输入法直接上屏；图片、文件和富文本可复制后在目标应用粘贴。", "caption"));
      Add(body, Label("本地资料库", "section"));
      Add(body, Label("剪贴板原始格式与 Capsule 内容保存在本机，卸载程序时保留。", "caption"));
      Add(body, Button("打开数据目录…", [this] { OpenPath(UserRoot() / "capsule"); }));
      Add(body,
          Label("X11 使用剪贴板所有权事件；Wayland 需要桌面开放 data-control 接口。", "caption"));
      Add(body, Button("管理 Capsule 插件…", [this] { Select("core.plugins"); }));
      capsule_sync = std::make_unique<rimes::capsule::cloud::SettingsSection>(GTK_WINDOW(window),
          [this](const std::string& text) { Message(text); }, rendering);
      Add(body, capsule_sync->Widget());
  }
  void Buffer(GtkWidget *body) {
    auto form = std::make_shared<Form>(
        std::vector<Field>{{"closeAfterLast",
                            "最后一块上屏后关闭工作台",
                            "",
                            FieldKind::Toggle,
                            true,
                            {}},
                           {"resetOnAppSwitch",
                            "切换应用时清空本地缓冲",
                            "保留为跨应用投递而粘贴的内容。",
                            FieldKind::Toggle,
                            false,
                            {}}},
        saved);
    Add(body, form->Widget());
    Add(body, Button("应用修改", [this, form] {
          Try([&] {
            auto next = saved;
            const auto values = form->Values();
            for (auto it = values.begin(); it != values.end(); ++it)
              next[it.key()] = it.value();
            Save(next);
          });
        }));
    auto* spacer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_size_request(spacer, -1, 20); Add(body, spacer);
    Add(body, Label("快捷键", "section"));
    Shortcuts(body);
  }
  static std::string ShortcutTitle(const std::string& chord) {
    if (chord.empty()) return "未设置";
    const auto parsed = ParseShortcut(chord);
    std::string result;
    if (parsed->modifiers & Shortcut::Control) result += "Ctrl ";
    if (parsed->modifiers & Shortcut::Alt) result += "Alt ";
    if (parsed->modifiers & Shortcut::Shift) result += "⇧ ";
    if (parsed->modifiers & Shortcut::Logo) result += "Super ";
    auto key = parsed->key;
    if (key.size() == 1) key[0] = g_ascii_toupper(key[0]);
    return result + key;
  }
  void ShortcutStatus(const std::string& method = "GetStatus") {
    if (rendering || !shortcut_status) return;
    const auto revision = page_revision;
    LauncherCall(method, "", cancel, [this, life = alive, revision](Json status) {
      if (!life->load() || revision != page_revision || !shortcut_status) return;
      const std::map<std::string, std::string> names = {
        {"recording", "正在录入"},
        {"registered", "已绑定"}, {"pending", "等待桌面授权"}, {"conflict", "键位已被占用"},
        {"not-granted", "未获授权"}, {"layout-unavailable", "当前键盘布局不可用"},
        {"unavailable", "尚不可用"}, {"input-method", "仅在输入框中可用"}, {"unbound", "未绑定"}};
      const auto actions = status.value("actions", Json::object());
      std::string summary;
      for (const auto& action : ShortcutActions()) {
        const auto id = action.at("id").get<std::string>();
        if (!actions.contains(id) || !shortcut_buttons.count(id)) continue;
        const auto state = actions[id].value("state", "unavailable");
        const auto label = names.count(state) ? names.at(state) : names.at("unavailable");
        const auto text = action.at("title").get<std::string>() + "：" + label;
        if (!summary.empty()) summary += "；";
        summary += text;
        const auto tip = text + "\n" + actions[id].value("trigger", "") +
          "\n点击后按组合键；Delete 恢复默认，Esc 取消。";
        gtk_widget_set_tooltip_text(shortcut_buttons.at(id), tip.c_str());
        if (recording_action != id && status.value("backend", "") == "portal" && state == "registered") {
          const auto actual = actions[id].value("trigger", "");
          if (!actual.empty()) gtk_button_set_label(GTK_BUTTON(shortcut_buttons.at(id)), actual.c_str());
        }
      }
      if (summary.empty()) summary = status.value("message", "无法获取桌面绑定状态。");
      gtk_label_set_text(GTK_LABEL(shortcut_status), summary.c_str());
      const auto detail = summary + "\n" + status.value("message", "");
      gtk_widget_set_tooltip_text(shortcut_status, detail.c_str());
    });
  }
  void StopShortcutRecording() {
    if (!recording_token.empty() && !rendering)
      LauncherCall("EndRecording", recording_token, nullptr, [](Json) {});
    recording_action.clear(); recording_token.clear(); recording_ready = false;
  }
  void BeginShortcutRecording(const std::string& id) {
    StopShortcutRecording();
    recording_action = id; recording_token = RandomID(); recording_ready = rendering;
    gtk_button_set_label(GTK_BUTTON(shortcut_buttons.at(id)), rendering ? "请按快捷键…" : "正在暂停全局绑定…");
    gtk_widget_grab_focus(shortcut_buttons.at(id));
    if (rendering) return;
    const auto token = recording_token;
    LauncherCall("BeginRecording", token, cancel, [this, life = alive, token](Json status) {
      if (!life->load()) { LauncherCall("EndRecording", token, nullptr, [](Json) {}); return; }
      if (recording_token != token) { LauncherCall("EndRecording", token, nullptr, [](Json) {}); return; }
      if (!status.value("recording", false)) {
        Message(status.value("message", "无法暂停全局快捷键，请启动 Fcitx5 后重试。"));
        Select(route, subpage); return;
      }
      recording_ready = true;
      if (shortcut_buttons.count(recording_action))
        gtk_button_set_label(GTK_BUTTON(shortcut_buttons.at(recording_action)), "请按快捷键…");
    });
  }
  bool RecordShortcut(GdkEventKey* event) {
    if (recording_action.empty()) return false;
    if (event->keyval == GDK_KEY_Escape) { Select(route, subpage); return true; }
    if (!recording_ready) return true;
    if (event->is_modifier) return true;
    const auto id = recording_action;
    Try([&] {
      std::string chord;
      const auto modifiers = event->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_SUPER_MASK | GDK_MOD4_MASK | GDK_SHIFT_MASK);
      if (!modifiers && (event->keyval == GDK_KEY_BackSpace || event->keyval == GDK_KEY_Delete)) {
        chord = DefaultShortcuts().at(id);
      } else {
        Shortcut value;
        if (event->state & GDK_CONTROL_MASK) value.modifiers |= Shortcut::Control;
        if (event->state & GDK_MOD1_MASK) value.modifiers |= Shortcut::Alt;
        if (event->state & (GDK_SUPER_MASK | GDK_MOD4_MASK)) value.modifiers |= Shortcut::Logo;
        if (event->state & GDK_SHIFT_MASK) value.modifiers |= Shortcut::Shift;
        guint key = event->keyval;
        // Store the base XKB symbol, even for Shift+1 or Shift+Tab.
        if (event->hardware_keycode)
          gdk_keymap_translate_keyboard_state(gdk_keymap_get_for_display(gtk_widget_get_display(window)),
            event->hardware_keycode, static_cast<GdkModifierType>(0), event->group, &key, nullptr, nullptr, nullptr);
        key = gdk_keyval_to_lower(key);
        const char* name = gdk_keyval_name(key);
        value.key = name ? name : "";
        chord = value.Canonical();
      }
      auto next = saved; next["shortcuts"][id] = chord;
      // Report a local validation failure without exposing persisted values.
      try { ValidateShortcuts(next.at("shortcuts")); }
      catch (const std::exception&) {
        Message("请选择包含 Ctrl、Alt 或 Super 的组合键；不可重复或占用全选、粘贴键。"); return;
      }
      Save(next); Select(route, subpage);
    });
    return true;
  }
  void Shortcuts(GtkWidget* body) {
    auto* rows = Column(Metric("shortcutRowSpacing")); Add(body, rows);
    for (const auto& action : ShortcutActions()) {
      const std::string id = action.at("id"), title = action.at("title");
      auto* card = Class(gtk_event_box_new(), "shortcut-row");
      auto* row = Row(Metric("shortcutControlSpacing"));
      gtk_widget_set_margin_start(row, Metric("shortcutInsetHorizontal")); gtk_widget_set_margin_end(row, Metric("shortcutInsetHorizontal"));
      gtk_widget_set_margin_top(row, Metric("shortcutInsetVertical")); gtk_widget_set_margin_bottom(row, Metric("shortcutInsetVertical"));
      gtk_widget_set_size_request(card, Metric("shortcutRowWidth"), -1);
      auto* title_label = Class(Label(title), "shortcut-title");
      gtk_label_set_ellipsize(GTK_LABEL(title_label), PANGO_ELLIPSIZE_END);
      Add(row, title_label); Add(row, Column(0), true);
      auto* recorder = Button(ShortcutTitle(saved.at("shortcuts").at(id)), [this, id] {
        const bool stop = recording_action == id;
        for (const auto& [other, button] : shortcut_buttons)
          gtk_button_set_label(GTK_BUTTON(button), ShortcutTitle(saved.at("shortcuts").at(other)).c_str());
        if (stop) { StopShortcutRecording(); return; }
        BeginShortcutRecording(id);
      }, "shortcut-recorder");
      gtk_widget_set_size_request(recorder, Metric("shortcutRecorderMinWidth"), -1);
      auto* recorder_label = gtk_bin_get_child(GTK_BIN(recorder));
      gtk_label_set_max_width_chars(GTK_LABEL(recorder_label), 22);
      gtk_label_set_ellipsize(GTK_LABEL(recorder_label), PANGO_ELLIPSIZE_END);
      atk_object_set_name(gtk_widget_get_accessible(recorder), (title + "快捷键").c_str());
      gtk_widget_set_tooltip_text(recorder, "点击后按组合键；Delete 恢复默认，Esc 取消。");
      g_signal_connect(recorder, "key-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventKey* e, gpointer p) -> gboolean {
        return static_cast<Settings*>(p)->RecordShortcut(e);
      }), this);
      g_signal_connect(recorder, "focus-out-event", G_CALLBACK(+[](GtkWidget* widget, GdkEventFocus*, gpointer p) -> gboolean {
        auto* self = static_cast<Settings*>(p);
        const auto found = self->shortcut_buttons.find(self->recording_action);
        if (found != self->shortcut_buttons.end() && found->second == widget) {
          gtk_button_set_label(GTK_BUTTON(widget), ShortcutTitle(self->saved.at("shortcuts").at(found->first)).c_str());
          self->StopShortcutRecording();
        }
        return FALSE;
      }), this);
      shortcut_buttons[id] = recorder;
      Add(row, recorder); gtk_container_add(GTK_CONTAINER(card), row); Add(rows, card);
    }
    Add(body, Button("恢复全部默认快捷键", [this] {
      Try([&] { auto next = saved; next["shortcuts"] = DefaultShortcuts(); Save(next); Select(route, subpage); });
    }));
    auto* global_row = Row(16);
    Add(global_row, Label("在其他输入法中使用全局快捷键", "name"), true);
    auto* global = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(global), saved.at("globalShortcuts"));
    atk_object_set_name(gtk_widget_get_accessible(global), "在其他输入法中使用全局快捷键");
    g_signal_connect(global, "notify::active", G_CALLBACK(+[](GObject* button, GParamSpec*, gpointer data) {
      auto* self = static_cast<Settings*>(data);
      self->Try([&] {
        auto next = self->saved; next["globalShortcuts"] = static_cast<bool>(gtk_switch_get_active(GTK_SWITCH(button)));
        self->Save(next); self->ShortcutStatus();
      });
    }), this);
    Add(global_row, global); Add(body, global_row);
    shortcut_status = Label("正在检查桌面快捷键…", "caption");
    gtk_label_set_ellipsize(GTK_LABEL(shortcut_status), PANGO_ELLIPSIZE_END);
    gtk_widget_set_size_request(shortcut_status, 650, -1);
    Add(body, shortcut_status);
    Add(body, Button("重新绑定全局快捷键", [this] { ShortcutStatus("Retry"); }));
    Add(body, Label("若桌面未提供授权，可在系统自定义快捷键中绑定 rimes-launch buffer 或 capsule。", "caption"));
    ShortcutStatus();
  }
};

GtkWidget *FindControl(GtkWidget *root, const std::string &name, bool labels = false) {
  const auto *label = atk_object_get_name(gtk_widget_get_accessible(root));
  if (label && name == label && (labels || !GTK_IS_LABEL(root)))
    return root;
  if (!GTK_IS_CONTAINER(root))
    return nullptr;
  auto *children = gtk_container_get_children(GTK_CONTAINER(root));
  GtkWidget *found = nullptr;
  for (auto *item = children; item && !found; item = item->next)
    found = FindControl(GTK_WIDGET(item->data), name, labels);
  g_list_free(children);
  return found;
}

void SettleLayout() {
  // GTK schedules style invalidation and allocation on the next frame clock.
  // An empty immediate event queue does not mean the requested page is laid
  // out.
  auto *loop = g_main_loop_new(nullptr, FALSE);
  g_timeout_add(
      50,
      +[](gpointer p) -> gboolean {
        g_main_loop_quit(static_cast<GMainLoop *>(p));
        return G_SOURCE_REMOVE;
      },
      loop);
  g_main_loop_run(loop);
  g_main_loop_unref(loop);
}

int CodexSettingsSmoke(const std::filesystem::path& executable) {
  char pattern[] = "/tmp/xsime-codex-settings-XXXXXX";
  if (!mkdtemp(pattern)) return 1;
  const auto root = std::filesystem::path(pattern);
  setenv("RIMES_USER_DIR", root.c_str(), 1);
  bool success = false;
  std::string phase = "window";
  try {
    Settings app;
    app.codex_test_executable = std::filesystem::absolute(executable);
    app.codex_test_no_browser = true;
    app.Build(true); app.rendering = false;
    gtk_widget_show_all(app.window);
    PrivateDirectory home(root / "ai/codex-home");
    auto check = [](bool condition) { if (!condition) throw std::runtime_error("Codex settings state mismatch"); };
    auto wait = [&](const auto& condition) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      while (!condition()) {
        check(std::chrono::steady_clock::now() < deadline);
        while (gtk_events_pending()) gtk_main_iteration();
        g_usleep(10000);
      }
    };
    auto control = [&](const char* name) {
      auto* widget = FindControl(app.root, name);
      if (!widget || !GTK_IS_BUTTON(widget)) throw std::runtime_error(std::string("Missing Codex control: ") + name);
      return widget;
    };
    auto click = [&](const char* name) { gtk_button_clicked(GTK_BUTTON(control(name))); };
    phase = "account probe";
    home.Write("fixture-mode", "logged-out");
    app.Select("core.connectors", "ai-model"); click("ChatGPT");
    wait([&] { return app.codex_checked && !app.codex_busy; });
    check(app.codex_error == CodexError::LoginRequired && app.codex_url.empty());
    check(app.config.Load().at("activeConnector") == "codex-cli");
    phase = "login and copy";
    home.Write("fixture-mode", "login-cancel"); click("登录 Codex");
    wait([&] { return !app.codex_url.empty(); });
    check(app.codex_login_running && SafeCodexAuthorizationURL(app.codex_url));
    SettleLayout(); click("复制登录链接");
    auto* clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    wait([&] {
      auto* copied = gtk_clipboard_wait_for_text(clipboard);
      const bool ok = copied && std::string(copied) == app.codex_url;
      g_free(copied); return ok;
    });
    phase = "cancel"; click("取消登录");
    wait([&] { return !app.codex_busy; });
    check(!app.codex_login_running && app.codex_url.empty() && app.codex_error == CodexError::Cancelled);
    phase = "successful retry";
    home.Write("fixture-mode", "login"); click("登录 Codex");
    wait([&] { return !app.codex_busy; });
    check(app.codex_error == CodexError::None && app.codex_credential && app.codex_feedback == "Codex 登录成功。");
    control("重新授权 Codex");
    phase = "unsafe login URL";
    home.Write("fixture-mode", "bad-login-url"); click("重新授权 Codex");
    wait([&] { return !app.codex_busy; });
    check(app.codex_error == CodexError::Protocol && app.codex_url.empty());
    phase = "leave page: start";
    home.Write("fixture-mode", "login-cancel"); click("重新授权 Codex");
    wait([&] { return !app.codex_url.empty(); }); phase = "leave page: choose provider"; click("AI Provider");
    check(app.saved.at("activeConnector") == "openai-compatible");
    gtk_widget_destroy(app.window);
    success = true;
  } catch (const std::exception& error) { std::cerr << "FAILED: Codex settings " << phase << ": " << error.what() << "\n"; }
  std::filesystem::remove_all(root);
  if (success) std::cout << "Codex GTK settings: account probe, explicit login, safe link copy, cancel, retry, reauthorize, malformed URL and page/window lifecycle passed\n";
  return success ? 0 : 1;
}

int ClaudeSettingsSmoke(const std::filesystem::path& executable) {
  char pattern[] = "/tmp/xsime-claude-settings-XXXXXX";
  if (!mkdtemp(pattern)) return 1;
  const auto root = std::filesystem::path(pattern);
  setenv("RIMES_USER_DIR", root.c_str(), 1);
  PrivateDirectory home(root / "home");
  setenv("HOME", home.Path().c_str(), 1);
  bool success = false;
  std::string phase = "window";
  try {
    Settings app;
    app.claude_test_executable = std::filesystem::absolute(executable);
    app.Build(true); app.rendering = false; app.application_window = true;
    gtk_widget_show_all(app.window);
    auto check = [](bool condition) { if (!condition) throw std::runtime_error("Claude settings state mismatch"); };
    auto wait = [&](const auto& condition) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      while (!condition()) {
        check(std::chrono::steady_clock::now() < deadline);
        while (gtk_events_pending()) gtk_main_iteration();
        g_usleep(10000);
      }
    };
    auto control = [&](const char* name) {
      auto* widget = FindControl(app.root, name);
      if (!widget || !GTK_IS_BUTTON(widget)) throw std::runtime_error(std::string("Missing Claude control: ") + name);
      return widget;
    };
    auto click = [&](const char* name) { gtk_button_clicked(GTK_BUTTON(control(name))); };
    phase = "account probe";
    home.Write("fixture-mode", "logged-out");
    app.Select("core.connectors", "ai-model"); click("Claude");
    wait([&] { return app.claude_checked && !app.claude_busy; });
    check(app.claude_error == ClaudeError::LoginRequired && app.claude_authenticated == false);
    check(app.config.Load().at("activeConnector") == "claude-code-cli");
    check(!home.Read("login-started", 128));
    phase = "login";
    home.Write("fixture-mode", "login-hold"); click("登录 Claude");
    wait([&] { return home.Read("login-started", 128).has_value(); });
    check(app.claude_login_running && app.claude_feedback.find("PRIVATE-") == std::string::npos);
    SettleLayout(); click("取消登录");
    wait([&] { return !app.claude_busy; });
    check(app.claude_authenticated == false && app.claude_feedback == "已取消 Claude 登录。");
    phase = "successful retry";
    home.Write("fixture-mode", "login"); click("登录 Claude");
    wait([&] { return !app.claude_busy; });
    check(app.claude_error == ClaudeError::None && app.claude_authenticated == true && app.claude_feedback == "Claude 登录成功。");
    check(home.Read("logged-in", 128).has_value());
    phase = "reauthorize and page lifecycle";
    home.Remove("login-started"); home.Write("fixture-mode", "login-hold"); click("重新授权 Claude");
    wait([&] { return home.Read("login-started", 128).has_value(); });
    click("AI Provider"); check(app.saved.at("activeConnector") == "openai-compatible");
    click("Claude"); check(app.claude_login_running); click("取消登录");
    wait([&] { return !app.claude_busy; });
    check(app.claude_authenticated == true);
    phase = "close during login";
    home.Remove("login-started"); click("重新授权 Claude");
    wait([&] { return home.Read("login-started", 128).has_value(); });
    gtk_widget_destroy(app.window);
    success = true;
  } catch (const std::exception& error) { std::cerr << "FAILED: Claude settings " << phase << ": " << error.what() << "\n"; }
  while (gtk_events_pending()) gtk_main_iteration();
  std::filesystem::remove_all(root);
  if (success) std::cout << "Claude GTK settings: prompt-free probe, explicit login, secret output suppression, cancel, retry, reauthorize and page/window lifecycle passed\n";
  return success ? 0 : 1;
}

int SettingsSmoke() {
  char pattern[] = "/tmp/xsime-settings-smoke-XXXXXX";
  if (!mkdtemp(pattern))
    return 1;
  const auto root = std::filesystem::path(pattern);
  setenv("RIMES_USER_DIR", (root / "user").c_str(), 1);
  bool success = false;
  std::string phase = "window";
  try {
    Settings app;
    app.Build(true);
    gtk_widget_show_all(app.window);
    auto control = [&](const char *name) {
      auto *widget = FindControl(app.root, name, std::string(name).find("配置预览") != std::string::npos);
      if (!widget)
        throw std::runtime_error("Missing control");
      return widget;
    };
    auto click = [&](const char *name) {
      gtk_button_clicked(GTK_BUTTON(control(name)));
      while (gtk_events_pending())
        gtk_main_iteration();
    };
    auto check = [](bool value) {
      if (!value)
        throw std::runtime_error("UI state mismatch");
    };
    phase = "statistics navigation";
    app.Select("extension.statistics");
    check(app.subpage == "daily" && app.statistics_pane != nullptr);
    control("记录键频");
    app.Select("extension.statistics", "history");
    check(app.subpage == "history" && app.statistics_pane != nullptr);
    control("记录日常输入");
    phase = "article practice navigation";
    app.Select("extension.typing-speed");
    check(app.subpage == "overview" && app.practice_pane != nullptr);
    control("选择测速文章"); control("开始或重新跟打");
    app.Select("extension.typing-speed", "history");
    check(app.practice_pane != nullptr); control("筛选输入方案与文章版本");
    app.Select("extension.statistics", "test-results");
    check(app.practice_pane != nullptr && app.statistics_pane == nullptr);
    control("清空文章跟打成绩");
    phase = "learned words navigation";
    app.Select("extension.lexicon-review");
    check(app.subpage == "lexicons" && app.lexicon_pane != nullptr);
    control("回顾… 雾凇拼音"); control("AI 连接器");
    app.Select("core.plugins");
    app.Configure("builtin.lexicon-review");
    check(app.route == "extension.lexicon-review");
    phase = "buffer";
    app.Select("core.buffer");
    gtk_switch_set_active(GTK_SWITCH(control("最后一块上屏后关闭工作台")),
                          false);
    click("应用修改");
    check(app.config.Load().at("closeAfterLast") == false);
    check(app.config.Load().at("resetOnAppSwitch") == false);
    phase = "shortcuts";
    app.recording_action = "buffer";
    app.recording_ready = true;
    GdkEventKey event{}; event.keyval = GDK_KEY_j; event.state = GDK_CONTROL_MASK | GDK_MOD1_MASK;
    check(app.RecordShortcut(&event));
    check(app.config.Load().at("shortcuts").at("buffer") == "CTRL+ALT+j");
    app.recording_action = "capsule";
    app.recording_ready = true;
    const auto before_conflict = app.config.Load();
    check(app.RecordShortcut(&event)); check(app.config.Load() == before_conflict);
    event.keyval = GDK_KEY_Escape; app.RecordShortcut(&event);
    check(app.recording_action.empty());
    app.recording_action = "buffer"; app.recording_ready = true;
    event.keyval = GDK_KEY_Delete; event.state = 0; app.RecordShortcut(&event);
    check(app.config.Load().at("shortcuts").at("buffer") == DefaultShortcuts().at("buffer"));
    gtk_switch_set_active(GTK_SWITCH(control("在其他输入法中使用全局快捷键")), false);
    check(app.config.Load().at("globalShortcuts") == false);
    click("恢复全部默认快捷键");
    check(app.config.Load().at("shortcuts") == DefaultShortcuts());
    phase = "theme";
    app.Select("core.appearance", "theme");
    click("翡翠");
    check(app.config.Load().at("theme") == "day");
    phase = "width";
    app.Select("core.appearance", "size");
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(control("工作台宽度")), 920);
    click("应用修改");
    check(app.config.Load().at("bufferWidth") == 920);
    phase = "provider";
    app.Select("core.connectors", "ai-model");
    click("新增");
    gtk_entry_set_text(GTK_ENTRY(control("API 地址")),
                       "http://127.0.0.1:9988/v1");
    gtk_entry_set_text(GTK_ENTRY(control("模型")), "fixture-model");
    gtk_entry_set_text(GTK_ENTRY(control("API Key")),
                       "fixture-key-not-for-output");
    click("保存");
    check(
        std::string(gtk_entry_get_text(GTK_ENTRY(control("API Key")))).empty());
    check(app.config.Freeze("builtin.openai-compatible").credential ==
          "fixture-key-not-for-output");
    check(app.config.Load().dump().find("fixture-key-not-for-output") ==
          std::string::npos);
    const auto before = app.config.Load();
    gtk_entry_set_text(GTK_ENTRY(control("API 地址")),
                       "https://username:secret@example.org/v1");
    click("保存");
    check(app.config.Load() == before);
    check(app.message.find("secret") == std::string::npos);
    phase = "gateway";
    app.Select("core.connectors", "local-gateway");
    check(!std::filesystem::exists(root / "user/gateway/token"));
    click("Codex");
    check(std::string(gtk_label_get_text(GTK_LABEL(control("网关配置预览")))).find("bearer_token_env_var") != std::string::npos);
    check(std::string(gtk_label_get_text(GTK_LABEL(control("附加配置预览")))).find("••••••••") != std::string::npos);
    click("Claude Code");
    check(std::string(gtk_label_get_text(GTK_LABEL(control("附加配置预览")))).find("claude mcp add") != std::string::npos);
    check(!std::filesystem::exists(root / "user/gateway/token"));
    gtk_switch_set_active(GTK_SWITCH(control("启用本地网关")), false);
    while (gtk_events_pending()) gtk_main_iteration();
    check(!app.config.Load().at("gatewayEnabled").get<bool>() && !gtk_widget_get_sensitive(control("复制配置")) && !gtk_widget_get_sensitive(control("Cursor")));
    gtk_switch_set_active(GTK_SWITCH(control("启用本地网关")), true);
    while (gtk_events_pending()) gtk_main_iteration();
    check(app.config.Load().at("gatewayEnabled").get<bool>());
#ifdef RIMES_GATEWAY_CLIPBOARD
    click("Cursor");
    SettleLayout();
    click("复制配置");
    for (unsigned wait = 0; wait < 100 && app.message.find("已复制配置") == std::string::npos; ++wait) {
      while (gtk_events_pending()) gtk_main_iteration();
      g_usleep(10000);
    }
    check(app.message.find("已复制配置") != std::string::npos);
    const auto token = GatewayAccess(root / "user/gateway").Current();
    auto* clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    auto* copied = gtk_clipboard_wait_for_text(clipboard);
    check(copied && std::string(copied).find(token) != std::string::npos);
    g_free(copied);
    check(gtk_clipboard_wait_is_target_available(clipboard, gdk_atom_intern_static_string("application/x-rimes-sensitive")));
    check(std::string(gtk_label_get_text(GTK_LABEL(control("网关配置预览")))).find(token) == std::string::npos);
    gtk_clipboard_set_text(clipboard, "new user clipboard", -1);
    app.gateway_clipboard->CancelWrites();
    copied = gtk_clipboard_wait_for_text(clipboard);
    check(copied && std::string(copied) == "new user clipboard");
    g_free(copied);
#endif
    phase = "plugins";
    app.Select("core.plugins", "buffer-plugins");
    for (const auto &package : app.packages.Entries()) {
      if (package.kind == "buffer" && !package.available) {
        check(!gtk_widget_get_sensitive(
            control(("安装" + package.name).c_str())));
      }
    }
    phase = "layout";
    app.Select("core.appearance", "theme");
    {
      const std::string first = "第一条反馈消息", later = "随后一条较长的反馈消息，用来确认提示文字跟随更新";
      app.Message(first); app.Message(later);
      gchar *tooltip = gtk_widget_get_tooltip_text(app.feedback);
      const bool follows = tooltip && later == tooltip &&
                           later == gtk_label_get_text(GTK_LABEL(app.feedback));
      g_free(tooltip);
      check(follows);
      app.Message("");
      tooltip = gtk_widget_get_tooltip_text(app.feedback);
      check(tooltip == nullptr);
      g_free(tooltip);
    }
    gtk_window_resize(GTK_WINDOW(app.window), Settings::Metric("settingsWidth"),
                      Settings::Metric("settingsHeight"));
    SettleLayout();
    const int width = gtk_widget_get_allocated_width(app.root);
    const int height = gtk_widget_get_allocated_height(app.root);
    if (width != Settings::Metric("settingsWidth") ||
        height != Settings::Metric("settingsHeight")) {
      std::cerr << "Settings allocation: " << width << 'x' << height << '\n';
      check(false);
    }
    gtk_widget_destroy(app.window);
    ConfigurationStore reopened(root / "user" / "configuration");
    check(reopened.Load().at("theme") == "day");
    check(reopened.Load().at("bufferWidth") == 920);
    success = true;
  } catch (const std::exception &) {
    std::cerr << "FAILED: settings UI " << phase << " check\n";
  }
  std::filesystem::remove_all(root);
  if (success)
    std::cout << "Settings UI saves, validation, credential redaction, restart "
                 "and native dimensions passed\n";
  return success ? 0 : 1;
}
} // namespace
int main(int argc, char **argv) {
    ConfigurePracticeInput();
  if (argc == 2 && std::string_view(argv[1]) == "--help") {
    std::cout << "Usage: rimes-settings [--render DIRECTORY | --render-gateway DIRECTORY | --render-codex DIRECTORY | --render-claude DIRECTORY | --render-capsule-sync DIRECTORY | --smoke | --answer ADDRESS]\n";
    return 0;
  }
  try {
    const bool smoke = argc == 2 && std::string_view(argv[1]) == "--smoke";
    const bool claude_smoke = argc == 3 && std::string_view(argv[1]) == "--claude-smoke";
    const bool codex_smoke = argc == 3 && std::string_view(argv[1]) == "--codex-smoke";
    const bool gateway_render = argc == 3 && std::string_view(argv[1]) == "--render-gateway";
    const bool claude_render = argc == 3 && std::string_view(argv[1]) == "--render-claude";
    const bool codex_render = argc == 3 && std::string_view(argv[1]) == "--render-codex";
    const bool sync_render = argc == 3 && std::string_view(argv[1]) == "--render-capsule-sync";
    // The browser came back from the sign-in page. The address goes to rimes-account and is
    // written nowhere: it is good for signing in.
    const bool answer = argc == 3 && std::string_view(argv[1]) == "--answer";
    const bool render = sync_render || gateway_render || codex_render || claude_render || (argc == 3 && std::string_view(argv[1]) == "--render");
    if (argc != 1 && !render && !smoke && !codex_smoke && !claude_smoke && !answer)
      return 2;
    const std::filesystem::path output = render ? argv[2] : "";
    if (render && !std::getenv("RIMES_USER_DIR")) {
      std::cerr << "渲染请指定独立的 RIMES_USER_DIR 测试目录。\n";
      return 2;
    }
    const bool taken = answer && rimes::account::Answer(argv[2]);
    if (answer) argc = 1;
    if (!gtk_init_check(&argc, &argv)) {
      std::cerr << "XSIME 设置需要图形桌面会话。\n";
      return 1;
    }
    if (smoke)
      return SettingsSmoke();
    if (claude_smoke)
      return ClaudeSettingsSmoke(argv[2]);
    if (codex_smoke)
      return CodexSettingsSmoke(argv[2]);
    if (!render) {
      struct Session { std::unique_ptr<Settings> settings; bool failed = false; std::string page; } session;
      // Isolate test/user roots; normal launches in the same desktop session
      // share one settings window, including activations from the IME.
      const auto identity = "org.scholay.rimes.settings.u" + Sha256(UserRoot().string()).substr(0, 16);
      auto *application = gtk_application_new(identity.c_str(), static_cast<GApplicationFlags>(0));
      // From the browser back to the account page, also of a window that is open already.
      auto *account = g_simple_action_new("account", nullptr);
      g_signal_connect(account, "activate", G_CALLBACK(+[](GSimpleAction *, GVariant *, gpointer data) {
        static_cast<Session *>(data)->page = "core.account";
      }), &session);
      g_action_map_add_action(G_ACTION_MAP(application), G_ACTION(account));
      g_object_unref(account);
      // An address nobody waited for changes no page: somebody may be typing there.
      if (taken && g_application_register(G_APPLICATION(application), nullptr, nullptr))
        g_action_group_activate_action(G_ACTION_GROUP(application), "account", nullptr);
      g_signal_connect(application, "activate", G_CALLBACK(+[](GtkApplication *application, gpointer data) {
        auto *session = static_cast<Session *>(data);
        try {
          if (!session->settings || !session->settings->window) {
            session->settings = std::make_unique<Settings>();
            session->settings->Build(false, application);
          }
          if (const auto page = std::exchange(session->page, ""); !page.empty() && session->settings->route != page) session->settings->Select(page);
          gtk_widget_show_all(session->settings->window);
          gtk_window_present(GTK_WINDOW(session->settings->window));
        } catch (const std::exception &) {
          if (session->failed)
            return; // started again while the message below is open
          session->failed = true;
          g_printerr("XSIME 设置无法启动；现有配置已保留。\n");
          // From the start menu nobody sees the line above.
          auto *dialog = gtk_message_dialog_new(nullptr, GtkDialogFlags(0), GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE, "无法打开设置");
          gtk_dialog_add_button(GTK_DIALOG(dialog), "关闭", GTK_RESPONSE_CLOSE);
          gtk_window_set_title(GTK_WINDOW(dialog), "XSIME 设置");
          gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "设置文件无法读取，已原样保留：\n%s",
                                                   (UserRoot() / "configuration").c_str());
          gtk_dialog_run(GTK_DIALOG(dialog));
          gtk_widget_destroy(dialog);
          g_application_quit(G_APPLICATION(application));
        }
      }), &session);
      const int result = g_application_run(G_APPLICATION(application), argc, argv);
      session.settings.reset();
      g_object_unref(application);
      return session.failed ? 1 : result;
    }
    Settings app;
    app.Build(render);
    if (render) {
      std::filesystem::create_directories(output);
      gtk_widget_show_all(app.window);
      Json manifest = Json::array();
      if (sync_render) {
        using namespace rimes::capsule::cloud;
        app.Select("core.capsule");
        const auto show = [&](const char* name, const SyncStatus& status) {
          app.capsule_sync->Show(status);
          gtk_window_resize(GTK_WINDOW(app.window), 980, 680); SettleLayout();
          return Render(app.root, (output / name).string());
        };
        SyncStatus status;
        if (!show("sync-unconfigured.png", status)) return 1;
        status.configured = true; status.folder = "Capsule"; status.phase = Phase::Synced;
        status.message = "已同步，保留 1 个冲突"; status.conflicts = 1; status.synced_at = 1767225600;
        if (!show("sync-synced.png", status)) return 1;
        status.phase = Phase::Unavailable; status.conflicts = 0;
        status.message = "云端文件夹不可用：已设置的文件夹目前不在本机，本机内容没有改动";
        return show("sync-unavailable.png", status) ? 0 : 1;
      }
      if (claude_render) {
        for (const auto& state : ClaudeContract().at("settings").at("states")) {
          app.saved["activeConnector"] = "claude-code-cli";
          app.claude_checked = true; app.claude_busy = state.at("running");
          app.claude_login_running = state.at("running");
          app.claude_authenticated = state.at("authenticated").is_null() ? std::nullopt : std::optional<bool>(state.at("authenticated").get<bool>());
          app.claude_error = state.at("ready") == true ? ClaudeError::None : state.at("state") == "missing" ? ClaudeError::Missing : ClaudeError::LoginRequired;
          app.claude_feedback = state.at("feedback"); app.claude_feedback_error = state.at("state") == "failed";
          app.Select("core.connectors", "ai-model");
          gtk_window_resize(GTK_WINDOW(app.window), 980, 680); SettleLayout();
          const auto name = "claude-" + state.at("state").get<std::string>() + ".png";
          if (!FindControl(app.root, state.at("button"))) return 1;
          if (!Render(app.root, (output / name).string())) return 1;
          manifest.push_back({{"file", name}, {"state", state.at("state")}, {"theme", app.saved.at("theme")}, {"width", 980}, {"height", 680}});
        }
        std::ofstream(output / "manifest.json") << manifest.dump(2) << '\n'; return 0;
      }
      if (codex_render) {
        const auto contract = CodexContract();
        for (const auto& state : contract.at("settings").at("states")) {
          app.saved["activeConnector"] = "codex-cli";
          app.codex_checked = true; app.codex_busy = state.at("running");
          app.codex_login_running = state.at("running"); app.codex_credential = state.at("credential");
          app.codex_error = state.at("ready") == true ? CodexError::None : state.at("state") == "missing" ? CodexError::Missing : CodexError::LoginRequired;
          app.codex_url = state.at("copyLink") == true ? "https://auth.openai.com/public-fixture" : "";
          app.codex_feedback = state.at("feedback"); app.codex_feedback_error = state.at("state") == "failed";
          app.Select("core.connectors", "ai-model");
          gtk_window_resize(GTK_WINDOW(app.window), 980, 680); SettleLayout();
          const auto name = "codex-" + state.at("state").get<std::string>() + ".png";
          if (!Render(app.root, (output / name).string())) return 1;
          manifest.push_back({{"file", name}, {"state", state.at("state")}, {"theme", app.saved.at("theme")}, {"width", 980}, {"height", 680}});
        }
        std::ofstream(output / "manifest.json") << manifest.dump(2) << '\n'; return 0;
      }
      if (gateway_render) {
        for (bool enabled : {true, false}) for (const auto* client : {"cursor", "codex", "claudeCode", "genericMCP"}) {
          app.saved["gatewayEnabled"] = enabled;
          app.saved["gatewayPort"] = 47700;
          app.gateway_client = client;
          app.Select("core.connectors", "local-gateway");
          gtk_window_resize(GTK_WINDOW(app.window), 980, 680);
          SettleLayout();
          const std::string name = std::string("gateway-") + client + (enabled ? "-enabled.png" : "-disabled.png");
          if (!Render(app.root, (output / name).string())) return 1;
          manifest.push_back({{"file", name}, {"client", client}, {"enabled", enabled}, {"theme", app.saved.at("theme")}, {"width", 980}, {"height", 680}});
        }
        std::ofstream(output / "manifest.json") << manifest.dump(2) << '\n';
        return 0;
      }
      for (const auto &route : app.routes)
        for (const auto &page : route.at("subpages")) {
          app.Select(route.at("id"), page[0]);
          gtk_window_resize(GTK_WINDOW(app.window), 980, 680);
          SettleLayout();
          const std::string name = route.at("id").get<std::string>() + "--" +
                                   page[0].get<std::string>() + ".png";
          if (!Render(app.root, (output / name).string()))
            throw std::runtime_error("Render failed");
          manifest.push_back({{"routeID", route.at("id")},
                              {"subpageID", page[0]},
                              {"file", name}});
        }
      std::ofstream file(output / "manifest.json");
      file << manifest.dump(2) << '\n';
      return file ? 0 : 1;
    }
    return 0;
  } catch (const std::exception &) {
    std::cerr
        << "XSIME 设置无法启动，请检查私有配置的格式和权限；现有文件已保留。\n";
    return 1;
  }
}
