#pragma once
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../ui/settings_layout.hpp"
#include "account_service.hpp"

// 设置 > 账号, 我的设备 and 设置同步. What they say comes as data from `AccountItems`, which tests read without a window.
namespace rimes::windows::workbench {

enum class AccountCommand {
  kSignIn, kCancelSignIn, kRetry, kManage, kPrivacy, kUseServiceAi, kImprove,
  kForgetConversations, kReport, kSignOut, kDeleteAccount,
  kRename, kRemoveDevice, kShowCode, kClosePairing, kAllowPairing, kDeclinePairing, kProtection,
  kSetSync, kExplainSync, kResetSync, kClearSync, kSetClipboard, kCount
};
enum class AccountTab { kAccount, kDevices, kSync };

struct AccountItem {
  enum class Kind { kHeading, kRow, kCard, kCode };
  struct Button {
    AccountCommand command = AccountCommand::kSignIn;
    std::string title;
    bool enabled = true;
    std::string target;  // the device it is about, where there is one button for each
    friend bool operator==(const Button&, const Button&) = default;
  };
  Kind kind = Kind::kRow;
  std::string title, text;
  std::string detail;  // shown while the pointer rests on the row
  bool problem = false;
  std::optional<Button> link;
  std::vector<Button> buttons;
  std::optional<bool> on;  // a switch, moved by the one button
  std::string code, countdown;  // what a phone scans, and for how long
  friend bool operator==(const AccountItem&, const AccountItem&) = default;
};
std::vector<AccountItem> AccountItems(const AccountView& view, xsime::service::WallTime now, AccountTab tab = AccountTab::kAccount);

struct AccountPageActions {
  std::function<AccountView()> view;  // nothing: this program has no account
  std::function<void()> shown, sign_in, cancel_sign_in, retry, sign_out, confirm_deleted, forget_conversations, use_service_ai;
  std::function<void(std::string password)> delete_account;
  std::function<void(bool)> improve;
  std::function<void()> devices_shown, devices_hidden, show_code, close_pairing, allow_pairing, decline_pairing, reset_sync, clear_sync;
  std::function<void(std::string name)> rename;
  std::function<void(xsime::service::DeviceId)> remove_device;
  std::function<void(bool)> set_sync;
  std::function<void(bool)> set_clipboard;  // whether phones may fetch this computer's clipboard
  std::function<std::vector<AccountOutcome>()> outcomes;
  std::function<bool(const std::string& address)> open;
  std::function<bool()> locked;  // whether the screen is; not set: never
  // How the user is asked and told. The page brings its own.
  std::function<bool(HWND, const std::string& title, const std::string& text)> ask;
  std::function<void(HWND, const std::string& title, const std::string& text)> tell;
};

class AccountPage {
 public:
  AccountPage(HWND parent, AccountPageActions actions);
  ~AccountPage();
  void Layout(bool shown, int tab, const ui::DipRect& body, unsigned dpi, ui::ThemeId theme);
  void Refresh();  // on the window's thread; costs nothing while nothing changed
  bool Owns(HWND window) const;
  HWND window() const;
  static int ControlId(AccountCommand command) { return 7300 + static_cast<int>(command); }

 private:
  struct Impl;
  std::shared_ptr<Impl> impl_;
};
}  // namespace rimes::windows::workbench
