#pragma once
#include <windows.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#include "../ui/theme.hpp"
#include "../workbench/provider.hpp"

namespace rimes::mail {
class SecretStore;
class Transport;
}  // namespace rimes::mail

namespace rimes::windows::peripherals {

// Mailbox 「邮箱」: one list over every IMAP account's INBOX, a plain-text
// reader, compose/reply over SMTP and account setup. Network work runs on
// worker threads and is posted back to this window. Mail content reaches
// Buffer only through the explicit 「加入 Buffer」 action.
class MailView {
 public:
  struct Callbacks {
    std::function<bool(const std::string&)> stage;  // explicit 加入 Buffer
    std::function<bool(const std::string&)> copy;   // 复制
    std::function<void()> changed;                  // unread count changed
  };
  struct Options {
    std::filesystem::path root;
    // Defaults: Credential Manager and SChannel. Tests inject fakes.
    std::shared_ptr<rimes::mail::SecretStore> secrets;
    std::function<std::unique_ptr<rimes::mail::Transport>()> transports;
    bool offline = false;  // no network, no Credential Manager
  };
  MailView(HWND parent, int id, Options, Callbacks);
  ~MailView();
  MailView(const MailView&) = delete;
  MailView& operator=(const MailView&) = delete;

  HWND Handle() const;
  void Theme(ui::ThemeId, unsigned dpi, HFONT font);
  void SetEnabled(bool);
  // The module became visible: refresh stale accounts and keep refreshing
  // every 300 seconds while visible.
  void Activate();
  // Session lock: forget the displayed message text.
  void Protect();
  int UnreadCount() const;
  // Escape: compose/setup return to the reader. False when nothing to undo.
  bool Back();
  bool Key(MSG*);

  // Test hooks.
  void Reload();
  void Select(const std::string& message_id);
  void ShowCompose(bool reply, bool reply_all);
  void ShowSetup();
  core::Json Inspect() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace rimes::windows::peripherals
