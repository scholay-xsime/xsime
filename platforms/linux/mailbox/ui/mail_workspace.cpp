#include "mail_workspace.hpp"
#include "desktop.hpp"
#include "mail_platform.hpp"
#include "mail_store.hpp"
#include "mailbox_buffer_client.hpp"
#include "native_mail_contract.hpp"
#include "text_util.hpp"
#include <algorithm>
#include <atomic>
#include <ctime>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>

namespace rimes::mailbox {
namespace {
using namespace rimes::desktop;
using nlohmann::json;
namespace mc = rimes::mail;
namespace platform = rimes::mailbox::mail;

const json& Contract() {
    static const json value = json::parse(rimes::native::kMailContract);
    return value;
}
int Limit(const char* name) { return Contract().at("limits").at(name).get<int>(); }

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

GtkWidget* Named(GtkWidget* widget, const std::string& name) {
    gtk_widget_set_name(widget, name.c_str());
    return widget;
}

GtkWidget* Scroll(GtkWidget* child) {
    auto* view = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(view), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(view), child);
    return view;
}

GtkWidget* Wrapped(const std::string& text, const char* style) {
    auto* label = Label(text, style);
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 1);
    return label;
}

GtkWidget* Entry(const char* placeholder, const std::string& name) {
    auto* entry = Named(gtk_entry_new(), name);
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), placeholder);
    return entry;
}

std::string EntryText(GtkWidget* entry) { return gtk_entry_get_text(GTK_ENTRY(entry)); }

std::string ViewText(GtkWidget* view) {
    auto* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    GtkTextIter a{}, b{};
    gtk_text_buffer_get_bounds(buffer, &a, &b);
    auto* raw = gtk_text_buffer_get_text(buffer, &a, &b, FALSE);
    std::string result = raw;
    g_free(raw);
    return result;
}

void SetViewText(GtkWidget* view, const std::string& text) {
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view)), text.c_str(), static_cast<int>(text.size()));
}

std::string ShortTime(std::int64_t seconds) {
    if (seconds <= 0) return "";
    const std::time_t now = std::time(nullptr), when = static_cast<std::time_t>(seconds);
    std::tm a{}, b{};
    localtime_r(&now, &a);
    localtime_r(&when, &b);
    char buffer[32];
    const char* format = (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday) ? "%H:%M"
                         : a.tm_year == b.tm_year                          ? "%m-%d"
                                                                           : "%Y-%m-%d";
    std::strftime(buffer, sizeof buffer, format, &b);
    return buffer;
}

std::string LongTime(std::int64_t seconds) {
    if (seconds <= 0) return "";
    const std::time_t when = static_cast<std::time_t>(seconds);
    std::tm local{};
    localtime_r(&when, &local);
    char buffer[32];
    std::strftime(buffer, sizeof buffer, "%Y-%m-%d %H:%M", &local);
    return buffer;
}

int LocalOffsetMinutes(std::time_t now) {
    std::tm local{};
    localtime_r(&now, &local);
    return static_cast<int>(local.tm_gmtoff / 60);
}

std::string OneLine(std::string text, std::size_t limit) {
    for (auto& c : text)
        if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    if (text.size() <= limit) return text;
    std::size_t cut = limit;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) --cut;
    return text.substr(0, cut) + "…";
}

std::vector<mc::Address> Recipients(const std::string& text) {
    std::vector<mc::Address> list = mc::ParseAddressList(text);
    return list;
}

std::string FormatRecipients(const std::vector<mc::Address>& list) {
    std::string text;
    for (const auto& address : list) {
        if (!text.empty()) text += ", ";
        text += address.name.empty() || address.name == address.address ? address.address
                                                                         : address.name + " <" + address.address + ">";
    }
    return text;
}

/// Keeps nothing on disk; for fixtures and tests.
class MemorySecrets final : public mc::SecretStore {
  public:
    void Save(const std::string& id, const std::string&, const std::string& secret) override {
        std::lock_guard<std::mutex> lock(mutex_);
        values_[id] = secret;
    }
    std::optional<std::string> Load(const std::string& id) override {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = values_.find(id);
        if (found == values_.end()) return std::nullopt;
        return found->second;
    }
    void Remove(const std::string& id) override {
        std::lock_guard<std::mutex> lock(mutex_);
        values_.erase(id);
    }

  private:
    std::mutex mutex_;
    std::map<std::string, std::string> values_;
};
} // namespace

struct MailWorkspace::Impl {
    GtkWindow* parent;
    json metrics;
    std::function<void()> changed;
    Options options;
    mc::MailStore store;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
    bool enabled = false;
    std::set<std::string> syncing, loading;
    std::string selected, account_filter, query, page = "empty", feedback_text, compose_account;
    bool unread_only = false, adding = false, sending = false, receiving = false;
    guint timer = 0;

    GtkWidget *root, *side, *list, *search, *account_picker, *all_button, *unread_button, *status, *heading, *meta,
        *toolbar, *stack, *reader, *attachments, *feedback;
    // compose
    GtkWidget *compose_from, *compose_to, *compose_cc, *compose_subject, *compose_body, *send_button;
    std::string compose_in_reply_to;
    std::vector<std::string> compose_references;
    // setup
    GtkWidget *setup_address, *setup_password, *setup_imap, *setup_smtp, *setup_help, *setup_feedback, *setup_add,
        *setup_accounts;

