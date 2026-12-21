#pragma once
#include "mail_service.hpp"
#include <filesystem>
#include <functional>
#include <gtk/gtk.h>
#include <memory>
#include <nlohmann/json.hpp>

namespace rimes::mailbox {

struct MailWorkspaceOptions {
    std::filesystem::path root;  // defaults to <user root>/mail
    bool offline = false;        // fixtures: no network, no Secret Service
    std::shared_ptr<rimes::mail::SecretStore> secrets;
    rimes::mail::TransportFactory transports;
};

/// Mailbox 「邮箱」: one list over every IMAP account's INBOX, a plain-text reader,
/// compose/reply over SMTP, and account setup. Network work runs off the UI thread;
/// content reaches Buffer only through the explicit 「加入 Buffer」 action.
class MailWorkspace {
  public:
    using Options = MailWorkspaceOptions;
    MailWorkspace(GtkWindow* parent, const nlohmann::json& metrics, std::function<void()> changed, Options options = {});
    ~MailWorkspace();
    GtkWidget* Widget() const;
    void SetEnabled(bool enabled);
    /// The module became visible: refresh accounts whose last sync is stale.
    void Activate();
    int UnreadCount() const;
    /// Test hooks.
    void Select(const std::string& message_id);
    void ShowCompose(bool reply, bool reply_all);
    void ShowSetup();
    nlohmann::json Inspect() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rimes::mailbox
