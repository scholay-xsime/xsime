#include "phone_workspace.hpp"
#include "account_widgets.hpp"
#include "desktop.hpp"
#include <atomic>
#include <thread>

namespace rimes::mailbox {
using namespace rimes::desktop;
namespace {
GtkWidget* Named(GtkWidget* widget, const std::string& name) {
    gtk_widget_set_name(widget, name.c_str());
    return widget;
}
std::string Text(GtkWidget* view) {
    auto* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    GtkTextIter begin{}, end{};
    gtk_text_buffer_get_bounds(buffer, &begin, &end);
    auto* raw = gtk_text_buffer_get_text(buffer, &begin, &end, FALSE);
    std::string text = raw;
    g_free(raw);
    return text;
}
GtkWidget* Scroll(GtkWidget* child) {
    auto* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scroll), child);
    return scroll;
}
bool IsBlank(const std::string& text) {
    for (const char* at = text.c_str(); *at; at = g_utf8_next_char(at))
        if (!g_unichar_isspace(g_utf8_get_char(at))) return false;
    return true;
}
} // namespace

struct PhoneWorkspace::Impl {
    account::PhoneSending* sending;
    Options options;
    GtkWidget *root = nullptr, *list = nullptr, *input = nullptr, *placeholder = nullptr, *take = nullptr, *send = nullptr, *state = nullptr;
    std::vector<account::PhoneSending::Phone> phones;
    bool can_send = false, is_shown = false, is_taking = false;
    std::string members_only, chosen, shown_ids, said;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);

    void Build() {
        root = Named(Column(0), "mailbox-phone");
        // The window may go before this does, and while the Buffer is still being asked.
        g_signal_connect(root, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer data) {
            auto* self = static_cast<Impl*>(data);
            self->alive->store(false);
            self->root = nullptr;
        }), this);
        auto* page = Column(12);
        for (auto side : {&gtk_widget_set_margin_start, &gtk_widget_set_margin_end, &gtk_widget_set_margin_top, &gtk_widget_set_margin_bottom})
            side(page, 16);
        Add(root, page, true);
        Add(page, Label("手机", "mailbox-heading"));
        list = Named(Row(6), "mailbox-phone-list");
        Add(page, list);
        input = Named(gtk_text_view_new(), "mailbox-phone-input");
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(input), GTK_WRAP_WORD_CHAR);
        gtk_text_view_set_top_margin(GTK_TEXT_VIEW(input), 6);
        gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(input), 6);
        atk_object_set_name(gtk_widget_get_accessible(input), "发给手机的文字");
        auto* scroll = Scroll(input);
        gtk_widget_set_size_request(scroll, -1, 120);
        auto* over = gtk_overlay_new();
        gtk_container_add(GTK_CONTAINER(over), scroll);
        placeholder = Label("输入要发给手机的文字…", "mailbox-placeholder");
        gtk_widget_set_halign(placeholder, GTK_ALIGN_START);
        gtk_widget_set_valign(placeholder, GTK_ALIGN_START);
        gtk_widget_set_margin_top(placeholder, 6);
        gtk_widget_set_no_show_all(placeholder, TRUE);
        gtk_overlay_add_overlay(GTK_OVERLAY(over), placeholder);
        gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(over), placeholder, TRUE);
        auto* actions = Row(8);
        take = Named(Button("取用缓冲区文字", [this] { Take(); }), "mailbox-phone-take");
        gtk_widget_set_size_request(take, -1, 28);
        Add(actions, take);
        state = Named(Label("", "mailbox-hint"), "mailbox-phone-state");
        gtk_label_set_xalign(GTK_LABEL(state), 0);
        gtk_label_set_ellipsize(GTK_LABEL(state), PANGO_ELLIPSIZE_END);
        Add(actions, state, true);
        send = Named(Button("发送", [this] { Send(); }, "mailbox-send"), "mailbox-phone-send");
        gtk_button_set_image(GTK_BUTTON(send), Icon("paperplane.fill", 12));
        gtk_button_set_always_show_image(GTK_BUTTON(send), TRUE);
        gtk_widget_set_size_request(send, -1, 28);
        Add(actions, send);
        auto* box = Column(5);
        Add(box, over);
        Add(box, actions);
        auto* frame = Class(gtk_event_box_new(), "mailbox-composer");
        for (auto side : {&gtk_widget_set_margin_start, &gtk_widget_set_margin_end, &gtk_widget_set_margin_top, &gtk_widget_set_margin_bottom})
            side(box, 10);
        gtk_container_add(GTK_CONTAINER(frame), box);
        Add(page, frame);
        g_signal_connect(gtk_text_view_get_buffer(GTK_TEXT_VIEW(input)), "changed", G_CALLBACK(+[](GtkTextBuffer*, gpointer data) {
            auto* self = static_cast<Impl*>(data);
            self->said.clear();
            self->Controls();
        }), this);
        gtk_widget_show_all(root);
        gtk_widget_set_no_show_all(root, TRUE);
        Render();
    }
    const account::PhoneSending::Phone* Chosen() const {
        for (const auto& phone : phones)
            if (phone.id == chosen) return &phone;
        return nullptr;
    }
    // Why nothing can be sent, in one line; empty when it can.
    std::string Reason() const {
        if (phones.empty()) return "还没有配对的手机，请在 设置 › 账号 › 我的设备 中配对";
        if (!can_send) return members_only.empty() ? "发送到手机是会员功能" : members_only;
        if (options.allowed && !options.allowed()) return "会话已锁定，解锁后可发送";
        return "";
    }
    void Render() {
        if (!root) return;
        if (!Chosen()) chosen = phones.empty() ? "" : phones.front().id;
        std::string ids;
        for (const auto& phone : phones) ids += phone.id + "\n" + phone.name + "\n";
        // A new button under a pressed mouse would lose the click.
        if (std::exchange(shown_ids, ids) != ids) {
            Clear(list);
            for (const auto& phone : phones) {
                auto* button = Named(Button(phone.name, [this, id = phone.id] { chosen = id; said.clear(); Render(); }, "mailbox-filter"),
                                     "mailbox-phone-" + phone.id);
                gtk_button_set_image(GTK_BUTTON(button), Icon("iphone", 12));
                gtk_button_set_always_show_image(GTK_BUTTON(button), TRUE);
                gtk_widget_set_size_request(button, -1, 26);
                Add(list, button);
            }
            gtk_widget_show_all(list);
        }
        gtk_widget_set_visible(list, !phones.empty());
        auto* children = gtk_container_get_children(GTK_CONTAINER(list));
        std::size_t index = 0;
        for (auto* item = children; item && index < phones.size(); item = item->next, ++index) {
            auto* style = gtk_widget_get_style_context(GTK_WIDGET(item->data));
            const bool is_chosen = phones[index].id == chosen;
            if (is_chosen) gtk_style_context_add_class(style, "selected");
            else gtk_style_context_remove_class(style, "selected");
            atk_object_set_name(gtk_widget_get_accessible(GTK_WIDGET(item->data)),
                                (is_chosen ? "已选：" + phones[index].name : phones[index].name).c_str());
        }
        g_list_free(children);
        Controls();
    }
    void Controls() {
        const auto reason = Reason();
        const auto text = Text(input);
        gtk_widget_set_visible(placeholder, text.empty());
        gtk_widget_set_sensitive(input, reason.empty());
        gtk_widget_set_sensitive(take, reason.empty() && !is_taking);
        gtk_widget_set_sensitive(send, reason.empty() && Chosen() && !IsBlank(text));
        const auto line = reason.empty() ? said : reason;
        gtk_label_set_text(GTK_LABEL(state), line.c_str());
        gtk_widget_set_tooltip_text(state, line.c_str());
    }
    void Say(const std::string& line) {
        said = line;
        Controls();
    }
    void Take() {
        if (!options.buffer_text || is_taking || !Reason().empty()) return;
        is_taking = true;
        Controls();
        std::thread([this, life = alive, read = options.buffer_text] {
            std::string text, problem;
            try {
                text = read();
            } catch (const std::exception& error) {
                problem = error.what();
            }
            account::Later([this, life, text, problem] {
                if (!life->load()) return;
                is_taking = false;
                if (!problem.empty()) return Say(problem);
                if (IsBlank(text)) return Say("缓冲区里没有文字");
                auto* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(input));
                gtk_text_buffer_insert_at_cursor(buffer, text.c_str(), -1);
                Say("已取用缓冲区文字");
            });
        }).detach();
    }
    void Send() {
        const auto* phone = Chosen();
        const auto text = Text(input);
        if (!sending || !phone || IsBlank(text) || !Reason().empty()) return;
        sending->SendText(*phone, {text, ""}, [this, life = alive, text](const std::string& line, bool is_problem) {
            if (!life->load()) return;
            // What was sent leaves the field; what was not stays to be sent again.
            if (!is_problem && line.rfind("正在发送", 0) != 0 && Text(input) == text)
                gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(input)), "", 0);
            Say(line);
        });
    }
};

