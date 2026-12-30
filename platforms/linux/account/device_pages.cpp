// 我的设备 and 设置同步.
#include "account_pane.hpp"
#include "account_widgets.hpp"
#include "qr_code.hpp"
#include <algorithm>
#include <cmath>
#include <ctime>
#include <thread>
#ifdef GDK_WINDOWING_X11
#include <gdk/gdkx.h>
#endif

namespace rimes::account {
using namespace desktop;
namespace {
constexpr char kLater[] = "请稍后再试。";
constexpr gint64 kAskFor = 1'000'000, kLongestFrame = 100'000; // µs

double Now() { return static_cast<double>(g_get_real_time()) / 1e6; }
std::string When(double at) {
    const auto seconds = static_cast<std::time_t>(at), today = static_cast<std::time_t>(Now());
    std::tm then{}, now{};
    if (!localtime_r(&seconds, &then) || !localtime_r(&today, &now)) return "";
    char time[8];
    std::strftime(time, sizeof time, "%H:%M", &then);
    if (then.tm_year == now.tm_year && then.tm_yday == now.tm_yday) return time;
    return std::to_string(then.tm_mon + 1) + "月" + std::to_string(then.tm_mday) + "日 " + time;
}
// Black on white with a wide edge, whatever the theme: a phone has to read it.
GtkWidget* Picture(const std::string& text) {
    constexpr int kUnit = 4, kEdge = 4;
    using xsime::service::QrCode;
    auto code = xsime::service::MakeQrCode(text).value_or(QrCode{});
    const int side = kUnit * (code.size + 2 * kEdge);
    auto* area = gtk_drawing_area_new();
    gtk_widget_set_size_request(area, side, side);
    gtk_widget_set_halign(area, GTK_ALIGN_START);
    gtk_widget_set_valign(area, GTK_ALIGN_START);
    auto* accessible = gtk_widget_get_accessible(area);
    atk_object_set_role(accessible, ATK_ROLE_IMAGE);
    atk_object_set_name(accessible, "配对二维码");
    g_signal_connect_data(area, "draw", G_CALLBACK((+[](GtkWidget*, cairo_t* cairo, gpointer data) -> gboolean {
        const auto& code = *static_cast<QrCode*>(data);
        cairo_set_source_rgb(cairo, 1, 1, 1);
        cairo_paint(cairo);
        cairo_set_antialias(cairo, CAIRO_ANTIALIAS_NONE);
        cairo_set_source_rgb(cairo, 0, 0, 0);
        for (int y = 0; y < code.size; ++y)
            for (int x = 0; x < code.size; ++x)
                if (code.At(x, y)) cairo_rectangle(cairo, (x + kEdge) * kUnit, (y + kEdge) * kUnit, kUnit, kUnit);
        cairo_fill(cairo);
        return TRUE;
    })), new QrCode(std::move(code)), +[](gpointer data, GClosure*) { delete static_cast<QrCode*>(data); }, GConnectFlags(0));
    return area;
}
// Calls `tick` now and every `milliseconds`, for as long as the widget is there and it says so.
void Every(GtkWidget* widget, guint milliseconds, std::function<bool(GtkWidget*)> tick) {
    struct Timer { Weak widget; std::function<bool(GtkWidget*)> tick; };
    if (!tick(widget)) return;
    g_timeout_add_full(G_PRIORITY_DEFAULT, milliseconds, +[](gpointer data) -> gboolean {
        auto* timer = static_cast<Timer*>(data);
        auto* widget = timer->widget.Get();
        return widget && timer->tick(widget) ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
    }, new Timer{Weak(widget), std::move(tick)}, +[](gpointer data) { delete static_cast<Timer*>(data); });
}
// X11 only: the window goes on being drawn there.
bool IsOnAnotherWorkspace(GtkWindow* window) {
#ifdef GDK_WINDOWING_X11
    auto* gdk = gtk_widget_get_window(GTK_WIDGET(window));
    if (!gdk || !GDK_IS_X11_WINDOW(gdk)) return false;
    constexpr guint32 kEverywhere = 0xffffffff;
    const auto own = gdk_x11_window_get_desktop(gdk);
    return own != kEverywhere && own != gdk_x11_screen_get_current_desktop(gdk_window_get_screen(gdk));
#else
    (void)window;
    return false;
#endif
}
} // namespace

void AccountPane::OutOfSight() {
    if (page_ != Page::Devices || is_void_ || !devices_.is_object()) return;
    const auto state = String(devices_.at("pairing"), "state");
    if (state != "showing" && state != "asking") return;
    is_void_ = true;
    // Also when this page is gone by then.
    std::thread([] { (void)Call("closePairing", Json::object(), std::atomic<bool>{false}); }).detach();
}
// Wayland does not tell a window that it is minimised or on another workspace. It is only not
// asked to draw any more, so every now and then a pixel of it is made to need it.
void AccountPane::WatchSight(GtkWidget* pairing) {
    if (rendering_) return;
    Every(pairing, 500, [this, gone = gone_](GtkWidget*) {
        if (gone->load()) return false;
        if (is_minimised_ || !gtk_widget_get_mapped(GTK_WIDGET(window_)) || IsOnAnotherWorkspace(window_) || ++undrawn_ > 4) {
            OutOfSight();
            return false;
        }
        gtk_widget_queue_draw_area(GTK_WIDGET(window_), 0, 0, 1, 1);
        return true;
    });
}
// The click that is on its way when the question appears was meant for something else. Its first
// second is counted by the pictures of the window, of which there are none out of sight.
void AccountPane::AllowWhenSeen(GtkWidget* button) {
    gtk_widget_set_sensitive(button, seen_for_ >= kAskFor);
    if (seen_for_ >= kAskFor) return;
    struct Eye { AccountPane* pane; std::shared_ptr<std::atomic<bool>> gone; gint64 last = 0; };
    gtk_widget_add_tick_callback(button, +[](GtkWidget* button, GdkFrameClock* clock, gpointer data) -> gboolean {
        auto& eye = *static_cast<Eye*>(data);
        if (eye.gone->load()) return G_SOURCE_REMOVE;
        const auto now = gdk_frame_clock_get_frame_time(clock);
        if (eye.last && !eye.pane->is_minimised_) eye.pane->seen_for_ += std::min(now - eye.last, kLongestFrame);
        eye.last = now;
        if (eye.pane->seen_for_ < kAskFor) return G_SOURCE_CONTINUE;
        gtk_widget_set_sensitive(button, TRUE);
        return G_SOURCE_REMOVE;
    }, new Eye{this, gone_}, +[](gpointer data) { delete static_cast<Eye*>(data); });
}

void AccountPane::DrawDevices() {
    if (devices_.at("problem").is_string()) Add(box_, Card("", String(devices_, "problem"), true));
    if (const auto waiting = String(devices_, "waiting"); !waiting.empty()) Add(box_, Card("", waiting, false));
    Add(box_, Heading("这台电脑"));
    const auto name = String(devices_, "name");
    Add(box_, Entry(name.empty() ? g_get_host_name() : name, "", "其他设备上显示的名称", {Action("改名…", [this] { Rename(); })}));
    Add(box_, Heading("配对"));
    for (const auto& device : devices_.at("devices"))
        Add(box_, Entry(String(device, "name"), String(device, "statusText"), "", {Action("移除…", [this, device] { Remove(device); })}));
    DrawPairing();
    if (const auto& others = devices_.at("unpaired"); !others.empty()) {
        Add(box_, Heading("账号里的其他设备"));
        for (const auto& device : others) Add(box_, Entry(String(device, "name"), String(device, "statusText"), ""));
    }
    if (const auto& transfers = devices_.at("transfers"); !transfers.empty()) {
        Add(box_, Heading("最近发出"));
        for (std::size_t i = 0; i < std::min<std::size_t>(transfers.size(), 5); ++i)
            Add(box_, Entry(When(transfers[i].at("createdAt")), String(transfers[i], "stateText"), ""));
    }
    Add(box_, Heading("传文字"));
    Add(box_, Entry("文字怎样保护", "", "", {Button("查看说明…", [this] { Tell(window_, "文字怎样保护", String(words_, "protection")); })}));
}
void AccountPane::DrawPairing() {
    const auto& pairing = devices_.at("pairing");
    const std::string state = pairing.at("state"), name = String(pairing, "name");
    const bool can_send = devices_.at("canSend") == true;
    if (state != "asking") seen_for_ = 0;
    if (state != "showing" && state != "asking") is_void_ = false;
    const auto start = [&](const char* title) { return Action(title, [this] { Ask("showCode", Json::object()); }, can_send); };
    const auto close = [&](const char* title) { return Button(title, [this] { Ask("closePairing", Json::object()); }); };
    if (state == "idle") {
        Add(box_, Entry("配对手机", can_send ? "" : String(words_, "membersOnly"), "", {start("显示二维码…")}));
    } else if (state == "showing") {
        auto* code = PairingCode(pairing.at("code"), pairing.at("until"));
        Add(box_, code);
        WatchSight(code);
    } else if (state == "asking") {
        auto* allow = Button("允许", [this] { Ask("allowPairing", Json::object()); });
        AllowWhenSeen(allow);
        WatchSight(allow);
        Add(box_, Card(String(pairing, "question"), String(words_, "pairingConsequences"), false,
                       {Button("不允许", [this] { Ask("declinePairing", Json::object()); }), allow}));
    } else if (state == "confirming") {
        Add(box_, Card("正在和“" + name + "”配对…", "已允许，正在等手机确认。请让手机上的犀术IME 保持打开。", false, {close("关闭")}));
    } else if (state == "paired") {
        Add(box_, Card("已和“" + name + "”配对", "", false, {close("好")}));
    } else if (state == "failed") {
        Add(box_, Card("没有配对", String(pairing, "failure"), true, {close("关闭"), start("重新配对")}));
    }
}
GtkWidget* AccountPane::PairingCode(const std::string& code, double until) {
    auto* card = Class(Row(16), "panel");
    gtk_widget_set_size_request(card, 650, -1);
    Add(card, Picture(code));
    auto* words = Column(10);
    Add(words, Label("用手机扫描", "name"));
    Add(words, Text(String(words_, "pairingSteps"), "gateway-detail"));
    auto* row = Row(12);
    Add(row, Button("取消", [this] { Ask("closePairing", Json::object()); }));
    auto* left = Label("", "caption");
    Every(left, 1000, [until](GtkWidget* label) {
        const int seconds = std::max(0, static_cast<int>(std::ceil(until - Now())));
        char text[32];
        std::snprintf(text, sizeof text, "还有 %d:%02d", seconds / 60, seconds % 60);
        gtk_label_set_text(GTK_LABEL(label), text);
        return seconds > 0;
    });
    Add(row, left);
    Add(words, row);
    Add(card, words, true);
    return card;
}
void AccountPane::Rename() {
    const auto name = String(devices_, "name");
    auto* dialog = Question(window_, "这台电脑的名称", "你的其他设备上会显示这个名称。");
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), "取消", GTK_RESPONSE_CANCEL, "保存", GTK_RESPONSE_ACCEPT, nullptr);
    auto* entry = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(entry), name.c_str());
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    atk_object_set_name(gtk_widget_get_accessible(entry), "名称");
    gtk_container_add(GTK_CONTAINER(gtk_message_dialog_get_message_area(GTK_MESSAGE_DIALOG(dialog))), entry);
    gtk_widget_show(entry);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
    Answer(dialog, [this, gone = gone_, dialog, entry, name](int response) {
        auto* typed = g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(entry))));
        const std::string wanted = typed;
        g_free(typed);
        gtk_widget_destroy(dialog);
        if (response != GTK_RESPONSE_ACCEPT || gone->load() || wanted.empty() || wanted == name) return;
        Ask("rename", {{"name", wanted}});
    });
    gtk_widget_grab_focus(entry);
}
void AccountPane::Remove(const Json& device) {
    Confirm(window_, "移除“" + String(device, "name") + "”？", String(device, "removal"), "移除", [this, gone = gone_, id = String(device, "id")] {
        if (!gone->load()) Ask("remove", {{"device", id}});
    });
}

