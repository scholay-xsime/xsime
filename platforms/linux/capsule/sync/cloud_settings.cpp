#include "cloud_settings.hpp"
#include "desktop.hpp"
#include "launcher_client.hpp"

namespace rimes::capsule::cloud {
using namespace rimes::desktop;
namespace {
GtkWidget* Text(const std::string& text, const char* style) {
    auto* label = Label(text, style);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_NONE);
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 1);
    gtk_widget_set_hexpand(label, TRUE);
    return label;
}
} // namespace

SettingsSection::SettingsSection(GtkWindow* window, Say say, bool rendering)
    : say_(std::move(say)), rendering_(rendering), dialogs_(window), box_(Column(8)) {
    Add(box_, Label("云端自动同步", "section"));
    auto* row = Row(12);
    auto* words = Column(2);
    Add(words, Label("同步状态", "name"));
    Add(words, Label("选择一个云盘中的文件夹，并自动同步普通条目与媒体。", "caption"));
    Add(row, words, true);
    badge_ = Label("", "name");
    gtk_widget_set_valign(badge_, GTK_ALIGN_CENTER);
    atk_object_set_name(gtk_widget_get_accessible(badge_), "Capsule 云端同步状态");
    Add(row, badge_);
    Add(box_, row);
    detail_ = Text("", "caption");
    Add(box_, detail_);
    Add(box_, Text(Providers(), "caption"));
    auto* actions = Row(8);
    sync_ = Button("立即同步", [this] {
        say_("正在同步 Capsule…");
        Ask({{"op", "now"}});
    });
    choose_ = Button("选择云端文件夹…", [this] { Choose(); });
    off_ = Button("停用自动同步", [this] {
        const auto life = alive_;
        if (!dialogs_.ConfirmOff() || !*life) return;
        say_("已停用 Capsule 云端自动同步");
        Ask({{"op", "off"}});
    });
    for (auto* button : {sync_, choose_, off_}) {
        gtk_widget_show_all(button);
        gtk_widget_set_no_show_all(button, TRUE);
        Add(actions, button);
    }
    Add(box_, actions);
    Show(status_);
    Refresh();
}
SettingsSection::~SettingsSection() {
    *alive_ = false;
    g_cancellable_cancel(cancel_);
    g_object_unref(cancel_);
}
void SettingsSection::Choose() {
    const auto life = alive_;
    const auto folder = dialogs_.ChooseFolder();
    if (!folder || !*life) return;
    say_("正在配置 Capsule 云端同步…");
    waiting_ = status_.request;
    Ask({{"op", "folder"}, {"path", *folder}});
}
void SettingsSection::Refresh() { Ask({{"op", "status"}}); }
void SettingsSection::Ask(const Json& request) {
    if (rendering_) return;
    const bool own = request.at("op") != "status";
    LauncherCall("CapsuleSync", request.dump(-1, ' ', false, Json::error_handler_t::replace), cancel_,
        [this, life = alive_, own](const Json& reply) {
            if (*life) Receive(reply, own);
        });
}
void SettingsSection::Receive(const Json& reply, bool own) {
    const auto status = reply.contains("sync") ? DecodeStatus(reply["sync"]) : std::nullopt;
    if (!status) {
        // No input method, or a locked session: nothing here can work now.
        const auto message = reply.value("message", "无法连接 XSIME。请启动 Fcitx5 后重试。");
        for (auto* button : {sync_, choose_, off_}) gtk_widget_set_sensitive(button, FALSE);
        gtk_label_set_text(GTK_LABEL(badge_), "不可用");
        gtk_label_set_text(GTK_LABEL(detail_), message.c_str());
        if (own) say_(message);
        waiting_.reset();
        return;
    }
    Show(*status);
    if (!waiting_ || status->request <= *waiting_) return;
    waiting_.reset();
    if (status->error.empty()) {
        say_("已启用 Capsule 云端自动同步");
    } else {
        say_(status->error);
        dialogs_.ShowError("Capsule 云端同步配置失败", status->error);
    }
}
void SettingsSection::Show(const SyncStatus& status) {
    status_ = status;
    gtk_label_set_text(GTK_LABEL(badge_), BadgeText(status).c_str());
    gtk_label_set_text(GTK_LABEL(detail_), DetailText(status).c_str());
    gtk_button_set_label(GTK_BUTTON(choose_), status.configured ? "更换文件夹…" : "选择云端文件夹…");
    gtk_button_set_label(GTK_BUTTON(sync_), status.Busy() ? "正在同步…" : "立即同步");
    gtk_widget_set_visible(sync_, status.configured);
    gtk_widget_set_visible(off_, status.configured);
    gtk_widget_set_sensitive(sync_, status.CanSync());
    gtk_widget_set_sensitive(choose_, !status.Busy());
    gtk_widget_set_sensitive(off_, status.configured);
}
} // namespace rimes::capsule::cloud