PhoneWorkspace::PhoneWorkspace(account::PhoneSending* phones, Options options) : impl_(std::make_unique<Impl>()) {
    impl_->sending = phones;
    impl_->options = std::move(options);
    impl_->Build();
    Refresh();
}
PhoneWorkspace::~PhoneWorkspace() {
    impl_->alive->store(false);
    if (!impl_->root) return;
    g_signal_handlers_disconnect_by_data(gtk_text_view_get_buffer(GTK_TEXT_VIEW(impl_->input)), impl_.get());
    g_signal_handlers_disconnect_by_data(impl_->root, impl_.get());
}
GtkWidget* PhoneWorkspace::Widget() const { return impl_->root; }
void PhoneWorkspace::Attach(account::PhoneSending* phones) {
    impl_->sending = phones;
    Refresh();
}
void PhoneWorkspace::Refresh() {
    if (impl_->sending && !impl_->is_shown) {
        impl_->phones = impl_->sending->Phones();
        impl_->can_send = impl_->sending->IsAllowed();
        impl_->members_only = impl_->can_send ? "" : impl_->sending->Help();
    }
    impl_->Render();
}
void PhoneWorkspace::Show(const std::vector<account::PhoneSending::Phone>& phones, bool can_send, const std::string& members_only) {
    impl_->is_shown = true;
    impl_->phones = phones;
    impl_->can_send = can_send;
    impl_->members_only = members_only;
    impl_->Render();
}
} // namespace rimes::mailbox
