#include "../../product_brand.hpp"
#include "background_jobs.hpp"
#include "built_in_ai.hpp"
#include "capsule_text.hpp"
#include "chat_jobs.hpp"
#include "clipboard_desktop.hpp"
#include "desktop.hpp"
#include "inbox_actions.hpp"
#include "launcher_client.hpp"
#include "mail_workspace.hpp"
#include "mailbox_buffer_client.hpp"
#include "mailbox_toast.hpp"
#include "mailbox_tokens.hpp"
#include "mailbox_workspace.hpp"
#include "native_mail_contract.hpp"
#include "official_catalog.hpp"
#include "phone_sending.hpp"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <ctime>
#include <deque>
#include <map>
#include <mutex>
#include <set>

namespace rimes::mailbox {
namespace {
using namespace rimes::desktop;
const Json& Tokens() {
    static const auto value = Json::parse(kMailboxTokens);
    return value;
}
int Metric(const char* name) { return Tokens().at("metrics").at(name); }
std::string Plugin(const std::string& module) { return "builtin.mailbox." + module; }
bool IsModule(const std::string& module) {
    return module == "inbox" || module == "chat" || module == "terminal" || module == "mail";
}
/// Terminal and mail render their own full-height views instead of the thread layout.
bool Standalone(const std::string& module) { return module == "terminal" || module == "mail"; }
const Json& MailModule() {
    static const Json value = Json::parse(rimes::native::kMailContract).at("module");
    return value;
}
std::string Caption(const std::string& module) {
    for (const auto& entry : Tokens().at("modules"))
        if (entry.at("id") == module)
            return entry.at("title");
    if (module == "mail")
        return MailModule().at("title");
    return module;
}
void Post(std::function<void()> fn) {
    g_idle_add_full(
        G_PRIORITY_DEFAULT,
        +[](gpointer data) -> gboolean {
            (*static_cast<std::function<void()>*>(data))();
            return G_SOURCE_REMOVE;
        },
        new std::function<void()>(std::move(fn)),
        +[](gpointer data) { delete static_cast<std::function<void()>*>(data); });
}
// Another part of XSIME may be using the files for a moment. Nothing was written
// then, so what was pressed is tried again. Never on the window's own thread.
void Patiently(const std::function<void()>& action) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    for (;;) {
        try {
            return action();
        } catch (const runtime::StorageBusy&) {
            if (std::chrono::steady_clock::now() >= until)
                throw;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
}
// The row on screen may lag behind the last write. Only a changed conversation
// refuses what was pressed.
Json Stored(const Store& store, const Json& row) {
    auto stored = store.Get(row.at("id"));
    return ConversationRevision(stored) == ConversationRevision(row) ? stored : row;
}
GtkWidget* Named(GtkWidget* widget, const char* name) {
    gtk_widget_set_name(widget, name);
    return widget;
}
GtkWidget* Pad(GtkWidget* widget, int padding = 16) {
    auto* box = Column(0);
    gtk_container_set_border_width(GTK_CONTAINER(box), padding);
    Add(box, widget, true);
    return box;
}
GtkWidget* Surface(GtkWidget* child, const char* style) {
    auto* surface = Class(gtk_event_box_new(), style);
    gtk_container_add(GTK_CONTAINER(surface), child);
    return surface;
}
GtkWidget* Scroll(GtkWidget* child) {
    auto* view = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(view), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(view), child);
    return view;
}
GtkWidget* LineLabel(const std::string& text, const char* style, int line_height) {
    auto* label = Label(text, style);
    auto* attributes = pango_attr_list_new();
    pango_attr_list_insert(attributes,
                           pango_attr_line_height_new_absolute(line_height * PANGO_SCALE));
    gtk_label_set_single_line_mode(GTK_LABEL(label), TRUE);
    gtk_label_set_attributes(GTK_LABEL(label), attributes);
    pango_attr_list_unref(attributes);
    return label;
}
const Json& ModuleContract(const std::string& module) {
    for (const auto& value : Tokens().at("modules"))
        if (value.at("id") == module)
            return value;
    if (module == "mail")
        return MailModule();
    throw std::runtime_error("Unknown Mailbox module");
}
GtkWidget* Paragraph(const std::string& body, const char* css = "mailbox-body") {
    auto* label = Label(body, css);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_NONE);
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 1);
    gtk_label_set_selectable(GTK_LABEL(label), TRUE);
    return label;
}
GtkWidget* Prose(const std::string& text) {
    auto* view = Class(gtk_text_view_new(), "mailbox-body");
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view), false);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view), false);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_pixels_inside_wrap(GTK_TEXT_VIEW(view), Metric("bodyLineSpacing"));
    auto* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    gtk_text_buffer_set_text(buffer, text.c_str(), text.size());
    // AppKit leaves paragraph spacing between paragraphs, not below the last.
    // A size request cannot shrink GTK's natural height, so set the spacing on
    // all preceding paragraphs instead of subtracting it from the allocation.
    auto* paragraph = gtk_text_buffer_create_tag(buffer, nullptr, "pixels-below-lines",
                                                 Metric("bodyParagraphSpacing"), nullptr);
    GtkTextIter start, last;
    gtk_text_buffer_get_start_iter(buffer, &start);
    gtk_text_buffer_get_end_iter(buffer, &last);
    gtk_text_iter_set_line_offset(&last, 0);
    gtk_text_buffer_apply_tag(buffer, paragraph, &start, &last);
    // GTK drops a new size asked for during an allocation: a long message kept
    // the height of its first, narrower layout and ended in an empty page.
    g_signal_connect(view, "size-allocate",
                     G_CALLBACK((+[](GtkWidget* widget, GtkAllocation*, gpointer) {
                         g_idle_add_full(
                             GTK_PRIORITY_RESIZE,
                             +[](gpointer raw) -> gboolean {
                                 auto* widget = static_cast<GtkWidget*>(raw);
                                 auto* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(widget));
                                 GtkTextIter end;
                                 gtk_text_buffer_get_end_iter(buffer, &end);
                                 int y = 0, height = 0;
                                 gtk_text_view_get_line_yrange(GTK_TEXT_VIEW(widget), &end, &y,
                                                               &height);
                                 int requested = 0;
                                 gtk_widget_get_size_request(widget, nullptr, &requested);
                                 const int needed = std::max(1, y + height);
                                 if (requested != needed)
                                     gtk_widget_set_size_request(widget, -1, needed);
                                 return G_SOURCE_REMOVE;
                             },
                             g_object_ref(widget), g_object_unref);
                     })),
                     nullptr);
    return view;
}
std::string Text(GtkWidget* view) {
    auto* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    GtkTextIter a{}, b{};
    gtk_text_buffer_get_bounds(buffer, &a, &b);
    auto* raw = gtk_text_buffer_get_text(buffer, &a, &b, FALSE);
    std::string result = raw;
    g_free(raw);
    return result;
}
std::string Time(double seconds) {
    if (seconds < -62135596800.0 || seconds > 253402300799.0)
        return "";
    auto value = static_cast<std::time_t>(seconds + 978307200.0);
    std::tm local{};
    localtime_r(&value, &local);
    char buffer[32]{};
    auto now = std::time(nullptr);
    std::tm today{};
    localtime_r(&now, &today);
    const bool same_day = today.tm_year == local.tm_year && today.tm_yday == local.tm_yday;
    std::strftime(buffer, sizeof(buffer), same_day ? "%H:%M" : "%m-%d %H:%M", &local);
    return buffer;
}
void ApplyTheme(const std::string& requested, GtkWidget* root) {
    auto theme = requested == "liquidGlass" ? "day" : requested;
    if (!Tokens().at("palettes").contains(theme))
        theme = "night";
    Theme(theme);
    const auto& palette = Tokens().at("palettes").at(theme);
    auto c = [&](const char* name) { return palette.at(name).get<std::string>(); };
    auto alpha = [&](const char* name, double value) {
        const auto color = c(name);
        return color.substr(0, color.find_last_of(',') + 1) + std::to_string(value) + ")";
    };
    const std::string css =
        ".mailbox, .mailbox viewport, .mailbox textview, .mailbox textview text { background: " +
        c("background") + "; color: " + c("label") +
        "; }"
        ".mailbox * { font-family: 'SF Pro Text', Inter, 'Noto Sans CJK SC', sans-serif; "
        "font-size: 13px; }"
        ".mailbox label { color: " +
        c("label") + "; } .mailbox .mailbox-secondary { color: " + c("secondary") +
        "; }"
        ".mailbox .mailbox-side, .mailbox .mailbox-note, .mailbox .mailbox-composer, .mailbox "
        ".mailbox-composer textview, .mailbox .mailbox-composer text { background: " +
        c("sidebar") +
        "; }"
        ".mailbox .mailbox-brand { font-size: 22px; font-weight: 600; color: " +
        c("accent") +
        "; }"
        ".mailbox .mailbox-heading { font-size: 16px; font-weight: 600; } .mailbox "
        ".mailbox-list-title { font-size: 19px; font-weight: 600; }"
        ".mailbox .mailbox-source, .mailbox .mailbox-hint { font-size: 11px; color: " +
        c("secondary") +
        "; }"
        ".mailbox .mailbox-time { font-size: 10px; color: " +
        c("secondary") +
        "; } .mailbox .mailbox-author { font-size: 12px; font-weight: 600; }"
        ".mailbox .mailbox-body { font-size: 14px; } .mailbox .mailbox-welcome { font-size: 23px; "
        "font-weight: 500; }"
        ".mailbox button { background: " +
        c("control") + "; color: " + c("label") +
        "; min-width: 0; min-height: 0; padding: 0 9px; border: 1px solid " +
        alpha("separator", 0.3) +
        "; border-radius: 6px; }"
        ".mailbox button label { color: inherit; font-size: 12px; } .mailbox button:hover { "
        "background: " +
        c("selection") +
        "; }"
        ".mailbox button.mailbox-nav { background: transparent; border: 0; border-radius: 8px; "
        "padding: 0; }"
        ".mailbox button.mailbox-nav label { font-size: 11px; color: " +
        c("secondary") +
        "; }"
        ".mailbox button.mailbox-nav.selected { background: " +
        c("selection") +
        "; } .mailbox button.mailbox-nav.selected label, .mailbox button.mailbox-nav.selected "
        ".glyph { color: " +
        c("accent") +
        "; font-weight: 600; }"
        ".mailbox .mailbox-badge { background: " +
        c("accent") + "; color: " + c("background") +
        "; border-radius: 7px; font-size: 9px; font-weight: 600; }"
        ".mailbox button.mailbox-list-row { background: transparent; border: 0; padding: 0; "
        "border-radius: 7px; margin: 3px 7px; }"
        ".mailbox button.mailbox-list-row.selected { background: " +
        c("selection") +
        "; } .mailbox .mailbox-list-name { font-size: 13px; font-weight: 600; }"
        ".mailbox .mailbox-list-preview { font-size: 11px; color: " +
        c("secondary") +
        "; } .mailbox .mailbox-list-meta { font-size: 10px; color: " + c("tertiary") +
        "; }"
        ".mailbox .mailbox-unread { color: " +
        c("accent") +
        "; }"
        ".mailbox button.mailbox-tool { background: transparent; border: 0; padding: 0; } .mailbox "
        "button.mailbox-tool:hover { background: " +
        c("selection") +
        "; }"
        ".mailbox #mailbox-model-picker button, .mailbox #mailbox-model-picker cellview { "
        "font-size: 11px; min-height: 0; padding: 0 4px; }"
        ".mailbox button.mailbox-send { background: " +
        c("accent") + "; color: " + c("background") +
        "; }"
        ".mailbox .mailbox-composer { border-radius: 12px; } .mailbox .mailbox-composer textview { "
        "font-size: 14px; }"
        ".mailbox .mailbox-divider { background: " +
        c("separator") +
        "; min-height: 1px; }"
        ".mailbox entry { background: alpha(" +
        c("label") + ", 0.1); color: " + c("label") +
        "; min-height: 18px; padding: 0 5px; font-size: 12px; }"
        ".mailbox button.mailbox-filter { border-radius: 0; padding: 0 2px; min-height: 20px; "
        "background: alpha(" +
        c("label") +
        ", 0.04); border: 0; }"
        ".mailbox button.mailbox-filter label { font-size: 10px; } .mailbox "
        "button.mailbox-filter.selected { background: alpha(" +
        c("label") +
        ", 0.25); border-radius: 5px; }"
        ".mailbox .mailbox-scrim { background: alpha(black, 0.08); border: 0; border-radius: 0; }";
    const std::string details =
        ".mailbox .mailbox-action .glyph { color: " + c("label") +
        "; }"
        ".mailbox .mailbox-note textview, .mailbox .mailbox-note textview text { background: " +
        c("sidebar") +
        "; }"
        ".mailbox .mailbox-side viewport { background: " +
        c("sidebar") +
        "; }"
        ".mailbox button.mailbox-nav label.mailbox-badge, .mailbox button.mailbox-nav.selected "
        "label.mailbox-badge { font-size: 9px; color: " +
        c("background") +
        "; }"
        ".mailbox .mailbox-placeholder { font-size: 14px; color: " +
        c("tertiary") +
        "; }"
        ".mailbox button.mailbox-send:disabled { background: " +
        c("background") + "; color: " + c("tertiary") + "; opacity: 1; }";
    auto* provider = gtk_css_provider_new();
    GError* error = nullptr;
    if (!gtk_css_provider_load_from_data(provider, (css + details).c_str(), -1, &error)) {
        g_clear_error(&error);
        g_object_unref(provider);
        throw std::runtime_error("Mailbox 主题无法加载");
    }
    auto* old = static_cast<GtkCssProvider*>(g_object_get_data(G_OBJECT(root), "mailbox-css"));
    if (old)
        gtk_style_context_remove_provider_for_screen(gtk_widget_get_screen(root),
                                                     GTK_STYLE_PROVIDER(old));
    gtk_style_context_add_provider_for_screen(gtk_widget_get_screen(root),
                                              GTK_STYLE_PROVIDER(provider),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    g_object_set_data_full(G_OBJECT(root), "mailbox-css", provider, g_object_unref);
}
} // namespace
struct Workspace::Impl {
    struct Access {
        std::mutex mutex;
        bool protected_session = true, alive = true;
        std::uint64_t epoch = 0;
    };
    const bool fixture;
    std::filesystem::path root = runtime::UserRoot() / "mailbox";
    plugins::PackageStore packages{runtime::UserRoot() / "plugins", plugins::OfficialCatalog(),
                                   plugins::BundledPackages(), plugins::CompiledAdapters(),
                                   RIMES_PRODUCT_VERSION};
    std::shared_ptr<Access> access = std::make_shared<Access>();
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
    std::shared_ptr<std::atomic<bool>> load_token = std::make_shared<std::atomic<bool>>(false);
    runtime::BackgroundJobs jobs, preview_jobs;
    ChatJobs chat_jobs;
    Json chat_models = Json::array(), fixture_previews = Json::object();
    std::set<std::string> chat_submitting;
    std::string chat_model, pending_chat_selection;
    GtkWidget *model_picker = nullptr, *streaming = nullptr, *cancel_chat = nullptr,
              *retry_chat = nullptr;
    std::unique_ptr<capsule::DesktopClipboard> clipboard;
    std::vector<std::pair<GtkWidget*, bool>> message_actions;
    std::deque<std::function<void()>> previews;
    bool preview_running = false;
    GtkWidget *window, *root_view, *rail, *navigation, *content, *overlay, *layout, *side, *main,
        *index, *search, *filters, *heading, *source, *toolbar, *transcript, *composer, *hint,
        *send, *feedback, *scrim, *placeholder;
    GtkWidget *badge = nullptr, *mail_badge = nullptr;
    std::unique_ptr<CompletionToast> toast;
    std::unique_ptr<account::PhoneSending> phones;
    std::unique_ptr<TerminalWorkspace> terminal;
    std::unique_ptr<MailWorkspace> mail;
    std::map<std::string, std::string> notified;
    std::map<std::string, GtkWidget*> nav;
    std::map<std::string, std::string> grants, selections, drafts, queries, filter_values;
    std::map<std::string, std::uint64_t> draft_revisions;
    std::map<std::string, std::optional<bool>> sidebar_preferences;
    Snapshot state{{{"schemaVersion", 1}, {"nextSequence", 1}, {"threads", Json::array()}}, ""};
    std::string module = "inbox", selected, theme = "night", rendered_revision;
    bool busy = false, ready = false, storage_available = false, restoring = false, narrow = false,
         sidebar_visible = false, overlay_sidebar = false, prefs_available = true;
    std::function<void()> after_busy;
    int width = 1000, height = 700;
    GtkWidget* dialog = nullptr;
    std::map<std::string, bool> creating;
    guint geometry_timer = 0, refresh_timer = 0;
    bool refresh_running = false, refresh_again = false;
    unsigned refresh_backoff = 50;
    std::vector<GFileMonitor*> monitors;

