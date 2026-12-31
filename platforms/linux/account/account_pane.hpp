#pragma once
// 设置 → 账号, 我的设备 and 设置同步, as on the Mac (AccountPageContent and MacAccountActions). It draws what
// rimes-account says and asks it for everything else; no call is made on the drawing thread.
#include "account_client.hpp"
#include "built_in_ai.hpp"
#include <gtk/gtk.h>
#include <vector>

namespace rimes::account {
class AccountPane {
public:
    enum class Page { Account, Devices, Sync };
    static Page PageNamed(const std::string& name);
    struct Host {
        std::function<runtime::BuiltInAIUse()> use; // what the Buffer does with 犀术AI now
        std::function<void()> use_built_in, open_plugins;
        std::function<void()> changed;       // the Provider list may be another one now
    };
    // With `rendering` nothing is asked for: Show is given what there is to draw.
    AccountPane(GtkWindow* window, Page page, Host host, bool rendering);
    ~AccountPane();
    GtkWidget* Widget() const { return box_; }
    Page Shown() const { return page_; }
    // The page is not to be seen any more: a code for a phone, or the question about one, is void at once.
    void OutOfSight();
    void Show(const Json& message);
    void Redraw();
    void Draw();

private:
    using Done = std::function<void(const Reply&, const std::string& error)>;
    void Follow();
    void Refresh();
    void Ask(const std::string& name, Json arguments, Done done = {});
    void SignIn();
    void Retry();
    void SignOut();
    void DeleteAccount();
    void DeleteWithPassword();
    void DeleteOnSite();
    void ChangeServer();
    void DrawServer();
    void ForgetConversations();
    void ReportAnswer();
    void OpenPage(const std::string& page);
    GtkWidget* Action(const std::string& title, std::function<void()> work, bool enabled = true);
    void DrawSignedOut();
    void DrawSignedIn();
    void DrawAccount();
    void DrawBuiltInAI();
    // The two pages of the devices, in device_pages.cpp.
    void DrawDevices();
    void DrawPairing();
    GtkWidget* PairingCode(const std::string& code, double until);
    void DrawSync();
    void Rename();
    void Remove(const Json& device);
    void ResetSync();
    void ClearSync();

    GtkWindow* const window_;
    const Page page_;
    const Host host_;
    const bool rendering_;
    GtkWidget* const box_;
    Json state_, devices_, words_, wanted_improvement_, wanted_sync_;
    void WatchSight(GtkWidget* pairing);
    void AllowWhenSeen(GtkWidget* button);
    std::vector<gulong> handlers_; // of the window
    bool is_minimised_ = false, is_void_ = false; // the window, and the code that was on the page
    int undrawn_ = 0;       // how often the window should have been drawn since it was
    gint64 seen_for_ = 0;   // for how long the user can have seen the question about a phone, µs
    std::string trouble_; // rimes-account itself could not be reached
    int working_ = 0;
    bool has_provider_problem_ = false, will_draw_ = false;
    runtime::BuiltInAIUse use_ = runtime::BuiltInAIUse::NoPlugin; // as drawn
    std::shared_ptr<std::atomic<bool>> gone_ = std::make_shared<std::atomic<bool>>(false);
};
} // namespace rimes::account
