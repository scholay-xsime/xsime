#pragma once
#include "cloud_dialogs.hpp"
#include "cloud_status.hpp"
#include <functional>
#include <memory>

namespace rimes::capsule::cloud {
// 「云端自动同步」 on the Capsule settings page. The input method owns the
// sync; this page asks it over D-Bus and shows what it answers.
class SettingsSection {
public:
    using Say = std::function<void(const std::string&)>;
    SettingsSection(GtkWindow* window, Say say, bool rendering);
    ~SettingsSection();
    GtkWidget* Widget() const { return box_; }
    void Refresh();
    void Show(const SyncStatus& status);

private:
    void Ask(const Json& request);
    void Choose();
    void Receive(const Json& reply, bool own);
    Say say_;
    bool rendering_;
    Dialogs dialogs_;
    GtkWidget *box_, *badge_, *detail_, *sync_, *choose_, *off_;
    GCancellable* cancel_ = g_cancellable_new();
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    SyncStatus status_;
    std::optional<std::uint64_t> waiting_; // the last answer before our folder
};
} // namespace rimes::capsule::cloud
