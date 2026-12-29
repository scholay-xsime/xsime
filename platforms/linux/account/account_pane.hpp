#pragma once
// 设置 → 账号, as on the Mac (AccountPageContent and MacAccountActions). It draws what
// rimes-account says and asks it for everything else; no call is made on the drawing thread.
#include "account_client.hpp"
#include <gtk/gtk.h>

namespace rimes::account {
class AccountPane {
public:
    struct Host {
        std::function<bool()> uses_built_in; // whether text features ask 犀术AI now
        std::function<void()> use_built_in;
        std::function<void()> changed;       // the Provider list may be another one now
    };
    // With `rendering` nothing is asked for: Show is given what there is to draw.
    AccountPane(GtkWindow* window, Host host, bool rendering);
    ~AccountPane();
    GtkWidget* Widget() const { return box_; }
    void Show(const Json& message);
    void Redraw();
    void Draw();

private:
    using Done = std::function<void(const Reply&, const std::string& error)>;
    void Follow();
    void Ask(const std::string& name, Json arguments, Done done = {});
    void SignIn();
    void Retry();
    void SignOut();
    void DeleteAccount();
    void DeleteWithPassword();
    void DeleteOnSite();
    void ForgetConversations();
    void ReportAnswer();
    void OpenPage(const std::string& page);
    GtkWidget* Action(const std::string& title, std::function<void()> work, bool enabled = true);
    void DrawSignedOut();
    void DrawSignedIn();
    void DrawBuiltInAI();

    GtkWindow* const window_;
    const Host host_;
    const bool rendering_;
    GtkWidget* const box_;
    Json state_, words_, wanted_improvement_;
    std::string trouble_; // rimes-account itself could not be reached
    int working_ = 0;
    bool has_provider_problem_ = false, was_used_ = false, will_draw_ = false;
    std::shared_ptr<std::atomic<bool>> gone_ = std::make_shared<std::atomic<bool>>(false);
};
} // namespace rimes::account
