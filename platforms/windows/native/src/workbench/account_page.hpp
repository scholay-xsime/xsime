#pragma once
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../ui/settings_layout.hpp"
#include "account_service.hpp"

// 设置 > 账号. What it says comes as data from `AccountItems`, which tests read without a window.
namespace rimes::windows::workbench {

enum class AccountCommand {
  kSignIn, kCancelSignIn, kRetry, kManage, kPrivacy, kUseServiceAi, kImprove,
  kForgetConversations, kReport, kSignOut, kDeleteAccount, kCount
};

struct AccountItem {
  enum class Kind { kHeading, kRow, kCard };
  struct Button {
    AccountCommand command = AccountCommand::kSignIn;
    std::string title;
    bool enabled = true;
    friend bool operator==(const Button&, const Button&) = default;
  };
  Kind kind = Kind::kRow;
  std::string title, text;
  std::string detail;  // shown while the pointer rests on the row
  bool problem = false;
  std::optional<Button> link;
  std::vector<Button> buttons;
  std::optional<bool> on;  // a switch, moved by the one button
  friend bool operator==(const AccountItem&, const AccountItem&) = default;
};
std::vector<AccountItem> AccountItems(const AccountView& view, xsime::service::WallTime now);

struct AccountPageActions {
  std::function<AccountView()> view;  // nothing: this program has no account
  std::function<void()> shown, sign_in, cancel_sign_in, retry, sign_out, confirm_deleted, forget_conversations, use_service_ai;
  std::function<void(std::string password)> delete_account;
  std::function<void(bool)> improve;
  std::function<std::vector<AccountOutcome>()> outcomes;
  std::function<bool(const std::string& address)> open;
  // How the user is asked and told. The page brings its own.
  std::function<bool(HWND, const std::string& title, const std::string& text)> ask;
  std::function<void(HWND, const std::string& title, const std::string& text)> tell;
};

class AccountPage {
 public:
  AccountPage(HWND parent, AccountPageActions actions);
  ~AccountPage();
  void Layout(bool shown, const ui::DipRect& body, unsigned dpi, ui::ThemeId theme);
  void Refresh();  // on the window's thread; costs nothing while nothing changed
  bool Owns(HWND window) const;
  HWND window() const;
  static int ControlId(AccountCommand command) { return 7300 + static_cast<int>(command); }

 private:
  struct Impl;
  std::shared_ptr<Impl> impl_;
};
}  // namespace rimes::windows::workbench
