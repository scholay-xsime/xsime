#include "phone_sending.hpp"
#include "account_widgets.hpp"
#include <algorithm>
#include <thread>

namespace rimes::account {
namespace {
constexpr char kTitle[] = "发送到手机";

void Activated(GtkWidget* item, std::function<void()> work) {
    g_signal_connect_data(item, "activate", G_CALLBACK((+[](GtkMenuItem*, gpointer data) {
        const auto work = *static_cast<std::function<void()>*>(data);
        work();
    })), new std::function<void()>(std::move(work)), +[](gpointer data, GClosure*) { delete static_cast<std::function<void()>*>(data); }, GConnectFlags(0));
}
} // namespace

PhoneSending::PhoneSending(std::function<void()> changed) : changed_(std::move(changed)) {}
PhoneSending::~PhoneSending() {
    gone_->store(true);
    g_clear_object(&folder_); // which ends it
}

void PhoneSending::Look() {
    if (is_followed_) return;
    if (!AreDevicesUsed()) return LookWhenThereIsOne();
    is_followed_ = true;
    Follow();
}
// The first phone may be paired while the window is open.
void PhoneSending::LookWhenThereIsOne() {
    if (folder_) return;
    const auto folder = DevicesFolder();
    if (folder.empty()) return;
    auto* file = g_file_new_for_path(folder.c_str());
    folder_ = g_file_monitor_directory(file, G_FILE_MONITOR_NONE, nullptr, nullptr);
    g_object_unref(file);
    if (folder_) g_signal_connect(folder_, "changed", G_CALLBACK((+[](GFileMonitor*, GFile*, GFile*, GFileMonitorEvent, gpointer data) {
        auto* self = static_cast<PhoneSending*>(data);
        if (AreDevicesUsed()) self->Look();
    })), this);
}
// Goes on when rimes-account ends, as it does after an update.
void PhoneSending::Follow() {
    std::thread([this, gone = gone_] {
        while (!gone->load()) {
            const bool is_there = Watch(*gone, [&](const Json& message) {
                Later([this, gone, message] { if (!gone->load()) Show(message); });
            }, "phones");
            if (gone->load()) return;
            // Another look when the window comes into view again.
            if (!is_there) return Later([this, gone] { if (!gone->load()) is_followed_ = false; });
            for (int step = 0; step < 20 && !gone->load(); ++step) std::this_thread::sleep_for(50ms);
        }
    }).detach();
}
void PhoneSending::Show(const Json& message) {
    phones_.clear();
    for (const auto& phone : message.at("phones")) phones_.push_back({phone.at("id"), phone.at("name")});
    is_allowed_ = message.at("canSend");
    members_only_ = message.at("membersOnly");
    if (changed_) changed_();
}

std::vector<PhoneSending::Phone> PhoneSending::Phones(const std::string& except) const {
    auto phones = phones_;
    phones.erase(std::remove_if(phones.begin(), phones.end(), [&](const Phone& phone) { return phone.id == except; }), phones.end());
    return phones;
}
std::string PhoneSending::Title() const { return is_allowed_ ? kTitle : std::string(kTitle) + "（会员功能）"; }
std::string PhoneSending::Help(const std::string& except) const {
    if (!is_allowed_) return members_only_;
    const auto phones = Phones(except);
    return phones.size() == 1 ? "发送到“" + phones[0].name + "”" : kTitle;
}

GtkWidget* PhoneSending::Menu(const std::vector<Phone>& phones, Fetch fetch, Report report) {
    auto* menu = gtk_menu_new();
    for (const auto& phone : phones) {
        auto* item = gtk_menu_item_new_with_label(phone.name.c_str());
        Activated(item, [this, gone = gone_, phone, fetch, report] { if (!gone->load()) Send(phone, fetch, report); });
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
    }
    gtk_widget_show_all(menu);
    return menu;
}
void PhoneSending::SendFrom(GtkWidget* button, const std::string& except, Fetch fetch, Report report, const Popup& popup) {
    const auto phones = Phones(except);
    if (!is_allowed_ || phones.empty()) return;
    if (phones.size() == 1) return Send(phones[0], fetch, report);
    auto* menu = Menu(phones, std::move(fetch), std::move(report));
    if (popup) return popup(menu, button);
    // Not at once: what was chosen is told after this.
    g_signal_connect(menu, "selection-done", G_CALLBACK((+[](GtkMenuShell* menu, gpointer) { gtk_widget_destroy(GTK_WIDGET(menu)); })), nullptr);
    gtk_menu_popup_at_widget(GTK_MENU(menu), button, GDK_GRAVITY_SOUTH_WEST, GDK_GRAVITY_NORTH_WEST, nullptr);
}
GtkWidget* PhoneSending::MenuItem(Fetch fetch, Report report) {
    if (phones_.empty()) return nullptr;
    auto* item = gtk_menu_item_new_with_label(Title().c_str());
    gtk_widget_set_tooltip_text(item, Help().c_str());
    gtk_widget_set_sensitive(item, is_allowed_);
    if (!is_allowed_) return item;
    if (phones_.size() > 1) gtk_menu_item_set_submenu(GTK_MENU_ITEM(item), Menu(phones_, std::move(fetch), std::move(report)));
    else Activated(item, [this, gone = gone_, phone = phones_[0], fetch, report] { if (!gone->load()) Send(phone, fetch, report); });
    return item;
}

void PhoneSending::Send(const Phone& phone, const Fetch& fetch, const Report& report) {
    fetch([this, gone = gone_, phone, report](std::optional<Text> text) {
        if (!gone->load()) Send(phone, text.value_or(Text{}), report);
    });
}
void PhoneSending::Send(const Phone& phone, const Text& text, const Report& report) {
    const auto now = g_get_monotonic_time();
    const auto what = phone.id + text.text;
    if (what == last_ && now - last_at_ < G_USEC_PER_SEC) return;
    last_ = what;
    last_at_ = now;

    const auto is_done = std::make_shared<bool>(false);
    struct Slow { std::shared_ptr<std::atomic<bool>> gone; std::shared_ptr<bool> is_done; Report report; std::string text; };
    g_timeout_add_full(G_PRIORITY_DEFAULT, 1000, +[](gpointer data) -> gboolean {
        const auto& slow = *static_cast<Slow*>(data);
        if (!slow.gone->load() && !*slow.is_done) slow.report(slow.text, false);
        return G_SOURCE_REMOVE;
    }, new Slow{gone_, is_done, report, "正在发送到“" + phone.name + "”…"}, +[](gpointer data) { delete static_cast<Slow*>(data); });
    std::thread([gone = gone_, is_done, report, phone, text] {
        const auto reply = Call("send", {{"text", text.text}, {"title", text.subject}, {"device", phone.id}}, *gone);
        const auto state = reply.ok ? String(reply.result, "state") : "";
        const bool is_fine = state == "waiting" || state == "sent" || state == "delivered";
        Later([gone, is_done, report, is_fine, said = reply.ok ? String(reply.result, "stateText") : reply.message] {
            *is_done = true;
            if (!gone->load()) report(said, !is_fine);
        });
    }).detach();
}
} // namespace rimes::account