    Impl(GtkWindow* window, json tokens, std::function<void()> on_change, Options opts)
        : parent(window), metrics(std::move(tokens)), changed(std::move(on_change)), options(std::move(opts)),
          store(options.root.empty() ? platform::DefaultMailRoot() : options.root) {
        platform::InitializeMailCore();
        if (!options.secrets)
            options.secrets = options.offline ? std::shared_ptr<mc::SecretStore>(std::make_shared<MemorySecrets>())
                                              : std::make_shared<platform::SecretServiceStore>();
        if (!options.transports) options.transports = platform::TransportFactory();
        try {
            store.Load();
        } catch (...) {
        }
        Build();
        RenderAll();
        timer = g_timeout_add_seconds(
            static_cast<guint>(Limit("refreshIntervalSeconds")),
            +[](gpointer data) -> gboolean {
                auto* self = static_cast<Impl*>(data);
                if (self->enabled && gtk_widget_get_mapped(self->root)) self->RefreshAll();
                return G_SOURCE_CONTINUE;
            },
            this);
    }

    ~Impl() {
        alive->store(false);
        if (timer) g_source_remove(timer);
    }

    int Metric(const char* name, int fallback) const {
        return metrics.contains(name) && metrics.at(name).is_number() ? metrics.at(name).get<int>() : fallback;
    }

    // MARK: Layout

    void Build() {
        root = Named(Row(0), "mailbox-mail");
        gtk_widget_set_no_show_all(root, FALSE);

        side = Class(Column(10), "mailbox-side");
        gtk_widget_set_size_request(side, Metric("inboxListWidth", 300) + 24, -1);
        Add(root, side);
        auto* header = Column(10);
        gtk_container_set_border_width(GTK_CONTAINER(header), 16);
        Add(side, header);
        auto* title_row = Row(4);
        auto* title = Label(Contract().at("module").at("title").get<std::string>(), "mailbox-list-title");
        gtk_label_set_xalign(GTK_LABEL(title), 0);
        Add(title_row, title, true);
        auto* refresh = Class(IconButton("arrow.clockwise", "立即收信", [this] { RefreshAll(); }), "mailbox-tool");
        gtk_widget_set_size_request(refresh, 28, 28);
        Add(title_row, Named(refresh, "mail-refresh"));
        auto* manage = Class(IconButton("plus", "添加或管理邮箱账户", [this] { ShowSetup(); }), "mailbox-tool");
        gtk_widget_set_size_request(manage, 28, 28);
        Add(title_row, Named(manage, "mail-accounts"));
        Add(header, title_row);
        search = Named(gtk_search_entry_new(), "mail-search");
        gtk_entry_set_placeholder_text(GTK_ENTRY(search), "搜索发件人或主题");
        g_signal_connect(search, "search-changed", G_CALLBACK(+[](GtkSearchEntry* entry, gpointer data) {
                             auto* self = static_cast<Impl*>(data);
                             self->query = gtk_entry_get_text(GTK_ENTRY(entry));
                             self->RenderList();
                         }),
                         this);
        Add(header, search);
        auto* filters = Row(6);
        account_picker = Named(gtk_combo_box_text_new(), "mail-account-filter");
        g_signal_connect(account_picker, "changed", G_CALLBACK(+[](GtkComboBox* box, gpointer data) {
                             auto* self = static_cast<Impl*>(data);
                             const char* id = gtk_combo_box_get_active_id(box);
                             self->account_filter = id && std::string(id) != "all" ? id : "";
                             self->RenderList();
                         }),
                         this);
        Add(filters, account_picker, true);
        all_button = Named(Button("全部", [this] { unread_only = false; RenderList(); }, "mailbox-filter"), "mail-filter-all");
        unread_button = Named(Button("未读", [this] { unread_only = true; RenderList(); }, "mailbox-filter"), "mail-filter-unread");
        Add(filters, all_button);
        Add(filters, unread_button);
        Add(header, filters);
        status = Named(Wrapped("", "mailbox-secondary"), "mail-status");
        gtk_label_set_lines(GTK_LABEL(status), 2);
        gtk_label_set_ellipsize(GTK_LABEL(status), PANGO_ELLIPSIZE_END);
        Add(header, status);
        list = Named(Column(0), "mail-list");
        Add(side, Scroll(list), true);

        auto* main = Column(0);
        Add(root, main, true);
        auto* top = Row(12);
        gtk_container_set_border_width(GTK_CONTAINER(top), 18);
        auto* titles = Column(4);
        heading = Named(Wrapped("", "mailbox-heading"), "mail-heading");
        meta = Named(Wrapped("", "mailbox-secondary"), "mail-meta");
        gtk_label_set_selectable(GTK_LABEL(meta), TRUE);
        Add(titles, heading);
        Add(titles, meta);
        Add(top, titles, true);
        toolbar = Row(Metric("actionSpacing", 6));
        gtk_widget_set_valign(toolbar, GTK_ALIGN_START);
        Add(top, toolbar);
        Add(main, top);
        Add(main, Class(gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), "mailbox-divider"));

        stack = Named(gtk_stack_new(), "mail-pages");
        Add(main, stack, true);
        auto* empty = Wrapped("选择一封邮件阅读。\n\n授权码只保存在系统密码库，邮件内容只有在你点「加入 Buffer」时才会进入 Buffer。",
                              "mailbox-secondary");
        gtk_widget_set_valign(empty, GTK_ALIGN_START);
        gtk_widget_set_margin_start(empty, 24);
        gtk_widget_set_margin_top(empty, 24);
        gtk_widget_set_margin_end(empty, 24);
        gtk_stack_add_named(GTK_STACK(stack), empty, "empty");