void AccountPane::DrawSync() {
    const auto& sync = devices_.at("sync");
    const std::string state = sync.at("state"), text = String(sync, "text");
    const bool is_waiting = state == "waitingForKey", can_sync = devices_.at("canSync") == true;
    const bool is_on = state != "off";
    // Until the time is right no key can come, whatever the other devices do, and a reset would
    // only throw away what they have synced.
    const bool is_clock = devices_.at("clockProblem") == true;
    if (is_clock) Add(box_, Card("", String(devices_, "problem"), true));
    Add(box_, Heading("设置同步"));
    std::string value;
    if (!is_on) value = String(words_, can_sync ? "syncNote" : "membersOnly");
    else if (state == "working") value = text;
    else if (state == "upToDate") value = text + " · " + When(sync.at("at"));
    // It stays where the user put it until it is done.
    const bool is_shown_on = wanted_sync_.is_boolean() ? wanted_sync_ == true : is_on;
    auto* toggle = CompactSwitch("在我的设备之间同步设置", [this, is_on] {
        wanted_sync_ = !is_on;
        Ask("setSync", {{"on", !is_on}});
    }, is_shown_on);
    gtk_widget_set_sensitive(toggle, !working_ && state_.at("busy") == false && (is_on || can_sync));
    Add(box_, Entry("在我的设备之间同步设置", value, "", {toggle}));
    if ((is_waiting && !is_clock) || state == "failed") {
        auto* reset = is_waiting || sync.at("needsReset") == true ? Action("重置同步…", [this] { ResetSync(); }, can_sync) : nullptr;
        Add(box_, reset ? Card("", text, !is_waiting, {reset}) : Card("", text, !is_waiting));
    }
    Add(box_, Heading("会同步的设置"));
    for (const auto& group : words_.at("syncGroups")) Add(box_, Entry(String(group, "title"), String(group, "text"), ""));
    Add(box_, Heading("服务器上的设置"));
    Add(box_, Entry("怎样同步和保护", "", "", {Button("查看说明…", [this] { Tell(window_, "怎样同步和保护", String(words_, "syncExplanation")); })}));
    Add(box_, Entry("清空服务器上的设置", "", "", {Action("清空…", [this] { ClearSync(); })}));
}
void AccountPane::ResetSync() {
    Confirm(window_, "重置同步？", String(words_, "resetConsequences"), "重置同步", [this, gone = gone_] {
        if (!gone->load()) Ask("resetSync", Json::object());
    });
}
void AccountPane::ClearSync() {
    Confirm(window_, "清空服务器上的设置？", String(words_, "clearConsequences"), "清空", [this, gone = gone_] {
        if (gone->load()) return;
        Ask("clearSync", Json::object(), [this](const Reply& reply, const std::string& error) {
            if (reply.ok) Tell(window_, "已清空服务器上的设置", "");
            else Tell(window_, "没有清空", error.empty() ? kLater : error);
        });
    });
}
} // namespace rimes::account