    Impl(GtkApplication* app, bool preview) : fixture(preview) {
        access->protected_session = !fixture;
        window = fixture ? gtk_offscreen_window_new()
                 : app   ? gtk_application_window_new(app)
                         : gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_title(GTK_WINDOW(window), "Mailbox");
        gtk_window_set_role(GTK_WINDOW(window), "xsime-mailbox");
        gtk_window_set_default_size(GTK_WINDOW(window), Metric("defaultWidth"),
                                    Metric("defaultHeight"));
        GdkGeometry minimum{};
        minimum.min_width = Metric("minimumWidth");
        minimum.min_height = Metric("minimumHeight");
        gtk_window_set_geometry_hints(GTK_WINDOW(window), nullptr, &minimum, GDK_HINT_MIN_SIZE);
        root_view = Named(Class(Row(0), "mailbox"), "mailbox-root");
        gtk_container_add(GTK_CONTAINER(window), root_view);
        rail = Class(Column(20), "mailbox-side");
        gtk_widget_set_size_request(rail, Metric("railWidth"), -1);
        Add(root_view, rail);
        auto* rail_inner = Column(20);
        gtk_container_set_border_width(GTK_CONTAINER(rail_inner), 8);
        gtk_widget_set_margin_top(rail_inner, 8);
        gtk_widget_set_margin_bottom(rail_inner, 4);
        Add(rail, rail_inner, true);
        auto* brand = Label("M", "mailbox-brand");
        gtk_label_set_xalign(GTK_LABEL(brand), 0.5);
        Add(rail_inner, brand);
        navigation = Column(8);
        Add(rail_inner, navigation);
        Add(rail_inner, gtk_label_new(""), true);
        auto* settings = IconButton("slider.horizontal.3", "管理 Mailbox 插件", [this] {
            LauncherCall("Open", "settings", nullptr, [life = alive, this](Json result) {
                if (life->load() && !result.value("ok", false))
                    Notice(result.value("message", "无法打开设置"));
            });
        });
        gtk_widget_set_halign(settings, GTK_ALIGN_CENTER);
        gtk_widget_set_size_request(settings, 28, 28);
        Add(rail_inner, settings);
        content = Column(0);
        Add(root_view, content, true);
        BuildMessages();
        gtk_widget_show_all(overlay);
        gtk_widget_set_no_show_all(overlay, TRUE);
        terminal = std::make_unique<TerminalWorkspace>(GTK_WINDOW(window), [this](const std::string& id) {
            SelectModule("inbox", false); SelectThread(id);
        }, [this] { Refresh(); });
        Add(content, terminal->Widget(), true);
        MailWorkspace::Options mail_options;
        mail_options.offline = fixture;
        if (fixture)
            mail_options.root = root / "mail-fixture";
        mail = std::make_unique<MailWorkspace>(GTK_WINDOW(window), Tokens().at("metrics"),
                                               [this] { UpdateNavigation(); }, mail_options);
        gtk_widget_set_no_show_all(mail->Widget(), TRUE);
        gtk_widget_hide(mail->Widget());
        Add(content, mail->Widget(), true);
        ApplyTheme(theme, root_view);
        g_signal_connect(window, "delete-event",
                         G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer p) -> gboolean {
                             static_cast<Impl*>(p)->Hide();
                             return TRUE;
                         }),
                         this);
        g_signal_connect_after(window, "focus-in-event",
                               G_CALLBACK(+[](GtkWidget*, GdkEventFocus*, gpointer p) -> gboolean {
                                   static_cast<Impl*>(p)->MarkRead();
                                   return FALSE;
                               }),
                               this);
        g_signal_connect(window, "key-press-event",
                         G_CALLBACK(+[](GtkWidget*, GdkEventKey* event, gpointer p) -> gboolean {
                             auto* self = static_cast<Impl*>(p);
                             // Escape and Ctrl+W belong to the shell/editor while a PTY is focused.
                             auto* focus = gtk_window_get_focus(GTK_WINDOW(self->window));
                             if (self->module == "terminal" && focus && VTE_IS_TERMINAL(focus))
                                 return FALSE;
                             if (event->keyval == GDK_KEY_Escape) {
                                 if (self->overlay_sidebar)
                                     self->Dismiss();
                                 else
                                     self->Hide();
                                 return TRUE;
                             }
                             if ((event->state & GDK_CONTROL_MASK) && event->keyval == GDK_KEY_w) {
                                 self->Hide();
                                 return TRUE;
                             }
                             return FALSE;
                         }),
                         this);
        g_signal_connect(
            window, "configure-event",
            G_CALLBACK(+[](GtkWidget*, GdkEventConfigure* event, gpointer p) -> gboolean {
                auto* self = static_cast<Impl*>(p);
                if (!self->fixture && gtk_widget_get_visible(self->window) &&
                    !gtk_window_is_maximized(GTK_WINDOW(self->window))) {
                    self->width = event->width;
                    self->height = event->height;
                    self->SaveGeometrySoon();
                }
                return FALSE;
            }),
            this);
        if (!fixture) {
            clipboard = std::make_unique<capsule::DesktopClipboard>(
                capsule::DesktopClipboard::Capture{}, [](std::string) {});
            clipboard->Configure(false, true);
            phones = std::make_unique<account::PhoneSending>([this] {
                rendered_revision.clear();
                if (ready) RenderDetail();
            });
            g_signal_connect(window, "map", G_CALLBACK((+[](GtkWidget*, gpointer p) { static_cast<Impl*>(p)->phones->Look(); })), this);
            Watch(root);
            Watch(runtime::UserRoot() / "plugins");
            Watch(runtime::UserRoot() / "configuration");
            Refresh();
        }
    }
    ~Impl() {
        {
            std::lock_guard<std::mutex> lock(access->mutex);
            access->alive = false;
            ++access->epoch;
        }
        alive->store(false);
        load_token->store(true);
        if (geometry_timer)
            g_source_remove(geometry_timer);
        if (refresh_timer)
            g_source_remove(refresh_timer);
        for (auto* monitor : monitors) {
            g_file_monitor_cancel(monitor);
            g_object_unref(monitor);
        }
        chat_jobs.Shutdown();
        jobs.Shutdown();
        preview_jobs.Shutdown();
        clipboard.reset();
        toast.reset();
        terminal.reset();
        mail.reset();
        if (dialog)
            gtk_widget_destroy(dialog);
        if (auto* provider =
                static_cast<GtkCssProvider*>(g_object_get_data(G_OBJECT(root_view), "mailbox-css")))
            gtk_style_context_remove_provider_for_screen(gtk_widget_get_screen(root_view),
                                                         GTK_STYLE_PROVIDER(provider));
        g_signal_handlers_disconnect_by_data(window, this);
        gtk_widget_destroy(window);
    }
    void Notice(const std::string& message) {
        gtk_label_set_text(GTK_LABEL(feedback), message.c_str());
        gtk_widget_set_visible(feedback, !message.empty());
    }
    void BuildMessages() {
        overlay = Named(gtk_overlay_new(), "mailbox-workspace");
        Add(content, overlay, true);
        layout = Row(0);
        gtk_container_add(GTK_CONTAINER(overlay), layout);
        main = Column(0);
        side = Class(Column(0), "mailbox-side");
        Add(layout, side);
        Add(layout, main, true);
        auto* title_row = Row(0);
        auto* list_title = Named(Label("收件箱", "mailbox-list-title"), "mailbox-list-title");
        Add(title_row, list_title, true);
        auto* new_chat =
            Named(IconButton("square.and.pencil", "新对话", [this] { SelectThread(""); }),
                  "mailbox-new-chat");
        Class(new_chat, "mailbox-tool");
        gtk_widget_set_size_request(new_chat, 28, 28);
        gtk_widget_show_all(new_chat);
        gtk_widget_set_no_show_all(new_chat, TRUE);
        Add(title_row, new_chat);
        auto* close = IconButton("chevron.left", "收起列表", [this] { ToggleSidebar(); });
        Class(close, "mailbox-tool");
        Add(title_row, close);
        search = Named(gtk_search_entry_new(), "mailbox-search");
        g_signal_connect(search, "search-changed",
                         G_CALLBACK(+[](GtkSearchEntry* entry, gpointer p) {
                             auto* self = static_cast<Impl*>(p);
                             self->queries[self->module] = gtk_entry_get_text(GTK_ENTRY(entry));
                             self->RenderIndex();
                         }),
                         this);
        filters = Row(0);
        gtk_box_set_homogeneous(GTK_BOX(filters), TRUE);
        for (const auto& pair :
             std::vector<std::pair<std::string, std::string>>{{"all", "全部"},
                                                              {"unread", "未读"},
                                                              {"attention", "待处理"},
                                                              {"archived", "归档"}}) {
            auto* button = Button(
                pair.second,
                [this, id = pair.first] {
                    filter_values[module] = id;
                    RenderIndex();
                },
                "mailbox-filter");
            Named(button, ("mailbox-filter-" + pair.first).c_str());
            Add(filters, button, true);
        }
        auto* list_header = Column(12);
        Add(list_header, title_row);
        Add(list_header, search);
        Add(list_header, filters);
        Add(side, Pad(list_header));
        index = Named(Column(0), "mailbox-index");
        Add(side, Scroll(index), true);
        auto* top = Row(12);
        auto* titles = Column(4);
        heading = Named(LineLabel("", "mailbox-heading", 19), "mailbox-heading");
        source = Named(LineLabel("", "mailbox-source", 13), "mailbox-source");
        Add(titles, heading);
        Add(titles, source);
        Add(top, titles, true);
        toolbar = Row(4);
        Add(top, toolbar);
        Add(main, Pad(top));
        auto* line = Class(gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), "mailbox-divider");
        gtk_widget_set_size_request(line, -1, 1);
        Add(main, line);
        transcript = Named(Column(0), "mailbox-transcript");
        Add(main, Scroll(transcript), true);
        composer = Named(gtk_text_view_new(), "mailbox-composer-input");
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(composer), GTK_WRAP_WORD_CHAR);
        gtk_text_view_set_top_margin(GTK_TEXT_VIEW(composer), 6);
        gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(composer), 6);
        auto* scroll = Scroll(composer);
        gtk_widget_set_size_request(scroll, -1, 60);
        auto* composer_overlay = gtk_overlay_new();
        gtk_container_add(GTK_CONTAINER(composer_overlay), scroll);
        placeholder = Label("写下本地备注…", "mailbox-placeholder");
        gtk_widget_set_halign(placeholder, GTK_ALIGN_START);
        gtk_widget_set_valign(placeholder, GTK_ALIGN_START);
        gtk_widget_set_margin_top(placeholder, 6);
        gtk_widget_set_no_show_all(placeholder, TRUE);
        gtk_overlay_add_overlay(GTK_OVERLAY(composer_overlay), placeholder);
        gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(composer_overlay), placeholder, TRUE);
        auto* actions = Row(Metric("actionSpacing"));
        model_picker = Named(gtk_combo_box_text_new(), "mailbox-model-picker");
        gtk_widget_set_no_show_all(model_picker, TRUE);
        gtk_widget_set_size_request(model_picker, -1, 18);
        auto* cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(model_picker));
        for (auto* item = cells; item; item = item->next)
            if (GTK_IS_CELL_RENDERER_TEXT(item->data))
                g_object_set(item->data, "ellipsize", PANGO_ELLIPSIZE_MIDDLE, "max-width-chars", 32,
                             nullptr);
        g_list_free(cells);
        Add(actions, model_picker);
        g_signal_connect(model_picker, "changed", G_CALLBACK(+[](GtkComboBox* widget, gpointer p) {
                             auto* self = static_cast<Impl*>(p);
                             if (self->restoring)
                                 return;
                             const auto* id = gtk_combo_box_get_active_id(widget);
                             self->chat_model = id ? id : "";
                             self->ComposerState();
                         }),
                         this);
        hint = Label("", "mailbox-hint");
        Add(actions, hint, true);
        send = Named(Button("添加备注", [this] { Submit(); }, "mailbox-send"), "mailbox-send");
        gtk_button_set_image(GTK_BUTTON(send), Icon("arrow.up", 12));
        gtk_button_set_always_show_image(GTK_BUTTON(send), TRUE);
        gtk_widget_set_size_request(send, -1, 28);
        Add(actions, send);
        auto* input = Column(5);
        Add(input, composer_overlay);
        Add(input, actions);
        auto* input_frame = Surface(Pad(input, 10), "mailbox-composer");
        auto* footer = Column(7);
        Add(footer, input_frame);
        feedback = Named(Label("", "mailbox-hint"), "mailbox-feedback");
        Add(footer, feedback);
        Add(main, Pad(footer));
        gtk_widget_set_no_show_all(feedback, TRUE);
        gtk_widget_hide(feedback);
        g_signal_connect(gtk_text_view_get_buffer(GTK_TEXT_VIEW(composer)), "changed",
                         G_CALLBACK(+[](GtkTextBuffer*, gpointer p) {
                             auto* self = static_cast<Impl*>(p);
                             if (!self->restoring) {
                                 self->drafts[self->DraftKey()] = Text(self->composer);
                                 ++self->draft_revisions[self->DraftKey()];
                             }
                             self->ComposerState();
                         }),
                         this);
        // Give the active input method first refusal on Return; a preedit commit
        // must never submit the composer. Shift/Alt+Return insert a newline.
        g_signal_connect(composer, "key-press-event",
                         G_CALLBACK(+[](GtkWidget*, GdkEventKey* event, gpointer p) -> gboolean {
                             if (event->keyval == GDK_KEY_Return &&
                                 !(event->state & (GDK_SHIFT_MASK | GDK_MOD1_MASK))) {
                                 auto* self = static_cast<Impl*>(p);
                                 if (gtk_text_view_im_context_filter_keypress(
                                         GTK_TEXT_VIEW(self->composer), event))
                                     return TRUE;
                                 self->Submit();
                                 return TRUE;
                             }
                             return FALSE;
                         }),
                         this);
        scrim = Class(Button("", [this] { Dismiss(); }), "mailbox-scrim");
        gtk_overlay_add_overlay(GTK_OVERLAY(overlay), scrim);
        gtk_widget_set_no_show_all(scrim, TRUE);
        gtk_widget_hide(scrim);
        atk_object_set_name(gtk_widget_get_accessible(scrim), "收起侧栏");
        // GTK may forget a widget that is shown while sizes are being handed out,
        // so the list comes and goes right after that.
        g_signal_connect(content, "size-allocate",
                         G_CALLBACK(+[](GtkWidget*, GdkRectangle* area, gpointer p) {
                             auto* self = static_cast<Impl*>(p);
                             if ((area->width < Metric("sidebarBreakpoint")) != self->narrow)
                                 Post([self, life = self->alive] {
                                     if (life->load())
                                         self->Layout();
                                 });
                         }),
                         this);
    }
    GtkWidget* Find(GtkWidget* widget, const char* name) {
        if (std::string(gtk_widget_get_name(widget)) == name)
            return widget;
        if (!GTK_IS_CONTAINER(widget))
            return nullptr;
        auto* children = gtk_container_get_children(GTK_CONTAINER(widget));
        GtkWidget* result = nullptr;
        for (auto* n = children; n && !result; n = n->next)
            result = Find(GTK_WIDGET(n->data), name);
        g_list_free(children);
        return result;
    }
    std::string DraftKey() const { return module + ":" + selected; }
    bool Protected() const {
        std::lock_guard<std::mutex> lock(access->mutex);
        return access->protected_session;
    }
    bool Allowed() const {
        return !Protected() && grants.count(module) && storage_available && !fixture;
    }
    const Json* Selected() const {
        for (const auto& thread : state.document.at("threads"))
            if (thread.at("id") == selected)
                return &thread;
        return nullptr;
    }
    void Revoke() {
        if (terminal) terminal->Suspend();
        {
            std::lock_guard<std::mutex> lock(access->mutex);
            ++access->epoch;
        }
        if (clipboard)
            clipboard->CancelWrites();
    }
    void Hide() {
        Revoke();
        if (dialog)
            gtk_widget_destroy(dialog);
        gtk_widget_hide(window);
    }
    void Protect(bool value) {
        {
            std::lock_guard<std::mutex> lock(access->mutex);
            access->protected_session = value;
            if (value)
                ++access->epoch;
        }
        if (clipboard)
            clipboard->Configure(false, value);
        if (value) {
            chat_jobs.CancelAll();
            if (toast) toast->Hide();
            if (dialog)
                gtk_widget_destroy(dialog);
            gtk_widget_hide(window);
        }
        terminal->SetEnabled(!value && grants.count("terminal") && storage_available);
        mail->SetEnabled(!value && grants.count("mail"));
        ComposerState();
    }
    void RenderNavigation() {
        Clear(navigation);
        nav.clear();
        badge = mail_badge = nullptr;
        for (const auto& name : {"terminal", "chat", "inbox", "mail"}) {
            if (!grants.count(name))
                continue;
            auto* button = Button("", [this, name] { SelectModule(name); }, "mailbox-nav");
            Named(button, ("mailbox-nav-" + std::string(name)).c_str());
            gtk_container_remove(GTK_CONTAINER(button), gtk_bin_get_child(GTK_BIN(button)));
            auto* face = gtk_overlay_new();
            auto* column = Column(5);
            gtk_widget_set_margin_top(column, 8);
            gtk_widget_set_margin_bottom(column, 7);
            auto* icon = Icon(ModuleContract(name).at("symbol"), 18);
            gtk_widget_set_halign(icon, GTK_ALIGN_CENTER);
            Add(column, icon);
            auto* label = Label(Caption(name));
            gtk_label_set_xalign(GTK_LABEL(label), 0.5);
            Add(column, label);
            gtk_container_add(GTK_CONTAINER(face), column);
            if (std::string(name) == "inbox" || std::string(name) == "mail") {
                auto* count = Class(Label(""), "mailbox-badge");
                gtk_label_set_xalign(GTK_LABEL(count), 0.5);
                gtk_widget_set_size_request(count, 16, 14);
                gtk_widget_set_halign(count, GTK_ALIGN_END);
                gtk_widget_set_valign(count, GTK_ALIGN_START);
                gtk_widget_set_margin_top(count, 5);
                gtk_overlay_add_overlay(GTK_OVERLAY(face), count);
                (std::string(name) == "inbox" ? badge : mail_badge) = count;
            }
            gtk_container_add(GTK_CONTAINER(button), face);
            gtk_widget_set_size_request(button, Metric("navigationWidth"),
                                        Metric("navigationHeight"));
            atk_object_set_name(gtk_widget_get_accessible(button), Caption(name).c_str());
            Add(navigation, button);
            nav[name] = button;
        }
        gtk_widget_show_all(navigation);
        UpdateNavigation();
    }
    void UpdateNavigation() {
        for (const auto& pair : nav) {
            auto* context = gtk_widget_get_style_context(pair.second);
            if (pair.first == module)
                gtk_style_context_add_class(context, "selected");
            else
                gtk_style_context_remove_class(context, "selected");
        }
        if (badge) {
            auto count = Unread(state);
            auto title = count > 9 ? "9+" : std::to_string(count);
            gtk_label_set_text(GTK_LABEL(badge), title.c_str());
            gtk_widget_set_visible(badge, count > 0);
            auto label = count ? "收件，" + std::to_string(count) + " 条未读" : "收件";
            atk_object_set_name(gtk_widget_get_accessible(nav.at("inbox")), label.c_str());
        }
        if (mail_badge && mail) {
            const auto count = mail->UnreadCount();
            const auto title = count > 9 ? "9+" : std::to_string(count);
            gtk_label_set_text(GTK_LABEL(mail_badge), title.c_str());
            gtk_widget_set_visible(mail_badge, count > 0);
            const auto label = count ? "邮箱，" + std::to_string(count) + " 封未读" : std::string("邮箱");
            atk_object_set_name(gtk_widget_get_accessible(nav.at("mail")), label.c_str());
        }
    }
    void SelectModule(const std::string& requested, bool mark_read = true) {
        if (!IsModule(requested) || !grants.count(requested))
            return;
        Revoke();
        module = requested;
        gtk_widget_set_visible(overlay, !Standalone(module));
        gtk_widget_set_visible(terminal->Widget(), module == "terminal");
        gtk_widget_set_visible(mail->Widget(), module == "mail");
        terminal->SetEnabled(!Protected() && grants.count("terminal") && storage_available);
        terminal->Refresh(state);
        mail->SetEnabled(!Protected() && grants.count("mail"));
        if (module == "mail") {
            mail->Activate();
            UpdateNavigation();
            SaveGeometrySoon();
            return;
        }
        selected = selections[module];
        rendered_revision.clear();
        gtk_entry_set_text(GTK_ENTRY(search), queries[module].c_str());
        gtk_entry_set_placeholder_text(GTK_ENTRY(search),
                                       module == "chat" ? "搜索对话" : "搜索收件");
        gtk_label_set_text(GTK_LABEL(Find(side, "mailbox-list-title")), module == "inbox" ? "收件箱"
                                                                        : module == "chat"
                                                                            ? "对话"
                                                                            : "会话");
        gtk_widget_set_visible(Find(side, "mailbox-new-chat"), module == "chat");
        EnsureSelection();
        RestoreDraft();
        RenderIndex();
        RenderDetail();
        UpdateNavigation();
        Layout();
        SaveGeometrySoon();
        if (mark_read)
            MarkRead();
    }
    void EnsureSelection() {
        if (Selected() && Module(*Selected()) == module)
            return;
        selected.clear();
        if (creating[module])
            return;
        const auto rows = Filter(state, module, queries[module],
                                 filter_values.count(module) ? filter_values[module] : "all");
        if (!rows.empty())
            selected = rows.front().at("id");
        selections[module] = selected;
    }
    void SelectThread(const std::string& id) {
        if (busy)
            return;
        const auto old = selected;
        selected = id;
        if (!id.empty() && (!Selected() || Module(*Selected()) != module)) {
            selected = old;
            return;
        }
        Revoke();
        creating[module] = id.empty() && module == "chat";
        selections[module] = selected;
        rendered_revision.clear();
        if (const auto* thread = Selected())
            filter_values[module] =
                thread->contains("archivedAt") && !thread->at("archivedAt").is_null() ? "archived"
                                                                                      : "all";
        RestoreDraft();
        RenderIndex();
        RenderDetail();
        Dismiss();
        MarkRead();
    }
    void RestoreDraft() {
        restoring = true;
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(composer)),
                                 drafts[DraftKey()].c_str(), -1);
        restoring = false;
        ComposerState();
    }
    void RenderIndex() {
        if (!index)
            return;
        Clear(index);
        const auto filter = filter_values.count(module) ? filter_values[module] : "all";
        for (const auto& key : {"all", "unread", "attention", "archived"}) {
            auto* button = Find(filters, ("mailbox-filter-" + std::string(key)).c_str());
            auto* style = gtk_widget_get_style_context(button);
            if (filter == key)
                gtk_style_context_add_class(style, "selected");
            else
                gtk_style_context_remove_class(style, "selected");
            const auto& permitted = ModuleContract(module).at("filters");
            gtk_widget_set_sensitive(button, std::find(permitted.begin(), permitted.end(), key) !=
                                                 permitted.end());
        }
        const auto rows = Filter(state, module, queries[module], filter);
        if (rows.empty())
            Add(index,
                Pad(Paragraph(!queries[module].empty() ? "没有找到匹配的内容。"
                              : module == "chat"       ? "在这里开始新的对话。"
                              : module == "terminal"   ? "暂无终端会话。"
                                                     : "通知、任务产物和外部来信\n会汇集在这里。",
                              "mailbox-secondary"),
                    20));
        for (const auto& thread : rows) {
            const std::string id = thread.at("id");
            auto* button = Named(Button(
                                     "", [this, id] { SelectThread(id); }, "mailbox-list-row"),
                                 ("mailbox-thread-" + id).c_str());
            if (id == selected)
                Class(button, "selected");
            gtk_container_remove(GTK_CONTAINER(button), gtk_bin_get_child(GTK_BIN(button)));
            auto* lines = Column(3);
            auto* title = Row(4);
            Add(title, LineLabel(Title(thread), "mailbox-list-name", 19), true);
            if (thread.at("unread") == true)
                Add(title, Label("•", "mailbox-unread"));
            Add(lines, title);
            Add(lines, LineLabel(capsule::CharacterPrefix(capsule::OneLine(Preview(thread)), 160),
                                 "mailbox-list-preview", 19));
            Add(lines, LineLabel(thread.at("source").at("displayName").get<std::string>() + " · " +
                                     Time(thread.at("updatedAt")) + " · " + Status(thread),
                                 "mailbox-list-meta", 19));
            auto* row_content = Pad(lines, 0);
            gtk_widget_set_margin_top(row_content, 8);
            gtk_widget_set_margin_bottom(row_content, 7);
            gtk_widget_set_margin_start(row_content, 11);
            gtk_widget_set_margin_end(row_content, 15);
            gtk_container_add(GTK_CONTAINER(button), row_content);
            gtk_widget_set_size_request(button, -1, Metric("rowHeight") - 6);
            atk_object_set_name(gtk_widget_get_accessible(button), Title(thread).c_str());
            Add(index, button);
        }
        gtk_widget_show_all(index);
    }
    GtkWidget* Tool(const char* icon, const char* title, std::function<void()> fn) {
        auto* button = Class(IconButton(icon, title, std::move(fn)), "mailbox-tool");
        gtk_widget_set_size_request(button, 28, 28);
        return button;
    }
    void RenderDetail() {
        if (module == "terminal") { terminal->Refresh(state); return; }
        if (module == "mail") return;
        const auto* thread = Selected();
        const auto revision = module + ":" + (thread ? Revision(*thread) : "empty");
        if (revision == rendered_revision) {
            ComposerState();
            return;
        }
        rendered_revision = revision;
        Clear(toolbar);
        message_actions.clear();
        previews.clear();
        streaming = cancel_chat = retry_chat = nullptr;
        Clear(transcript);
        Add(toolbar, Tool("sidebar.left", "显示或隐藏列表", [this] { ToggleSidebar(); }));
        if (!thread) {
            gtk_label_set_text(GTK_LABEL(heading), module == "chat"       ? "新对话"
                                                   : module == "terminal" ? "终端"
                                                                          : "收件箱");
            gtk_label_set_text(GTK_LABEL(source), module == "chat" ? "选择连接器，开始一个独立会话"
                                                  : module == "terminal"
                                                      ? "独立会话，保留工作现场"
                                                      : "让完成的工作，有一个落点");
            auto* welcome = Column(18);
            Add(welcome, Label(module == "chat"       ? "今天想一起做什么？"
                               : module == "terminal" ? "暂无终端会话"
                                                      : "等待下一份收件",
                               "mailbox-welcome"));
            Add(welcome,
                Paragraph(
                    module == "chat" ? "继续思考、整理文字，或开始一项新任务。\n每个会话独立保留模"
                                       "型、上下文和草稿。"
                    : module == "terminal"
                        ? "终端运行组件尚未可用。"
                        : "从终端收取产物，接收 Buffer 生成的图片，\n或查看已连接来源推送的消息。",
                    "mailbox-secondary"));
            Add(transcript, Pad(welcome));
        } else {
            gtk_label_set_text(GTK_LABEL(heading), Title(*thread).c_str());
            gtk_widget_set_tooltip_text(heading, Title(*thread).c_str());
            std::string detail = thread->at("source").at("displayName");
            if (thread->at("source").contains("model") &&
                !thread->at("source").at("model").is_null() &&
                !runtime::IsBuiltInAIRoute(thread->at("source").value("providerRoute", runtime::Json())))
                detail += " · " + thread->at("source").at("model").get<std::string>();
            detail += " · " + Status(*thread);
            gtk_label_set_text(GTK_LABEL(source), detail.c_str());
            if (thread->contains("terminalSessionID") && thread->at("terminalSessionID").is_string()) {
                const std::string session = thread->at("terminalSessionID");
                Add(toolbar, Tool("terminal", "返回终端", [this, session] {
                    if (!grants.count("terminal") || !terminal->Select(session)) {
                        Notice("终端会话已不在本次运行中；收件仍保留在本地。"); return;
                    }
                    SelectModule("terminal");
                }));
            }
            Add(toolbar, Tool("pencil", "重命名", [this] { Rename(); }));
            const bool archived =
                thread->contains("archivedAt") && !thread->at("archivedAt").is_null();
            Add(toolbar, Tool("archivebox", archived ? "移回收件" : "归档", [this, archived] {
                    Mutate([archived](Store& store, const Json& row) {
                        store.Archive(row.at("id"), Revision(row), !archived);
                    });
                }));
            Add(toolbar, Tool("trash", "删除会话", [this] { DeleteThread(); }));
            for (const auto& message : thread->at("messages")) {
                auto* block = Column(Metric("messageSpacing"));
                auto* identity = Row(8);
                const bool local = message.at("kind") == "localNote";
                const std::string author =
                    local ? "本地备注"
                    : message.at("role") == "user"
                        ? "你"
                        : (message.contains("author") && !message.at("author").is_null()
                               ? message.at("author").get<std::string>()
                               : thread->at("source").at("displayName").get<std::string>());
                auto* name = LineLabel(author, "mailbox-author", 14);
                if (local)
                    Class(name, "mailbox-secondary");
                Add(identity, name, true);
                if (WrittenByAI(*thread, message))
                    Add(identity, Named(LineLabel(rimes::branding::kAIGenerated, "mailbox-time", 14), "mailbox-ai-label"));
                Add(identity, LineLabel(Time(message.at("createdAt")), "mailbox-time", 14));
                Add(block, identity);
                Add(block, message.at("format") == "plain" ? Prose(message.at("body"))
                                                           : Paragraph(message.at("body")));
                const bool image =
                    message.contains("imageFileName") && !message.at("imageFileName").is_null();
                if (image)
                    AddImage(block, *thread, message);
                if (message.at("role") == "inbound" && message.at("kind") == "content" &&
                    (!thread->contains("generation") || thread->at("generation").is_null() ||
                     thread->at("generation").at("phase") != "generating")) {
                    auto* actions = Row(Metric("actionSpacing"));
                    const std::string id = message.at("id");
                    const bool review =
                        thread->contains("review") && !thread->at("review").is_null();
                    const bool pending = review && thread->at("review").at("state") == "pending" &&
                                         thread->at("review").at("messageID") == id;
                    if (image)
                        Add(actions, MessageAction("square.and.arrow.down", "保存图片", id, "save",
                                                   [this, id] { SaveImage(id); }));
                    else {
                        Add(actions, MessageAction("doc.on.doc", "复制", id, "copy",
                                                   [this, message] { CopyMessage(message); }));
                        Add(actions, MessageAction(
                                         "text.badge.plus", "加入 Buffer", id, "buffer",
                                         [this, id] { JoinBuffer(id); }, !review || pending));
                        AddPhone(actions, *thread, message);
                    }
                    Add(actions,
                        MessageAction("archivebox", "存入 Capsule", id, "capsule", [this, id] {
                            auto duplicate = std::make_shared<bool>(false);
                            Mutate(
                                [id, duplicate](Store& store, const Json& row) {
                                    capsule::ContentStore destination(
                                        capsule::ContentStore::DefaultRoot());
                                    *duplicate = SaveToCapsule(store, row.at("id"), Revision(row),
                                                               id, destination);
                                },
                                [this, duplicate] {
                                    Notice(*duplicate ? "Capsule 中已有这份内容"
                                                      : "已存入 Capsule");
                                });
                        }));
                    if (pending)
                        Add(actions, MessageAction("xmark", "忽略", id, "reject", [this, id] {
                                Mutate(
                                    [id](Store& store, const Json& row) {
                                        store.ResolveReview(row.at("id"), Revision(row), id, false);
                                    },
                                    [this] { Notice("已忽略这条外部消息"); });
                            }));
                    Add(actions, gtk_label_new(""), true);
                    Add(block, actions);
                }
                auto* padded =
                    message.at("role") == "user" ? Surface(Pad(block), "mailbox-note") : Pad(block);
                Add(transcript, padded);
            }
        }
        if (thread && module == "chat" && thread->contains("generation") &&
            thread->at("generation").is_object()) {
            const auto& generation = thread->at("generation");
            if (generation.at("phase") == "generating") {
                auto* block = Column(Metric("messageSpacing"));
                auto* identity = Row(8);
                Add(identity,
                    LineLabel(thread->at("source").at("displayName"), "mailbox-author", 14), true);
                Add(identity, Named(LineLabel(rimes::branding::kAIGenerated, "mailbox-time", 14), "mailbox-ai-label"));
                Add(identity, LineLabel("生成中", "mailbox-time", 14));
                Add(block, identity);
                streaming = Named(Paragraph("正在生成…"), "mailbox-chat-preview");
                Add(block, streaming);
                Add(transcript, Pad(block));
                cancel_chat = Named(Button("停止生成", [this] { chat_jobs.Cancel(selected); }),
                                    "mailbox-chat-cancel");
                Add(toolbar, cancel_chat);
            } else if (generation.at("phase") == "failed") {
                auto* failure = Column(8);
                Add(failure, Paragraph(generation.value("failureMessage", "生成未完成，请重试"),
                                       "mailbox-secondary"));
                retry_chat =
                    Named(Button("重试", [this] { SubmitChat(true); }), "mailbox-chat-retry");
                gtk_widget_set_halign(retry_chat, GTK_ALIGN_START);
                Add(failure, retry_chat);
                Add(transcript, Pad(failure));
            }
        }
        gtk_widget_show_all(toolbar);
        gtk_widget_show_all(transcript);
        UpdateChatPreview();
        ComposerState();
        NextPreview();
    }
    void ComposerState() {
        if (!send)
            return;
        for (const auto& [button, enabled] : message_actions)
            gtk_widget_set_sensitive(button, enabled && (fixture || (Allowed() && !busy)));
        const auto* thread = Selected();
        const bool note = thread && thread->at("source").at("replyCapability") == "localNotesOnly";
        gtk_label_set_text(GTK_LABEL(placeholder), note ? "写下本地备注…" : "输入消息…");
        gtk_widget_set_visible(placeholder, Text(composer).empty());
        gtk_button_set_label(GTK_BUTTON(send), note ? "添加备注" : "发送");
        const bool new_chat = module == "chat" && !thread;
        const bool running = thread && thread->contains("generation") &&
                             thread->at("generation").is_object() &&
                             thread->at("generation").at("phase") == "generating";
        const bool active = !selected.empty() && chat_jobs.State(selected).has_value();
        const bool submitting = chat_submitting.count(DraftKey());
        gtk_widget_set_visible(model_picker, new_chat);
        gtk_widget_set_sensitive(model_picker, !submitting && (fixture || Allowed()));
        gtk_label_set_text(GTK_LABEL(hint), note       ? "本地备注 · 不会发送给来源"
                                            : new_chat ? ""
                                            : running ? "正在生成 · 可先写下下一条消息"
                                                      : "Enter 发送 · Shift Enter 换行");
        if (cancel_chat)
            gtk_widget_set_sensitive(cancel_chat,
                                     Allowed() && chat_jobs.State(selected).has_value());
        if (retry_chat)
            gtk_widget_set_sensitive(retry_chat, Allowed() && !submitting && !busy && !active);
        gtk_widget_set_sensitive(composer,
                                 !Protected() && grants.count(module) && !Standalone(module));
        gtk_widget_set_sensitive(
            send, Allowed() && !busy && !submitting && !running && !active &&
                      (note || (module == "chat" && (thread || !chat_model.empty()))) &&
                      !capsule::TrimText(Text(composer)).empty());
        atk_object_set_name(gtk_widget_get_accessible(composer), note ? "本地备注" : "消息输入框");
    }
    // 发送到手机, while a phone is paired. Not to the phone that the text came from.
    void AddPhone(GtkWidget* actions, const Json& thread, const Json& message) {
        if (!phones) return;
        const auto from = FromDevice(thread.at("source")) ? thread["source"]["identifier"].get<std::string>().substr(std::strlen("device:")) : "";
        if (phones->Phones(from).empty()) return;
        // A conversation has none, and a text need not have one.
        std::string subject = thread.contains("title") && thread["title"].is_string() ? thread["title"].get<std::string>() : "";
        if (WrittenByAI(thread, message)) subject = std::string(branding::kAIGenerated) + (subject.empty() ? "" : " · " + subject);
        const auto holder = std::make_shared<GtkWidget*>(nullptr);
        const account::PhoneSending::Text text{message.at("body"), subject};
        *holder = MessageAction("iphone", phones->Title().c_str(), message.at("id"), "phone", [this, holder, from, text] {
            phones->SendFrom(*holder, from, [this, text](const auto& give) { give(Allowed() ? std::optional(text) : std::nullopt); },
                             [this](const std::string& said, bool) { Notice(said); });
        }, phones->IsAllowed());
        gtk_widget_set_tooltip_text(*holder, phones->Help(from).c_str());
        Add(actions, *holder);
    }
    GtkWidget* MessageAction(const char* icon, const char* title, const std::string& id,
                             const char* action, std::function<void()> run, bool enabled = true) {
        auto* button = Named(Button("", std::move(run), "mailbox-action"),
                             ("mailbox-message-" + id + "-" + action).c_str());
        gtk_container_remove(GTK_CONTAINER(button), gtk_bin_get_child(GTK_BIN(button)));
        auto* face = Row(Metric("actionIconGap"));
        Add(face, Icon(icon, Metric("actionIconSize")));
        Add(face, Label(title));
        gtk_container_add(GTK_CONTAINER(button), face);
        gtk_widget_set_size_request(button, -1, Metric("actionHeight"));
        atk_object_set_name(gtk_widget_get_accessible(button), title);
        message_actions.emplace_back(button, enabled);
        return button;
    }
    void CopyMessage(const Json& message) {
        if (!Allowed() || busy || !Selected() || !clipboard)
            return;
        const auto row = *Selected();
        const auto grant = grants.at(module), plugin = Plugin(module);
        const auto authorization = access;
        const auto life = alive;
        std::uint64_t epoch;
        {
            std::lock_guard<std::mutex> lock(access->mutex);
            epoch = access->epoch;
        }
        busy = true;
        ComposerState();
        const auto finish = [this, life, authorization, epoch](bool copied) {
            Post([this, life, authorization, epoch, copied] {
                if (!life->load())
                    return;
                Idle();
                bool current;
                {
                    std::lock_guard<std::mutex> lock(authorization->mutex);
                    current = authorization->epoch == epoch;
                }
                if (current)
                    Notice(copied ? "已复制，可在目标应用中粘贴"
                                  : "复制未完成，请检查桌面剪贴板或重试");
                ComposerState();
            });
        };
        capsule::ClipboardArchive archive{{{"text/plain;charset=utf-8", message.at("body")},
                                           {"UTF8_STRING", message.at("body")}}};
        const bool queued = clipboard->Restore(
            std::move(archive), false, finish,
            [this, authorization, epoch, row, message, grant, plugin](const auto& write) {
                Patiently([&] {
                    packages.WithEnabledGrant(
                        plugin, grant,
                        [&] {
                            Store source_store(root, {}, [authorization, epoch](const auto& publish) {
                                std::lock_guard<std::mutex> lock(authorization->mutex);
                                if (authorization->alive && !authorization->protected_session &&
                                    authorization->epoch == epoch)
                                    publish();
                            });
                            // Only this message counts, and its text is compared.
                            source_store.WithMessage(
                                row.at("id"), Revision(source_store.Get(row.at("id"))),
                                message.at("id"),
                                [&](const Json&, const Json& current, const Commit& gate) {
                                    if (current.at("body") == message.at("body"))
                                        gate(write);
                                });
                        },
                        false);
                });
            });
        if (!queued)
            finish(false);
    }
    void SaveImage(const std::string& id) {
        if (!Allowed() || busy || !Selected() || dialog)
            return;
        const auto row = *Selected();
        dialog = gtk_file_chooser_dialog_new(
            "保存图片", GTK_WINDOW(window), GTK_FILE_CHOOSER_ACTION_SAVE, "取消",
            GTK_RESPONSE_CANCEL, "保存", GTK_RESPONSE_ACCEPT, nullptr);
        gtk_window_set_modal(GTK_WINDOW(dialog), true);
        gtk_file_chooser_set_local_only(GTK_FILE_CHOOSER(dialog), true);
        gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dialog), true);
        gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dialog), "mailbox-image.png");
        auto* png = gtk_file_filter_new();
        gtk_file_filter_set_name(png, "PNG 图片");
        gtk_file_filter_add_pattern(png, "*.png");
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), png);
        auto callback = new std::function<void(int)>([this, id, row](int response) {
            if (response == GTK_RESPONSE_ACCEPT) {
                auto* raw = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
                const std::filesystem::path path = raw ? raw : "";
                g_free(raw);
                Confirmed(row,
                    [id, path](Store& store, const Json& selected_row) {
                        ExportImage(store, selected_row.at("id"), Revision(selected_row), id, path,
                                    true);
                    },
                    [this] { Notice("图片已保存"); });
            }
            if (dialog)
                gtk_widget_destroy(dialog);
        });
        g_signal_connect_data(
            dialog, "response", G_CALLBACK(+[](GtkDialog*, gint response, gpointer raw) {
                auto fn = *static_cast<std::function<void(int)>*>(raw);
                fn(response);
            }),
            callback,
            +[](gpointer raw, GClosure*) { delete static_cast<std::function<void(int)>*>(raw); },
            GConnectFlags(0));
        g_signal_connect(dialog, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer raw) {
                             static_cast<Impl*>(raw)->dialog = nullptr;
                         }),
                         this);
        gtk_widget_show_all(dialog);
    }
    void DeleteThread() {
        if (!Allowed() || busy || !Selected() || dialog)
            return;
        const auto row = *Selected();
        dialog = gtk_message_dialog_new(GTK_WINDOW(window), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
                                        GTK_BUTTONS_NONE, "%s", "删除这个会话？");
        gtk_message_dialog_format_secondary_text(
            GTK_MESSAGE_DIALOG(dialog), "%s",
            "会话及其原始附件将被删除，已存入 Capsule 的副本会保留。");
        gtk_dialog_add_buttons(GTK_DIALOG(dialog), "取消", GTK_RESPONSE_CANCEL, "删除",
                               GTK_RESPONSE_ACCEPT, nullptr);
        auto callback = new std::function<void(int)>([this, row](int response) {
            if (response == GTK_RESPONSE_ACCEPT)
                Confirmed(row, [](Store& store, const Json& current) {
                    store.Remove(current.at("id"), Revision(current));
                });
            if (dialog)
                gtk_widget_destroy(dialog);
        });
        g_signal_connect_data(
            dialog, "response", G_CALLBACK(+[](GtkDialog*, gint response, gpointer raw) {
                auto fn = *static_cast<std::function<void(int)>*>(raw);
                fn(response);
            }),
            callback,
            +[](gpointer raw, GClosure*) { delete static_cast<std::function<void(int)>*>(raw); },
            GConnectFlags(0));
        g_signal_connect(dialog, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer raw) {
                             static_cast<Impl*>(raw)->dialog = nullptr;
                         }),
                         this);
        gtk_widget_show_all(dialog);
    }
    void NextPreview() {
        if (preview_running || previews.empty())
            return;
        auto next = std::move(previews.front());
        previews.pop_front();
        next();
    }
    void AddImage(GtkWidget* block, const Json& row, const Json& message) {
        auto* holder =
            Named(Column(0), ("mailbox-image-" + message.at("id").get<std::string>()).c_str());
        Add(holder, Label("正在载入图片…", "mailbox-hint"));
        Add(block, holder);
        const auto view = std::shared_ptr<GtkWidget>(
            GTK_WIDGET(g_object_ref(holder)), [](GtkWidget* widget) { g_object_unref(widget); });
        const auto revision = rendered_revision;
        const auto life = alive;
        previews.push_back([this, row, message, view, revision, life] {
            preview_running = true;
            if (!preview_jobs.Run(std::make_shared<std::atomic<bool>>(false), [this, row, message,
                                                                               view, revision,
                                                                               life] {
                    std::shared_ptr<GdkPixbuf> pixbuf;
                    try {
                        Store store(root);
                        store.WithMessage(
                            row.at("id"), Revision(Stored(store, row)), message.at("id"),
                            [&](const Json&, const Json& content, const Commit& gate) {
                                const auto bytes = store.Image(content.at("imageFileName"));
                                if (!bytes || bytes->size() < 24)
                                    throw std::runtime_error("missing image");
                                auto dimension = [&](int start) {
                                    std::uint32_t value = 0;
                                    for (int i = start; i < start + 4; ++i)
                                        value =
                                            (value << 8) | static_cast<unsigned char>((*bytes)[i]);
                                    return value;
                                };
                                const auto width = dimension(16), height = dimension(20);
                                if (!width || !height || width > 32768 || height > 32768 ||
                                    std::uint64_t(width) * height > 64000000)
                                    throw std::runtime_error("image dimensions");
                                auto* loader = gdk_pixbuf_loader_new_with_type("png", nullptr);
                                const double scale = std::min({1.0, 600.0 / width, 300.0 / height});
                                gdk_pixbuf_loader_set_size(loader, std::max(1, int(width * scale)),
                                                           std::max(1, int(height * scale)));
                                const bool written = gdk_pixbuf_loader_write(
                                    loader, reinterpret_cast<const guchar*>(bytes->data()),
                                    bytes->size(), nullptr);
                                const bool valid =
                                    gdk_pixbuf_loader_close(loader, nullptr) && written;
                                if (valid)
                                    if (auto* value = gdk_pixbuf_loader_get_pixbuf(loader))
                                        pixbuf = std::shared_ptr<GdkPixbuf>(
                                            GDK_PIXBUF(g_object_ref(value)),
                                            [](auto* p) { g_object_unref(p); });
                                g_object_unref(loader);
                                gate([] {});
                            });
                    } catch (const std::exception&) {
                    }
                    Post([this, life, view, revision, pixbuf] {
                        if (!life->load())
                            return;
                        preview_running = false;
                        if (rendered_revision == revision) {
                            Clear(view.get());
                            if (pixbuf) {
                                auto* image =
                                    Named(gtk_drawing_area_new(), "mailbox-image-preview");
                                const int maximum = Metric(module == "inbox" ? "inboxImageHeight"
                                                                             : "chatImageHeight");
                                gtk_widget_set_size_request(image, 1, maximum);
                                auto* saved = new std::shared_ptr<GdkPixbuf>(pixbuf);
                                g_object_set_data_full(
                                    G_OBJECT(image), "mailbox-image", saved, +[](gpointer raw) {
                                        delete static_cast<std::shared_ptr<GdkPixbuf>*>(raw);
                                    });
                                g_signal_connect(
                                    image, "draw",
                                    G_CALLBACK(+[](GtkWidget* widget, cairo_t* cr,
                                                   gpointer raw) -> gboolean {
                                        const auto& value =
                                            *static_cast<std::shared_ptr<GdkPixbuf>*>(raw);
                                        const double scale = std::min(
                                            {double(gtk_widget_get_allocated_width(widget)) /
                                                 gdk_pixbuf_get_width(value.get()),
                                             double(gtk_widget_get_allocated_height(widget)) /
                                                 gdk_pixbuf_get_height(value.get())});
                                        cairo_translate(
                                            cr,
                                            (gtk_widget_get_allocated_width(widget) -
                                             gdk_pixbuf_get_width(value.get()) * scale) /
                                                2,
                                            (gtk_widget_get_allocated_height(widget) -
                                             gdk_pixbuf_get_height(value.get()) * scale) /
                                                2);
                                        cairo_scale(cr, scale, scale);
                                        gdk_cairo_set_source_pixbuf(cr, value.get(), 0, 0);
                                        cairo_pattern_set_extend(cairo_get_source(cr),
                                                                 CAIRO_EXTEND_PAD);
                                        cairo_rectangle(cr, 0, 0, gdk_pixbuf_get_width(value.get()),
                                                        gdk_pixbuf_get_height(value.get()));
                                        cairo_clip(cr);
                                        cairo_paint(cr);
                                        return FALSE;
                                    }),
                                    saved);
                                Add(view.get(), image);
                            } else
                                Add(view.get(),
                                    Label("图片不可用或超过预览尺寸上限", "mailbox-hint"));
                            gtk_widget_show_all(view.get());
                        }
                        NextPreview();
                    });
                })) {
                preview_running = false;
                NextPreview();
            }
        });
    }
    void JoinBuffer(const std::string& id) {
        if (!Allowed() || busy || !Selected())
            return;
        const auto row = *Selected();
        const auto life = alive;
        const auto authorization = access;
        std::uint64_t epoch;
        {
            std::lock_guard<std::mutex> lock(access->mutex);
            epoch = access->epoch;
        }
        busy = true;
        ComposerState();
        if (!jobs.Run(std::make_shared<std::atomic<bool>>(false),
                      [this, row, id, life, authorization, epoch] {
                          const auto current = [&] {
                              std::lock_guard<std::mutex> lock(authorization->mutex);
                              return authorization->alive && !authorization->protected_session &&
                                     authorization->epoch == epoch;
                          };
                          std::string status;
                          try {
                              status = ReceiveInBuffer(row, id, current);
                          } catch (const std::exception& error) {
                              status = error.what();
                          }
                          Post([this, life, authorization, epoch, status] {
                              if (!life->load())
                                  return;
                              Idle();
                              bool current;
                              {
                                  std::lock_guard<std::mutex> lock(authorization->mutex);
                                  current = authorization->epoch == epoch;
                              }
                              if (current)
                                  Notice(status);
                              Refresh();
                              ComposerState();
                          });
                      })) {
            Idle();
            ComposerState();
            Notice("后台正忙，请稍后重试");
        }
    }
    void Idle() {
        busy = false;
        if (auto next = std::exchange(after_busy, {}))
            Post([life = alive, next] {
                if (life->load())
                    next();
            });
    }
    // What a dialog about this row was answered with. Marking the row as read,
    // which happens whenever the window becomes active again, does not undo the
    // answer, and a write that is still running only delays it.
    void Confirmed(const Json& row, std::function<void(Store&, const Json&)> action,
                   std::function<void()> completed = {}) {
        if (!Allowed() || !Selected() ||
            ConversationRevision(*Selected()) != ConversationRevision(row)) {
            Notice("内容已变化，没有完成操作，请再试一次");
        } else if (busy) {
            after_busy = [this, row, action, completed] { Confirmed(row, action, completed); };
        } else {
            Mutate(action, completed);
        }
    }
    void Mutate(std::function<void(Store&, const Json&)> action,
                std::function<void()> completed = {}, std::function<void()> committed = {},
                bool quiet = false) {
        if (!Allowed() || busy || !Selected())
            return;
        const auto row = *Selected();
        const auto grant = grants.at(module), plugin = Plugin(module);
        const auto life = alive;
        const auto authorization = access;
        std::uint64_t epoch;
        {
            std::lock_guard<std::mutex> lock(access->mutex);
            epoch = access->epoch;
        }
        busy = true;
        ComposerState();
        auto token = std::make_shared<std::atomic<bool>>(false);
        if (!jobs.Run(token, [this, life, authorization, epoch, row, grant, plugin, action,
                              completed, committed, quiet] {
                bool ok = false;
                try {
                    Patiently([&] {
                        packages.WithEnabledGrant(
                            plugin, grant,
                            [&] {
                                Store store(root, {},
                                            [authorization, epoch](const std::function<void()>& write) {
                                                std::lock_guard<std::mutex> lock(authorization->mutex);
                                                if (authorization->alive &&
                                                    !authorization->protected_session &&
                                                    authorization->epoch == epoch)
                                                    write();
                                            });
                                action(store, Stored(store, row));
                                ok = true;
                            },
                            false);
                    });
                } catch (const std::exception&) {
                }
                Post([this, life, authorization, epoch, ok, completed, committed, quiet] {
                    if (!life->load())
                        return;
                    Idle();
                    if (ok && committed)
                        committed();
                    bool current;
                    {
                        std::lock_guard<std::mutex> lock(authorization->mutex);
                        current = authorization->epoch == epoch;
                    }
                    if (current) {
                        if (!quiet)
                            Notice(ok ? "已保存"
                                      : "操作未完成，数据或授权可能已变化；原内容已保留。");
                        if (ok && completed)
                            completed();
                    }
                    Refresh();
                    ComposerState();
                });
            })) {
            Idle();
            Notice("后台繁忙，请稍后重试");
            ComposerState();
        }
    }
    void LoadChatModels(const Json& configuration) {
        auto options = Json::array();
        for (const auto* kind : {"codexCLI", "claudeCodeCLI"}) {
            const auto plugin =
                std::string(kind) == "codexCLI" ? "builtin.codex-cli" : "builtin.claude-code-cli";
            const auto model = runtime::FieldDefaults(runtime::PluginFields(plugin)).at("model");
            const std::string name = std::string(kind) == "codexCLI" ? "Codex CLI" : "Claude Code";
            options.push_back(
                {{"id", kind},
                 {"title", name + " · 默认模型"},
                 {"source",
                  {{"kind", kind},
                   {"displayName", std::string(kind) == "codexCLI" ? "ChatGPT" : "Claude"},
                   {"model", model},
                   {"replyCapability", "aiContinuation"}}}});
        }
        for (const auto& provider : configuration.at("providers")) {
            if (provider.at("model") == "")
                continue;
            const auto reference = runtime::ProviderRoute(provider);
            const std::string model = provider.at("model"), name = provider.at("name");
            options.push_back(
                {{"id", reference.dump()},
                 {"title", runtime::IsBuiltInAI(provider) ? name : name + " · " + model},
                 {"preferred", provider.at("id") == configuration.at("activeProvider")},
                 {"source",
                  {{"kind", "openAICompatible"},
                   {"displayName", name},
                   {"model", model},
                   {"providerRoute", reference},
                   {"replyCapability", "aiContinuation"}}}});
        }
        if (options == chat_models)
            return;
        chat_models = std::move(options);
        restoring = true;
        gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(model_picker));
        std::string preferred = chat_models[0].at("id");
        bool retained = false;
        for (const auto& option : chat_models) {
            const std::string id = option.at("id"), title = option.at("title");
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(model_picker), id.c_str(), title.c_str());
            retained = retained || id == chat_model;
            if (option.value("preferred", false))
                preferred = id;
        }
        if (!retained)
            chat_model = preferred;
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(model_picker), chat_model.c_str());
        restoring = false;
    }
    void UpdateChatPreview() {
        if (!streaming || Protected())
            return;
        if (fixture && fixture_previews.contains(selected)) {
            gtk_label_set_text(GTK_LABEL(streaming),
                               fixture_previews.at(selected).get<std::string>().c_str());
            return;
        }
        const auto event = chat_jobs.State(selected);
        gtk_label_set_text(GTK_LABEL(streaming),
                           event && !event->preview.empty() ? event->preview.c_str() : "正在生成…");
    }
    void SubmitChat(bool retry = false) {
        if (!Allowed() || busy || module != "chat" || chat_submitting.count(DraftKey()))
            return;
        ChatRequest request;
        request.body = Text(composer);
        request.retry = retry;
        if (const auto* thread = Selected()) {
            if (thread->at("source").at("replyCapability") != "aiContinuation")
                return;
            if (thread->contains("generation") && thread->at("generation").is_object() &&
                thread->at("generation").at("phase") == "generating")
                return;
            request.thread = selected;
            request.expected = ConversationRevision(*thread);
        } else {
            for (const auto& option : chat_models)
                if (option.at("id") == chat_model)
                    request.source = option.at("source");
            if (request.source.is_null())
                return;
        }
        if (!retry && capsule::TrimText(request.body).empty())
            return;
        const auto key = DraftKey(), body = request.body;
        const auto revision = draft_revisions[key];
        const auto life = alive;
        const auto authorization = access;
        const auto grant = grants.at("chat");
        chat_submitting.insert(key);
        Notice("");
        ComposerState();
        auto consumed = std::make_shared<bool>(false);
        const bool accepted = chat_jobs.Start(
            request,
            [this, authorization, grant](const auto& write) {
                try {
                    packages.WithEnabledGrant(
                        Plugin("chat"), grant,
                        [&] {
                            std::lock_guard lock(authorization->mutex);
                            if (authorization->alive && !authorization->protected_session)
                                write();
                        },
                        false);
                } catch (...) {
                }
            },
            [this, life, consumed, key, body, revision, retry](ChatEvent event) {
                Post([this, life, consumed, key, body, revision, retry, event] {
                    if (!life->load())
                        return;
                    if (event.admitted && !*consumed) {
                        *consumed = true;
                        chat_submitting.erase(key);
                        if (!retry && drafts[key] == body && draft_revisions[key] == revision) {
                            drafts.erase(key);
                            if (DraftKey() == key)
                                RestoreDraft();
                        }
                        if (key == "chat:" && DraftKey() == key && !Protected()) {
                            // Carry text entered during admission to the created conversation.
                            drafts["chat:" + event.thread] = drafts[key];
                            drafts.erase(key);
                            pending_chat_selection = event.thread;
                        }
                        Refresh();
                    }
                    if (event.finished) {
                        chat_submitting.erase(key);
                        if (!event.message.empty() && !Protected() &&
                            (selected == event.thread || DraftKey() == key))
                            Notice(event.message);
                        Refresh();
                    } else if (selected == event.thread)
                        UpdateChatPreview();
                    ComposerState();
                });
            });
        if (!accepted) {
            chat_submitting.erase(key);
            Notice("对话任务繁忙，请稍后重试");
            ComposerState();
        }
    }
    void Submit() {
        if (module == "chat" &&
            (!Selected() || Selected()->at("source").at("replyCapability") == "aiContinuation")) {
            SubmitChat();
            return;
        }
        if (!Selected() || Selected()->at("source").at("replyCapability") != "localNotesOnly")
            return;
        const auto body = Text(composer);
        if (capsule::TrimText(body).empty())
            return;
        const auto key = DraftKey();
        const auto draft_revision = draft_revisions[key];
        Mutate([body](Store& store,
                      const Json& row) { store.AddNote(row.at("id"), Revision(row), body); },
               {},
               [this, key, body, draft_revision] {
                   // Consume only the published draft, including after navigation.
                   // Text typed while saving belongs to a newer draft.
                   const auto saved = drafts.find(key);
                   if (saved != drafts.end() && saved->second == body &&
                       draft_revisions[key] == draft_revision) {
                       drafts.erase(saved);
                       if (DraftKey() == key && Text(composer) == body)
                           RestoreDraft();
                   }
               });
    }
    void Rename() {
        if (!Allowed() || busy || !Selected())
            return;
        const auto row = *Selected();
        dialog =
            gtk_dialog_new_with_buttons("重命名", GTK_WINDOW(window), GTK_DIALOG_MODAL, "取消",
                                        GTK_RESPONSE_CANCEL, "保存", GTK_RESPONSE_ACCEPT, nullptr);
        auto* input = gtk_entry_new();
        gtk_entry_set_text(GTK_ENTRY(input), Title(row).c_str());
        gtk_entry_set_max_length(GTK_ENTRY(input), 256);
        gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))),
                          Pad(input));
        auto callback = new std::function<void(int)>([this, input, row](int response) {
            if (response == GTK_RESPONSE_ACCEPT) {
                const std::string title = gtk_entry_get_text(GTK_ENTRY(input));
                Confirmed(row, [title](Store& store, const Json& selected_row) {
                    store.Rename(selected_row.at("id"), Revision(selected_row), title);
                });
            }
            if (dialog)
                gtk_widget_destroy(dialog);
        });
        g_signal_connect_data(
            dialog, "response", G_CALLBACK(+[](GtkDialog*, gint response, gpointer raw) {
                auto fn = *static_cast<std::function<void(int)>*>(raw);
                fn(response);
            }),
            callback,
            +[](gpointer raw, GClosure*) { delete static_cast<std::function<void(int)>*>(raw); },
            GConnectFlags(0));
        g_signal_connect(dialog, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer raw) {
                             static_cast<Impl*>(raw)->dialog = nullptr;
                         }),
                         this);
        gtk_widget_show_all(dialog);
    }

    void MarkRead() {
        if (!Allowed() || busy || !Selected() || Selected()->at("unread") != true ||
            !gtk_window_is_active(GTK_WINDOW(window)) || !gtk_widget_get_visible(window))
            return;
        Mutate([](Store& store, const Json& row) { store.MarkRead(row.at("id"), Revision(row)); },
               {}, {}, true);
    }
    void Layout() {
        // 对话 and 收件 have no size of their own while 邮箱 or 终端 is shown.
        if (const auto width = gtk_widget_get_allocated_width(content); width > 1)
            narrow = width < Metric("sidebarBreakpoint");
        const bool show = sidebar_preferences[module].value_or(!narrow);
        const bool over = show && narrow;
        if (overlay_sidebar != over) {
            g_object_ref(side);
            gtk_container_remove(GTK_CONTAINER(gtk_widget_get_parent(side)), side);
            if (over)
                gtk_overlay_add_overlay(GTK_OVERLAY(overlay), side);
            else {
                Add(layout, side);
                gtk_box_reorder_child(GTK_BOX(layout), side, 0);
            }
            g_object_unref(side);
        }
        overlay_sidebar = over;
        sidebar_visible = show;
        gtk_widget_set_halign(side, over ? GTK_ALIGN_START : GTK_ALIGN_FILL);
        gtk_widget_set_valign(side, GTK_ALIGN_FILL);
        gtk_widget_set_size_request(
            side, module == "inbox" ? Metric("inboxListWidth") : Metric("chatListWidth"), -1);
        gtk_widget_set_visible(side, show);
        gtk_widget_set_visible(scrim, over);
        if (over)
            gtk_overlay_reorder_overlay(GTK_OVERLAY(overlay), side, -1);
    }
    void ToggleSidebar() {
        sidebar_preferences[module] =
            sidebar_visible ? (overlay_sidebar ? std::optional<bool>{} : std::optional<bool>{false})
                            : std::optional<bool>{true};
        Layout();
    }
    void Dismiss() {
        if (overlay_sidebar) {
            sidebar_preferences[module].reset();
            Layout();
        }
    }
    void Watch(const std::filesystem::path& path) {
        try {
            runtime::PrivateDirectory verify(path);
        } catch (...) {
            return;
        }
        auto* file = g_file_new_for_path(path.c_str());
        GError* error = nullptr;
        auto* monitor = g_file_monitor_directory(file, G_FILE_MONITOR_WATCH_MOVES, nullptr, &error);
        g_object_unref(file);
        g_clear_error(&error);
        if (!monitor)
            return;
        g_signal_connect(monitor, "changed",
                         G_CALLBACK((+[](GFileMonitor*, GFile* file, GFile* other,
                                         GFileMonitorEvent, gpointer p) {
                             for (auto* changed : {file, other}) {
                                 if (!changed)
                                     continue;
                                 auto* name = g_file_get_basename(changed);
                                 const std::string value = name ? name : "";
                                 g_free(name);
                                 if (value.size() > 5 &&
                                     value.substr(value.size() - 5) == ".json" &&
                                     value != "window.json") {
                                     static_cast<Impl*>(p)->Refresh();
                                     break;
                                 }
                             }
                         })),
                         this);
        monitors.push_back(monitor);
    }
    void Refresh() {
        if (fixture)
            return;
        if (refresh_running) {
            refresh_again = true;
            return;
        }
        if (refresh_timer) {
            g_source_remove(refresh_timer);
            refresh_timer = 0;
        }
        refresh_running = true;
        const auto token = load_token, life = alive;
        if (!jobs.Run(token, [this, life, token] {
                auto loaded = std::make_shared<Snapshot>();
                std::map<std::string, std::string> enabled;
                std::string next_theme = "night";
                Json prefs = Json::object(), configuration;
                bool ok = false, prefs_ok = true, storage_busy = false;
                try {
                    *loaded = Store(root).Read();
                    ok = true;
                } catch (const runtime::StorageBusy&) {
                    storage_busy = true;
                } catch (...) {
                }
                try {
                    for (const auto& name : {"terminal", "chat", "inbox", "mail"}) {
                        const auto entry = packages.Inspect(Plugin(name));
                        if (entry.available && entry.enabled)
                            enabled[name] = entry.grant;
                    }
                } catch (...) {
                }
                try {
                    configuration =
                        runtime::ConfigurationStore(runtime::UserRoot() / "configuration").Load();
                    next_theme = configuration.at("theme");
                } catch (...) {
                }
                try {
                    const auto raw = runtime::PrivateDirectory(root).Read("window.json", 4096);
                    if (raw) {
                        prefs = Json::parse(*raw);
                        if (!prefs.is_object() || prefs.at("version") != 1 ||
                            !prefs.at("width").is_number_integer() ||
                            !prefs.at("height").is_number_integer() ||
                            !IsModule(prefs.at("module")))
                            throw std::runtime_error("window prefs");
                    }
                } catch (...) {
                    prefs_ok = false;
                    prefs = Json::object();
                }
                Post([this, life, token, loaded, enabled, next_theme, prefs, configuration,
                      prefs_ok, ok, storage_busy] {
                    if (!life->load() || token->load())
                        return;
                    refresh_running = false;
                    prefs_available = prefs_ok;
                    const bool first = !ready;
                    ready = ready || !storage_busy;
                    if (!storage_busy)
                        storage_available = ok;
                    if (ok)
                        state = *loaded;
                    const bool changed = grants != enabled;
                    if (grants.count("chat") &&
                        (!enabled.count("chat") || grants.at("chat") != enabled.at("chat")))
                        chat_jobs.CancelAll();
                    grants = enabled;
                    terminal->SetEnabled(!Protected() && grants.count("terminal") && storage_available);
                    terminal->Refresh(state);
                    mail->SetEnabled(!Protected() && grants.count("mail"));
                    if (!configuration.is_null())
                        LoadChatModels(configuration);
                    if (!pending_chat_selection.empty()) {
                        for (const auto& row : state.document.at("threads"))
                            if (row.at("id") == pending_chat_selection) {
                                if (module == "chat" && selected.empty()) {
                                    selected = pending_chat_selection;
                                    selections["chat"] = selected;
                                    creating["chat"] = false;
                                    RestoreDraft();
                                }
                                pending_chat_selection.clear();
                                break;
                            }
                    }
                    if (toast && !toast->Target().empty()) {
                        bool present = false;
                        for (const auto& row : state.document.at("threads"))
                            if (row.at("id") == toast->Target() && grants.count(Module(row)))
                                present = true;
                        if (!present)
                            toast->Hide();
                    }
                    if (theme != next_theme) {
                        theme = next_theme;
                        ApplyTheme(theme, root_view);
                    }
                    if (first && !prefs.empty()) {
                        width =
                            std::clamp(prefs.at("width").get<int>(), Metric("minimumWidth"), 4096);
                        height = std::clamp(prefs.at("height").get<int>(), Metric("minimumHeight"),
                                            4096);
                        module = prefs.at("module");
                        gtk_window_resize(GTK_WINDOW(window), width, height);
                    }
                    if (changed || first)
                        RenderNavigation();
                    if (grants.empty()) {
                        gtk_widget_hide(terminal->Widget()); gtk_widget_hide(mail->Widget()); gtk_widget_show(overlay);
                        selected.clear();
                        Clear(index);
                        streaming = cancel_chat = retry_chat = nullptr;
                        Clear(transcript);
                        restoring = true;
                        gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(composer)),
                                                 "", 0);
                        restoring = false;
                        gtk_label_set_text(GTK_LABEL(heading), "Mailbox 插件已停用");
                        gtk_label_set_text(GTK_LABEL(source), "打开左下角的插件管理，启用工作区。");
                        Clear(toolbar);
                        Revoke();
                    } else {
                        if (!grants.count(module))
                            module = grants.begin()->first;
                        if (changed || first) {
                            SelectModule(module);
                        } else {
                            EnsureSelection();
                            RenderIndex();
                            RenderDetail();
                            UpdateNavigation();
                            MarkRead();
                        }
                    }
                    if (!ok && !storage_busy)
                        Notice("Mailbox 数据无法读取，原文件已保留。请检查文件或恢复备份后重试。");
                    else if (!prefs_ok)
                        Notice("窗口偏好无法读取；会话内容不受影响，原偏好已保留。");
                    ComposerState();
                    if (storage_busy)
                        RetryRefresh();
                    else {
                        refresh_backoff = 50;
                        if (refresh_again) {
                            refresh_again = false;
                            Refresh();
                        }
                    }
                });
            })) {
            refresh_running = false;
            RetryRefresh();
        }
    }
    void RetryRefresh() {
        if (refresh_timer)
            return;
        refresh_timer = g_timeout_add(
            refresh_backoff,
            +[](gpointer raw) -> gboolean {
                auto* self = static_cast<Impl*>(raw);
                self->refresh_timer = 0;
                self->Refresh();
                return G_SOURCE_REMOVE;
            },
            this);
        refresh_backoff = std::min(1000u, refresh_backoff * 2);
    }
    void SaveGeometrySoon() {
        if (fixture || !ready || !prefs_available)
            return;
        if (geometry_timer)
            g_source_remove(geometry_timer);
        geometry_timer = g_timeout_add(
            250,
            +[](gpointer p) -> gboolean {
                auto* self = static_cast<Impl*>(p);
                self->geometry_timer = 0;
                const Json value = {
                    {"version", 1},
                    {"width", std::clamp(self->width, Metric("minimumWidth"), 4096)},
                    {"height", std::clamp(self->height, Metric("minimumHeight"), 4096)},
                    {"module", self->module}};
                const auto path = self->root;
                self->jobs.Run(std::make_shared<std::atomic<bool>>(false), [path, value] {
                    try {
                        runtime::PrivateDirectory files(path);
                        auto lock = runtime::PrivateDirectory(path / "window").Lock(false);
                        files.Write("window.json", value.dump());
                    } catch (...) {
                    }
                });
                return G_SOURCE_REMOVE;
            },
            this);
    }
    bool Open(const std::string& requested, const std::string& thread) {
        if (!ready || busy || Protected())
            return false;
        if (!requested.empty() && !IsModule(requested))
            return false;
        if (!thread.empty()) {
            bool found = false;
            for (const auto& row : state.document.at("threads"))
                if (row.at("id") == thread) {
                    if (!grants.count(Module(row)))
                        return false;
                    // Select the requested row before marking anything read.
                    // Selecting the module's previous row first could start a
                    // write and silently reject the following deep link.
                    SelectModule(Module(row), false);
                    SelectThread(thread);
                    found = true;
                    break;
                }
            if (!found)
                return false;
        } else if (!requested.empty()) {
            if (!grants.count(requested))
                return false;
            SelectModule(requested);
        }
        gtk_widget_show_all(root_view);
        Layout();
        UpdateNavigation();
        gtk_widget_set_visible(Find(side, "mailbox-new-chat"), module == "chat");
        gtk_widget_set_visible(feedback, *gtk_label_get_text(GTK_LABEL(feedback)) != '\0');
        gtk_widget_show(window);
        gtk_window_present(GTK_WINDOW(window));
        MarkRead();
        return true;
    }
};
Workspace::Workspace(GtkApplication* application, bool fixture)
    : impl_(std::make_unique<Impl>(application, fixture)) {}