        auto* reader_column = Column(12);
        gtk_container_set_border_width(GTK_CONTAINER(reader_column), 22);
        reader = Named(Class(gtk_text_view_new(), "mailbox-body"), "mail-reader");
        gtk_text_view_set_editable(GTK_TEXT_VIEW(reader), FALSE);
        gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(reader), FALSE);
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(reader), GTK_WRAP_WORD_CHAR);
        gtk_text_view_set_pixels_inside_wrap(GTK_TEXT_VIEW(reader), Metric("bodyLineSpacing", 3));
        Add(reader_column, reader, true);
        attachments = Named(Wrapped("", "mailbox-secondary"), "mail-attachments");
        Add(reader_column, attachments);
        gtk_stack_add_named(GTK_STACK(stack), Scroll(reader_column), "reader");

        gtk_stack_add_named(GTK_STACK(stack), BuildCompose(), "compose");
        gtk_stack_add_named(GTK_STACK(stack), Scroll(BuildSetup()), "setup");

        feedback = Named(Wrapped("", "mailbox-secondary"), "mail-feedback");
        gtk_widget_set_margin_start(feedback, 18);
        gtk_widget_set_margin_end(feedback, 18);
        gtk_widget_set_margin_bottom(feedback, 12);
        Add(main, feedback);
        gtk_widget_show_all(root);
    }

    GtkWidget* Field(GtkWidget* grid, int row, const char* label, GtkWidget* input) {
        auto* caption = Label(label, "mailbox-secondary");
        gtk_label_set_xalign(GTK_LABEL(caption), 1);
        gtk_grid_attach(GTK_GRID(grid), caption, 0, row, 1, 1);
        gtk_widget_set_hexpand(input, TRUE);
        gtk_grid_attach(GTK_GRID(grid), input, 1, row, 1, 1);
        return input;
    }

    GtkWidget* BuildCompose() {
        auto* column = Column(12);
        gtk_container_set_border_width(GTK_CONTAINER(column), 22);
        auto* grid = gtk_grid_new();
        gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
        gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
        compose_from = Field(grid, 0, "发件人", Named(gtk_combo_box_text_new(), "mail-compose-from"));
        compose_to = Field(grid, 1, "收件人", Entry("多个地址用逗号分隔", "mail-compose-to"));
        compose_cc = Field(grid, 2, "抄送", Entry("可选", "mail-compose-cc"));
        compose_subject = Field(grid, 3, "主题", Entry("", "mail-compose-subject"));
        Add(column, grid);
        auto* frame = Class(Column(0), "mailbox-composer");
        compose_body = Named(gtk_text_view_new(), "mail-compose-body");
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(compose_body), GTK_WRAP_WORD_CHAR);
        gtk_text_view_set_left_margin(GTK_TEXT_VIEW(compose_body), 10);
        gtk_text_view_set_right_margin(GTK_TEXT_VIEW(compose_body), 10);
        gtk_text_view_set_top_margin(GTK_TEXT_VIEW(compose_body), 8);
        gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(compose_body), 8);
        auto* body_scroll = gtk_scrolled_window_new(nullptr, nullptr);
        gtk_container_add(GTK_CONTAINER(body_scroll), compose_body);
        Add(frame, body_scroll, true);
        Add(column, frame, true);
        auto* buttons = Row(8);
        Add(buttons, gtk_label_new(""), true);
        Add(buttons, Named(Button("取消", [this] { CancelCompose(); }), "mail-compose-cancel"));
        send_button = Named(Button("发送", [this] { Send(); }, "mailbox-send"), "mail-compose-send");
        Add(buttons, send_button);
        Add(column, buttons);
        return column;
    }

    GtkWidget* BuildSetup() {
        auto* column = Column(12);
        gtk_container_set_border_width(GTK_CONTAINER(column), 22);
        Add(column, Wrapped("支持 QQ、网易 163/126/yeah、新浪、Gmail、阿里邮箱，以及阿里、腾讯、网易企业邮箱（按域名的 MX 记录自动识别）。"
                            "请使用邮箱网页里生成的授权码或应用专用密码，不要填写登录密码。",
                            "mailbox-secondary"));
        auto* grid = gtk_grid_new();
        gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
        gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
        setup_address = Field(grid, 0, "邮箱地址", Entry("name@qq.com", "mail-setup-address"));
        g_signal_connect(setup_address, "changed", G_CALLBACK(+[](GtkEditable*, gpointer data) {
                             static_cast<Impl*>(data)->UpdateHelp();
                         }),
                         this);
        setup_password = Field(grid, 1, "授权码", Entry("授权码 / 应用专用密码", "mail-setup-password"));
        gtk_entry_set_visibility(GTK_ENTRY(setup_password), FALSE);
        gtk_entry_set_input_purpose(GTK_ENTRY(setup_password), GTK_INPUT_PURPOSE_PASSWORD);
        setup_imap = Field(grid, 2, "IMAP 服务器", Entry("自动识别时可留空", "mail-setup-imap"));
        setup_smtp = Field(grid, 3, "SMTP 服务器", Entry("自动识别时可留空", "mail-setup-smtp"));
        Add(column, grid);
        setup_help = Named(Wrapped("", "mailbox-secondary"), "mail-setup-help");
        gtk_label_set_selectable(GTK_LABEL(setup_help), TRUE);
        Add(column, setup_help);
        auto* row = Row(8);
        setup_feedback = Named(Wrapped("", "mailbox-secondary"), "mail-setup-feedback");
        Add(row, setup_feedback, true);
        setup_add = Named(Button("验证并添加", [this] { AddAccount(); }, "mailbox-send"), "mail-setup-add");
        Add(row, setup_add);
        Add(column, row);
        Add(column, Class(gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), "mailbox-divider"));
        Add(column, Label("已添加的账户", "mailbox-list-title"));
        setup_accounts = Named(Column(6), "mail-setup-accounts");
        Add(column, setup_accounts);
        return column;
    }

    // MARK: Rendering

    std::vector<mc::MessageSummary> Rows() const {
        std::vector<mc::MessageSummary> rows;
        const std::string needle = mc::Lower(query);
        for (const auto& message : store.AllMessages()) {
            if (!account_filter.empty() && message.account_id != account_filter) continue;
            if (unread_only && message.seen) continue;
            if (!needle.empty() && mc::Lower(message.subject + "\n" + message.from_name + "\n" + message.from_address)
                                           .find(needle) == std::string::npos)
                continue;
            rows.push_back(message);
            if (rows.size() >= static_cast<std::size_t>(Limit("maximumRows"))) break;
        }
        return rows;
    }

    void RenderAll() {
        RenderAccounts();
        RenderList();
        RenderStatus();
        RenderDetail();
    }

    void RenderAccounts() {
        g_signal_handlers_block_matched(account_picker, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, this);
        gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(account_picker));
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(account_picker), "all", "全部账户");
        for (const auto& account : store.Accounts())
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(account_picker), account.id.c_str(), account.address.c_str());
        if (!account_filter.empty() && !store.FindAccount(account_filter)) account_filter.clear();
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(account_picker), account_filter.empty() ? "all" : account_filter.c_str());
        g_signal_handlers_unblock_matched(account_picker, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, this);
        gtk_widget_set_visible(account_picker, store.Accounts().size() > 1);

        gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(compose_from));
        for (const auto& account : store.Accounts())
            gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(compose_from), account.id.c_str(), account.address.c_str());
        if (!compose_account.empty()) gtk_combo_box_set_active_id(GTK_COMBO_BOX(compose_from), compose_account.c_str());
        if (gtk_combo_box_get_active(GTK_COMBO_BOX(compose_from)) < 0 && !store.Accounts().empty())
            gtk_combo_box_set_active(GTK_COMBO_BOX(compose_from), 0);

        Clear(setup_accounts);
        if (store.Accounts().empty()) Add(setup_accounts, Label("还没有账户。", "mailbox-secondary"));
        for (const auto& account : store.Accounts()) {
            auto* row = Row(8);
            auto* label = Wrapped(account.address + " · " + account.ProviderName(), nullptr);
            Add(row, label, true);
            const std::string id = account.id;
            Add(row, Named(Button("删除", [this, id] { RemoveAccount(id); }), "mail-remove-" + id));
            Add(setup_accounts, row);
        }
        gtk_widget_show_all(setup_accounts);
    }

    void RenderStatus() {
        std::string text;
        if (store.Accounts().empty()) text = "添加邮箱账户后，这里会汇总各账户收件箱。";
        else if (!syncing.empty()) text = "正在收信…";
        else {
            std::optional<std::int64_t> last;
            std::vector<std::string> errors;
            for (const auto& account : store.Accounts())
                if (const auto* cache = store.Cache(account.id)) {
                    if (cache->last_sync && (!last || *cache->last_sync > *last)) last = cache->last_sync;
                    if (!cache->last_error.empty()) errors.push_back(account.address + "：" + cache->last_error);
                }
            text = errors.empty() ? (last ? "上次收信 " + LongTime(*last) : "尚未收信") : errors.front();
        }
        gtk_label_set_text(GTK_LABEL(status), text.c_str());
        for (auto* button : {all_button, unread_button}) {
            auto* context = gtk_widget_get_style_context(button);
            const bool on = (button == unread_button) == unread_only;
            if (on) gtk_style_context_add_class(context, "selected");
            else gtk_style_context_remove_class(context, "selected");
        }
    }

    void RenderList() {
        Clear(list);
        const auto rows = Rows();
        if (rows.empty()) {
            auto* empty = Wrapped(store.Accounts().empty() ? "还没有邮箱账户。点右上角的「+」添加。"
                                  : !query.empty()        ? "没有找到匹配的邮件。"
                                  : unread_only           ? "没有未读邮件。"
                                                          : "收件箱是空的。",
                                  "mailbox-secondary");
            gtk_widget_set_margin_start(empty, 20);
            gtk_widget_set_margin_top(empty, 12);
            Add(list, empty);
        }
        for (const auto& message : rows) {
            const std::string id = message.Id();
            auto* button = Named(Button("", [this, id] { Select(id); }, "mailbox-list-row"), "mail-row-" + id);
            if (id == selected) Class(button, "selected");
            gtk_container_remove(GTK_CONTAINER(button), gtk_bin_get_child(GTK_BIN(button)));
            auto* lines = Column(3);
            auto* title = Row(4);
            auto* name = Label(OneLine(message.from_name.empty() ? message.from_address : message.from_name, 80), "mailbox-list-name");
            gtk_label_set_xalign(GTK_LABEL(name), 0);
            gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
            Add(title, name, true);
            if (!message.seen) Add(title, Label("•", "mailbox-unread"));
            Add(lines, title);
            auto* subject = Label(OneLine(message.subject.empty() ? "（无主题）" : message.subject, 200), "mailbox-list-preview");
            gtk_label_set_xalign(GTK_LABEL(subject), 0);
            gtk_label_set_ellipsize(GTK_LABEL(subject), PANGO_ELLIPSIZE_END);
            Add(lines, subject);
            std::string info = ShortTime(message.date);
            if (store.Accounts().size() > 1)
                if (const auto* account = store.FindAccount(message.account_id)) info += " · " + account->address;
            if (message.has_attachments) info += " · 附件";
            auto* meta_label = Label(info, "mailbox-list-meta");
            gtk_label_set_xalign(GTK_LABEL(meta_label), 0);
            Add(lines, meta_label);
            gtk_widget_set_margin_top(lines, 8);
            gtk_widget_set_margin_bottom(lines, 7);
            gtk_widget_set_margin_start(lines, 15);
            gtk_widget_set_margin_end(lines, 15);
            gtk_container_add(GTK_CONTAINER(button), lines);
            atk_object_set_name(gtk_widget_get_accessible(button),
                                (message.from_name + "，" + message.subject + (message.seen ? "" : "，未读")).c_str());
            Add(list, button);
        }
        gtk_widget_show_all(list);
        RenderStatus();
    }

    GtkWidget* Action(const char* icon, const char* title, const std::string& name, std::function<void()> run, bool sensitive = true) {
        auto* button = Named(Button("", std::move(run), "mailbox-action"), name);
        gtk_container_remove(GTK_CONTAINER(button), gtk_bin_get_child(GTK_BIN(button)));
        auto* face = Row(Metric("actionIconGap", 5));
        Add(face, Icon(icon, Metric("actionIconSize", 14)));
        Add(face, Label(title));
        gtk_container_add(GTK_CONTAINER(button), face);
        gtk_widget_set_size_request(button, -1, Metric("actionHeight", 28));
        atk_object_set_name(gtk_widget_get_accessible(button), title);
        gtk_widget_set_sensitive(button, sensitive && enabled);
        return button;
    }

    void RenderDetail() {
        Clear(toolbar);
        const auto message = selected.empty() ? std::nullopt : store.Message(selected);
        if (page == "setup") {
            gtk_label_set_text(GTK_LABEL(heading), "邮箱账户");
            gtk_label_set_text(GTK_LABEL(meta), "");
            Add(toolbar, Action("square.and.pencil", "写邮件", "mail-new", [this] { ShowCompose(false, false); }, !store.Accounts().empty()));
            UpdateHelp();
        } else if (page == "compose") {
            gtk_label_set_text(GTK_LABEL(heading), compose_in_reply_to.empty() ? "写邮件" : "回复");
            gtk_label_set_text(GTK_LABEL(meta), "以纯文本发送，并存入该账户的“已发送”。");
            gtk_widget_set_sensitive(send_button, enabled && !sending);
        } else if (message && enabled) {
            page = "reader";
            gtk_label_set_text(GTK_LABEL(heading), message->subject.empty() ? "（无主题）" : message->subject.c_str());
            std::string info = (message->from_name == message->from_address ? message->from_address
                                                                            : message->from_name + " <" + message->from_address + ">") +
                               " · " + LongTime(message->date);
            if (const auto* account = store.FindAccount(message->account_id)) info += "\n收件账户 " + account->address;
            gtk_label_set_text(GTK_LABEL(meta), info.c_str());
            const auto body = store.Body(*message);
            const bool ready = body.has_value();
            Add(toolbar, Action("arrow.uturn.left", "回复", "mail-reply", [this] { ShowCompose(true, false); }, ready));
            Add(toolbar, Action("arrow.uturn.left", "全部回复", "mail-reply-all", [this] { ShowCompose(true, true); }, ready));
            Add(toolbar, Action("doc.on.doc", "复制", "mail-copy", [this] { Copy(); }, ready && !body->text.empty()));
            Add(toolbar, Action("text.badge.plus", "加入 Buffer", "mail-buffer", [this] { AddToBuffer(); },
                                ready && !body->text.empty() && !receiving));
            if (body) {
                std::string text = body->text.empty() ? "（这封邮件没有可显示的文字）" : body->text;
                if (body->truncated) text += "\n\n（正文较长，只显示了前 2 MB。）";
                SetViewText(reader, text);
                std::string extra = body->was_html ? "由 HTML 转为纯文本显示，未加载任何远程内容。" : "";
                if (!body->attachments.empty()) {
                    std::string names;
                    for (const auto& name : body->attachments) names += (names.empty() ? "" : "、") + name;
                    extra += (extra.empty() ? "" : "\n") + std::string("附件（未下载）：") + names;
                }
                gtk_label_set_text(GTK_LABEL(attachments), extra.c_str());
            } else {
                SetViewText(reader, loading.count(message->Id()) ? "正在下载正文…" : "正文尚未下载。");
                gtk_label_set_text(GTK_LABEL(attachments), "");
            }
        } else {
            page = "empty";
            gtk_label_set_text(GTK_LABEL(heading), Contract().at("module").at("title").get<std::string>().c_str());
            gtk_label_set_text(GTK_LABEL(meta), "");
            Add(toolbar, Action("square.and.pencil", "写邮件", "mail-new", [this] { ShowCompose(false, false); }, !store.Accounts().empty()));
        }
        gtk_stack_set_visible_child_name(GTK_STACK(stack), page.c_str());
        gtk_label_set_text(GTK_LABEL(feedback), feedback_text.c_str());
        gtk_widget_show_all(toolbar);
    }

    void Notice(const std::string& text) {
        feedback_text = text;
        gtk_label_set_text(GTK_LABEL(feedback), text.c_str());
    }

    void UpdateHelp() {
        const std::string address(mc::Trim(EntryText(setup_address)));
        std::string help;
        if (auto preset = mc::MatchAddress(address)) help = preset->name + "：" + preset->password_help;
        else if (address.find('@') != std::string::npos)
            help = "不是常见邮箱域名：添加时会按 MX 记录识别阿里、腾讯、网易企业邮箱和 Google Workspace；识别不了时请填写 IMAP/SMTP 服务器。";
        gtk_label_set_text(GTK_LABEL(setup_help), help.c_str());
        gtk_widget_set_sensitive(setup_add, enabled && !adding);
    }

    // MARK: Actions

    void Select(const std::string& id) {
        const auto message = store.Message(id);
        if (!message) return;
        selected = id;
        page = "reader";
        Notice("");
        RenderList();
        RenderDetail();
        LoadBody(*message);
    }

    void LoadBody(const mc::MessageSummary& message) {
        if (store.Body(message) || loading.count(message.Id()) || options.offline || !enabled) return;
        const auto* found = store.FindAccount(message.account_id);
        if (!found) return;
        const mc::Account account = *found;
        loading.insert(message.Id());
        auto life = alive;
        auto secrets = options.secrets;
        auto transports = options.transports;
        std::thread([this, life, secrets, transports, account, message] {
            std::optional<mc::MessageBody> body;
            std::string error;
            try {
                const auto password = secrets->Load(account.id);
                if (!password) throw mc::MailError(mc::ErrorKind::MissingPassword, "");
                auto transport = transports();
                body = mc::FetchBody(account, *password, *transport, message.uid, !message.seen);
            } catch (const mc::MailError& failure) {
                error = failure.Describe();
            } catch (const std::exception& failure) {
                error = failure.what();
            }
            Post([this, life, message, body, error] {
                if (!life->load()) return;
                loading.erase(message.Id());
                if (body) store.StoreBody(message, *body);
                else if (selected == message.Id()) Notice(error);
                if (selected == message.Id() && page == "reader") RenderDetail();
                RenderList();
                if (changed) changed();
            });
        }).detach();
    }

    void RefreshAll() {
        for (const auto& account : store.Accounts()) Refresh(account.id);
    }

    void Refresh(const std::string& id) {
        const auto* found = store.FindAccount(id);
        if (!found || syncing.count(id) || options.offline || !enabled) return;
        const mc::Account account = *found;
        syncing.insert(id);
        RenderStatus();
        auto life = alive;
        auto secrets = options.secrets;
        auto transports = options.transports;
        std::thread([this, life, secrets, transports, account] {
            std::optional<mc::InboxResult> result;
            std::string error;
            try {
                const auto password = secrets->Load(account.id);
                if (!password) throw mc::MailError(mc::ErrorKind::MissingPassword, "");
                auto transport = transports();
                result = mc::FetchInbox(account, *password, *transport, Limit("recentLimit"));
            } catch (const mc::MailError& failure) {
                error = failure.Describe();
            } catch (const std::exception& failure) {
                error = failure.what();
            }
            Post([this, life, account, result, error] {
                if (!life->load()) return;
                syncing.erase(account.id);
                if (!store.FindAccount(account.id)) return;
                if (result) store.ApplyInbox(account.id, *result, static_cast<std::int64_t>(std::time(nullptr)));
                else store.RecordError(account.id, error);
                RenderList();
                if (page == "reader" || page == "empty") RenderDetail();
                if (changed) changed();
            });
        }).detach();
    }

    void AddAccount() {
        if (adding || !enabled) return;
        const std::string address = EntryText(setup_address);
        std::string password;
        for (const char c : EntryText(setup_password))
            if (c != ' ') password.push_back(c);
        if (password.empty()) {
            gtk_label_set_text(GTK_LABEL(setup_feedback), "请填写授权码。");
            return;
        }
        const std::string imap = EntryText(setup_imap), smtp = EntryText(setup_smtp);
        adding = true;
        gtk_label_set_text(GTK_LABEL(setup_feedback), "正在登录并读取收件箱…");
        UpdateHelp();
        auto life = alive;
        auto secrets = options.secrets;
        auto transports = options.transports;
        const auto existing = store.AccountIdForAddress(address);
        const bool offline = options.offline;
        std::thread([this, life, secrets, transports, address, password, imap, smtp, existing, offline] {
            std::optional<mc::Account> account;
            std::optional<mc::InboxResult> inbox;
            std::string error;
            try {
                account = mc::ResolveAccount(address, imap, smtp, offline ? mc::MxResolver([](const std::string&, std::chrono::milliseconds) { return std::vector<std::string>(); }) : platform::SystemMxResolver());
                account->id = existing.value_or(mc::NewUuid());
                auto transport = transports();
                inbox = mc::FetchInbox(*account, password, *transport, Limit("recentLimit"));
                secrets->Save(account->id, account->address, password);
            } catch (const mc::MailError& failure) {
                error = failure.Describe();
            } catch (const std::exception& failure) {
                error = failure.what();
            }
            Post([this, life, account, inbox, error] {
                if (!life->load()) return;
                adding = false;
                if (error.empty() && account && inbox) {
                    try {
                        store.UpsertAccount(*account);
                        store.ApplyInbox(account->id, *inbox, static_cast<std::int64_t>(std::time(nullptr)));
                        gtk_entry_set_text(GTK_ENTRY(setup_password), "");
                        gtk_entry_set_text(GTK_ENTRY(setup_address), "");
                        gtk_entry_set_text(GTK_ENTRY(setup_imap), "");
                        gtk_entry_set_text(GTK_ENTRY(setup_smtp), "");
                        gtk_label_set_text(GTK_LABEL(setup_feedback), ("已添加 " + account->address + "。").c_str());
                    } catch (const mc::MailError& failure) {
                        gtk_label_set_text(GTK_LABEL(setup_feedback), failure.Describe().c_str());
                    }
                } else {
                    gtk_label_set_text(GTK_LABEL(setup_feedback), error.c_str());
                }
                RenderAll();
                if (changed) changed();
            });
        }).detach();
    }

    void RemoveAccount(const std::string& id) {
        const auto* account = store.FindAccount(id);
        if (!account) return;
        if (!options.offline &&
            !Confirm(parent, "删除邮箱账户？", "将从本机移除 " + account->address + " 的授权码和缓存的邮件，服务器上的邮件不受影响。"))
            return;
        auto secrets = options.secrets;
        std::thread([secrets, id] { secrets->Remove(id); }).detach();
        store.RemoveAccount(id);
        if (!selected.empty() && selected.rfind(id + "/", 0) == 0) selected.clear();
        RenderAll();
        if (changed) changed();
    }

    void Copy() {
        const auto message = store.Message(selected);
        if (!message) return;
        const auto body = store.Body(*message);
        if (!body || body->text.empty()) return;
        auto* clipboard = gtk_clipboard_get_for_display(gtk_widget_get_display(root), GDK_SELECTION_CLIPBOARD);
        gtk_clipboard_set_text(clipboard, body->text.c_str(), static_cast<int>(body->text.size()));
        Notice("已复制正文。");
    }

    void AddToBuffer() {
        if (receiving || !enabled) return;
        const auto message = store.Message(selected);
        if (!message) return;
        const auto body = store.Body(*message);
        if (!body || body->text.empty()) return;
        receiving = true;
        Notice("正在加入 Buffer…");
        RenderDetail();
        auto life = alive;
        const std::string account = message->account_id, text = body->text;
        const std::uint32_t uid = message->uid;
        std::thread([this, life, account, uid, text] {
            std::string result;
            try {
                result = ReceiveMailInBuffer(account, uid, text, [life] { return life->load(); });
            } catch (const std::exception& failure) {
                result = failure.what();
            }
            Post([this, life, result] {
                if (!life->load()) return;
                receiving = false;
                Notice(result);
                if (page == "reader") RenderDetail();
            });
        }).detach();
    }

    void ShowSetup() {
        page = "setup";
        Notice("");
        RenderDetail();
        gtk_widget_grab_focus(setup_address);
    }

    void ShowCompose(bool reply, bool reply_all) {
        if (store.Accounts().empty()) {
            ShowSetup();
            return;
        }
        compose_in_reply_to.clear();
        compose_references.clear();
        if (reply) {
            const auto message = store.Message(selected);
            const auto body = message ? store.Body(*message) : std::nullopt;
            if (!message || !body) return;
            const auto* account = store.FindAccount(message->account_id);
            const mc::Header header = mc::ParseHeader(body->header);
            const auto draft = mc::BuildReply(header, body->text, account ? account->address : "", reply_all);
            compose_account = message->account_id;
            gtk_entry_set_text(GTK_ENTRY(compose_to), FormatRecipients(draft.to).c_str());
            gtk_entry_set_text(GTK_ENTRY(compose_cc), FormatRecipients(draft.cc).c_str());
            gtk_entry_set_text(GTK_ENTRY(compose_subject), draft.subject.c_str());
            SetViewText(compose_body, draft.body);
            compose_in_reply_to = draft.in_reply_to;
            compose_references = draft.references;
        } else if (page != "compose") {
            compose_account = account_filter;
            gtk_entry_set_text(GTK_ENTRY(compose_to), "");
            gtk_entry_set_text(GTK_ENTRY(compose_cc), "");
            gtk_entry_set_text(GTK_ENTRY(compose_subject), "");
            SetViewText(compose_body, "");
        }
        RenderAccounts();
        page = "compose";
        Notice("");
        RenderDetail();
        GtkTextIter start;
        gtk_text_buffer_get_start_iter(gtk_text_view_get_buffer(GTK_TEXT_VIEW(compose_body)), &start);
        gtk_text_buffer_place_cursor(gtk_text_view_get_buffer(GTK_TEXT_VIEW(compose_body)), &start);
        gtk_widget_grab_focus(reply ? compose_body : compose_to);
    }

    void CancelCompose() {
        page = selected.empty() ? "empty" : "reader";
        Notice("");
        RenderDetail();
    }

    void Send() {
        if (sending || !enabled) return;
        const char* id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(compose_from));
        const auto* found = id ? store.FindAccount(id) : nullptr;
        if (!found) {
            Notice("请选择发件账户。");
            return;
        }
        mc::OutgoingMessage message;
        message.from = {"", found->address};
        message.to = Recipients(EntryText(compose_to));
        message.cc = Recipients(EntryText(compose_cc));
        message.subject = std::string(mc::Trim(EntryText(compose_subject)));
        message.body = ViewText(compose_body);
        message.in_reply_to = compose_in_reply_to;
        message.references = compose_references;
        const std::time_t now = std::time(nullptr);
        message.date = static_cast<std::int64_t>(now);
        message.utc_offset_minutes = LocalOffsetMinutes(now);
        if (message.to.empty() && message.cc.empty()) {
            Notice("请填写收件人。");
            return;
        }
        for (const auto* list : {&message.to, &message.cc})
            for (const auto& address : *list)
                if (!mc::IsPlausibleAddress(address.address)) {
                    Notice("邮箱地址无效：" + address.address);
                    return;
                }
        if (message.subject.empty() && !options.offline &&
            !Confirm(parent, "没有主题", "这封邮件没有主题，仍要发送吗？"))
            return;
        const mc::Account account = *found;
        sending = true;
        compose_account = account.id;
        Notice("正在发送…");
        RenderDetail();
        auto life = alive;
        auto secrets = options.secrets;
        auto transports = options.transports;
        std::thread([this, life, secrets, transports, account, message] {
            std::optional<mc::SendResult> result;
            std::string error;
            try {
                const auto password = secrets->Load(account.id);
                if (!password) throw mc::MailError(mc::ErrorKind::MissingPassword, "");
                result = mc::SendMessage(account, *password, message, transports);
            } catch (const mc::MailError& failure) {
                error = failure.Describe();
            } catch (const std::exception& failure) {
                error = failure.what();
            }
            Post([this, life, result, error] {
                if (!life->load()) return;
                sending = false;
                if (result) {
                    page = selected.empty() ? "empty" : "reader";
                    SetViewText(compose_body, "");
                    gtk_entry_set_text(GTK_ENTRY(compose_to), "");
                    gtk_entry_set_text(GTK_ENTRY(compose_cc), "");
                    gtk_entry_set_text(GTK_ENTRY(compose_subject), "");
                    compose_in_reply_to.clear();
                    compose_references.clear();
                    Notice(result->saved_to_sent ? "已发送。" : "已发送，但没能存入“已发送”：" + result->save_error);
                } else {
                    Notice("发送失败，草稿已保留。" + error);
                }
                RenderDetail();
            });
        }).detach();
    }
};

