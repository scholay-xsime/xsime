#pragma once
#include <gtk/gtk.h>
#include <optional>
#include <string>

namespace rimes::capsule::cloud {
// The questions of the Capsule window and of the settings page.
class Dialogs {
public:
    explicit Dialogs(GtkWindow* parent) : parent_(parent) {}
    ~Dialogs() { Close(); }
    Dialogs(const Dialogs&) = delete;
    Dialogs& operator=(const Dialogs&) = delete;

    std::optional<std::string> ChooseFolder();
    enum class Manage { Cancel, Change, Off };
    Manage AskManage();
    bool ConfirmOff();
    void ShowError(const std::string& title, const std::string& detail); // does not wait
    void Close(); // the screen was locked or the window went away

private:
    int Run(GtkWidget* dialog);
    GtkWindow* parent_;
    GtkWidget *asking_ = nullptr, *error_ = nullptr;
};
} // namespace rimes::capsule::cloud
