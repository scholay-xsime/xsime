#include "cloud_dialogs.hpp"
#include "cloud_status.hpp"

namespace rimes::capsule::cloud {
namespace {
GtkWidget* Question(GtkWindow* parent, GtkMessageType type, const std::string& title, const std::string& detail) {
    auto* dialog = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, type, GTK_BUTTONS_NONE, "%s", title.c_str());
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", detail.c_str());
    return dialog;
}
} // namespace

int Dialogs::Run(GtkWidget* dialog) {
    asking_ = dialog;
    const int response = gtk_dialog_run(GTK_DIALOG(dialog));
    asking_ = nullptr;
    return response;
}
std::optional<std::string> Dialogs::ChooseFolder() {
    if (asking_) return std::nullopt;
    auto* dialog = gtk_file_chooser_dialog_new("选择 Capsule 云端同步文件夹", parent_,
        GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, "取消", GTK_RESPONSE_CANCEL, "使用此文件夹", GTK_RESPONSE_ACCEPT, nullptr);
    auto* chooser = GTK_FILE_CHOOSER(dialog);
    gtk_file_chooser_set_local_only(chooser, TRUE);
    gtk_file_chooser_set_create_folders(chooser, TRUE);
    gtk_file_chooser_set_current_folder(chooser, g_get_home_dir());
    auto* message = gtk_label_new(ChooserMessage().c_str());
    gtk_label_set_line_wrap(GTK_LABEL(message), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(message), 72);
    gtk_label_set_xalign(GTK_LABEL(message), 0);
    gtk_widget_show(message);
    gtk_file_chooser_set_extra_widget(chooser, message);
    std::optional<std::string> folder;
    if (Run(dialog) == GTK_RESPONSE_ACCEPT) {
        if (auto* path = gtk_file_chooser_get_filename(chooser)) {
            folder = path;
            g_free(path);
        }
    }
    gtk_widget_destroy(dialog);
    return folder;
}
Dialogs::Manage Dialogs::AskManage() {
    if (asking_) return Manage::Cancel;
    auto* dialog = Question(parent_, GTK_MESSAGE_QUESTION, "管理 Capsule 云端同步",
        "关闭只会停止自动同步，不会删除本机或云端文件夹中的内容。密码、Skills 路径与主密钥始终保留在本机。");
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), "取消", GTK_RESPONSE_CANCEL, "关闭同步", 1, "更换文件夹…", 2, nullptr);
    const int response = Run(dialog);
    gtk_widget_destroy(dialog);
    return response == 2 ? Manage::Change : response == 1 ? Manage::Off : Manage::Cancel;
}
bool Dialogs::ConfirmOff() {
    if (asking_) return false;
    auto* dialog = Question(parent_, GTK_MESSAGE_QUESTION, "停用 Capsule 云端自动同步？",
        "这只会移除本机同步配置，不会删除本机或云端文件夹中的内容。");
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), "取消", GTK_RESPONSE_CANCEL, "停用同步", GTK_RESPONSE_ACCEPT, nullptr);
    const bool confirmed = Run(dialog) == GTK_RESPONSE_ACCEPT;
    gtk_widget_destroy(dialog);
    return confirmed;
}
void Dialogs::ShowError(const std::string& title, const std::string& detail) {
    if (error_) gtk_widget_destroy(error_);
    error_ = Question(parent_, GTK_MESSAGE_WARNING, title, detail);
    gtk_dialog_add_button(GTK_DIALOG(error_), "好", GTK_RESPONSE_ACCEPT);
    g_signal_connect(error_, "destroy", G_CALLBACK(gtk_widget_destroyed), &error_);
    g_signal_connect(error_, "response", G_CALLBACK(gtk_widget_destroy), nullptr);
    gtk_widget_show_all(error_);
}
void Dialogs::Close() {
    if (error_) gtk_widget_destroy(error_);
    if (asking_) gtk_dialog_response(GTK_DIALOG(asking_), GTK_RESPONSE_CANCEL);
}
} // namespace rimes::capsule::cloud