MailWorkspace::MailWorkspace(GtkWindow* parent, const nlohmann::json& metrics, std::function<void()> changed, Options options)
    : impl_(std::make_unique<Impl>(parent, metrics, std::move(changed), std::move(options))) {}
MailWorkspace::~MailWorkspace() = default;
GtkWidget* MailWorkspace::Widget() const { return impl_->root; }
void MailWorkspace::SetEnabled(bool enabled) {
    if (impl_->enabled == enabled) return;
    impl_->enabled = enabled;
    gtk_widget_set_sensitive(impl_->root, enabled);
    if (!enabled) {
        // A locked session hides message text until it is unlocked.
        SetViewText(impl_->reader, "");
        impl_->page = impl_->page == "reader" ? "empty" : impl_->page;
    }
    impl_->RenderDetail();
    impl_->UpdateHelp();
}
void MailWorkspace::Activate() {
    for (const auto& account : impl_->store.Accounts()) {
        const auto* cache = impl_->store.Cache(account.id);
        if (!cache || !cache->last_sync ||
            std::time(nullptr) - *cache->last_sync >= Limit("refreshIntervalSeconds"))
            impl_->Refresh(account.id);
    }
}
int MailWorkspace::UnreadCount() const { return impl_->store.UnreadCount(); }
void MailWorkspace::Select(const std::string& id) { impl_->Select(id); }
void MailWorkspace::ShowCompose(bool reply, bool reply_all) { impl_->ShowCompose(reply, reply_all); }
void MailWorkspace::ShowSetup() { impl_->ShowSetup(); }
nlohmann::json MailWorkspace::Inspect() const {
    const auto& i = *impl_;
    json rows = json::array();
    for (const auto& message : i.Rows()) rows.push_back({{"id", message.Id()}, {"subject", message.subject}, {"seen", message.seen}});
    return {{"page", i.page},
            {"selected", i.selected},
            {"rows", rows},
            {"unread", i.store.UnreadCount()},
            {"accounts", i.store.Accounts().size()},
            {"heading", gtk_label_get_text(GTK_LABEL(i.heading))},
            {"reader", ViewText(i.reader)},
            {"composeTo", EntryText(i.compose_to)},
            {"composeCc", EntryText(i.compose_cc)},
            {"composeSubject", EntryText(i.compose_subject)},
            {"composeBody", ViewText(i.compose_body)},
            {"status", gtk_label_get_text(GTK_LABEL(i.status))},
            {"feedback", i.feedback_text},
            {"enabled", i.enabled}};
}

} // namespace rimes::mailbox