Workspace::~Workspace() = default;
GtkWidget* Workspace::Window() const { return impl_->window; }
GtkWidget* Workspace::Content() const { return impl_->root_view; }
bool Workspace::Open(const std::string& module, const std::string& thread) {
    return impl_->Open(module, thread);
}
void Workspace::Hide() { impl_->Hide(); }
void Workspace::Refresh() { impl_->Refresh(); }
bool Workspace::NotifyCompleted(const std::string& id) {
    auto& host = *impl_;
    if (!host.ready || !host.storage_available || host.refresh_running || host.refresh_again) return false;
    if (host.Protected()) return true;
    for (const auto& row : host.state.document.at("threads")) {
        if (row.at("id") != id) continue;
        if (!host.grants.count(Module(row)) || row.at("messages").empty()) return true;
        const auto& last = row.at("messages").back();
        if (last.value("role", "") != "inbound" ||
            (row.contains("generation") && !row.at("generation").is_null() &&
             row.at("generation").value("phase", "") != "succeeded")) return true;
        const auto message = last.at("id").get<std::string>();
        if (host.notified[id] == message) return true;
        if (host.notified.size() > 200) host.notified.clear();
        host.notified[id] = message;
        const auto count = Unread(host.state);
        const auto& source = row.at("source");
        const auto kind = source.value("kind", "");
        std::string label = count > 1 ? "Mailbox 有 " + std::to_string(count) + " 条新消息 · 点击查看" :
            FromDevice(source) ? "收到来自“" + source.value("displayName", "") + "”的文字 · 点击查看" :
            source.value("displayName", "Mailbox") +
            (kind == "codexCLI" || kind == "claudeCodeCLI" || kind == "openAICompatible" ? " 已回复 · 点击查看" : " 发来新消息 · 点击查看");
        if (!host.toast) host.toast = std::make_unique<CompletionToast>([this](const auto& target) { Open("", target); });
        host.toast->Show(id, label, host.theme);
        return true;
    }
    return false;
}
void Workspace::Protect(bool value) { impl_->Protect(value); }
bool Workspace::Protected() const { return impl_->Protected(); }
void Workspace::Fixture(Snapshot state, const std::string& theme, const std::string& module,
                        const std::string& thread, const Json& previews) {
    if (!impl_->fixture)
        throw std::runtime_error("Fixture rendering requires an isolated window");
    Validate(state.document);
    impl_->state = std::move(state);
    impl_->fixture_previews = previews;
    impl_->LoadChatModels(runtime::ConfigurationStore::Defaults());
    impl_->theme = theme;
    ApplyTheme(theme, impl_->root_view);
    impl_->ready = impl_->storage_available = true;
    impl_->grants = {{"terminal", "fixture"}, {"chat", "fixture"}, {"inbox", "fixture"}};
    impl_->RenderNavigation();
    impl_->SelectModule(module);
    if (!thread.empty() || module == "chat")
        impl_->SelectThread(thread);
    gtk_widget_show_all(impl_->root_view);
    gtk_widget_set_visible(impl_->overlay, !Standalone(module));
    gtk_widget_set_visible(impl_->terminal->Widget(), module == "terminal");
    gtk_widget_set_visible(impl_->mail->Widget(), module == "mail");
    impl_->Layout();
    impl_->UpdateNavigation();
}
TerminalWorkspace& Workspace::Terminal() { return *impl_->terminal; }
MailWorkspace& Workspace::Mail() { return *impl_->mail; }
Json Workspace::Inspect() const {
    return {{"terminal", impl_->terminal->Inspect()}, {"mail", impl_->mail->Inspect()}, {"module", impl_->module},
            {"thread", impl_->selected},
            {"revision", impl_->state.revision},
            {"busy", impl_->busy},
            {"unread", Unread(impl_->state)},
            {"ready", impl_->ready},
            {"protected", impl_->Protected()},
            {"notificationThread", impl_->toast ? impl_->toast->Target() : ""},
            {"narrow", impl_->narrow},
            {"sidebarVisible", impl_->sidebar_visible},
            {"sidebarOverlay", impl_->overlay_sidebar}};
}
} // namespace rimes::mailbox
