#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "../../../../../Shared/ServiceCore/user_service.hpp"
#include "provider.hpp"

// The user's account at xsime.com and 犀术AI, for the one Broker that has the settings window.
// Shared/ServiceCore does the work. Here it gets its place on this computer and its threads:
// nothing in this file makes a caller wait except `Generate`, which runs on the worker that
// asks a text AI. Nobody who never opened the page has a folder, a thread or a request for it.
namespace rimes::windows::workbench {

enum class AccountAction { kNone, kSignIn, kRetry, kSignOut, kDeleteAccount, kConfirmDeleted, kImprove, kForgetConversations };

// What the page draws from.
struct AccountView {
  // The place for the sign-in cannot be opened. Typing and everything else go on without it.
  bool failed = false;
  xsime::service::ServiceAccountState state;
  std::optional<xsime::service::ServiceMembership> membership;
  std::string host, account_page, privacy_page;
  // What the user asked for and is under way, and for `kImprove` what they want.
  AccountAction action = AccountAction::kNone;
  bool wanted = false;
  // Whether text plug-ins ask 犀术AI now. Whoever draws the page fills it in.
  bool uses_service_ai = false;
};

// How something the user asked for in a question went, to be said where they asked.
struct AccountOutcome {
  AccountAction action = AccountAction::kNone;
  bool wanted = false, done = false;
  std::string message;  // Why not. Empty when the page says it already.
};

class AccountService {
 public:
  struct Parts {
    // The user's own folder for this alone. That it exists says the account was used here.
    std::filesystem::path folder;
    // Everything else ServiceCore needs. Runs on a worker, once.
    std::function<xsime::service::UserServiceParts(const std::filesystem::path&)> make;
    // Shows an address in the system's browser and says whether that could be done.
    std::function<bool(const std::string&)> open;
  };
  static std::filesystem::path SystemFolder();
  // WinHTTP, DPAPI and the user's browser.
  static Parts SystemParts(std::filesystem::path folder);

  explicit AccountService(Parts parts);
  ~AccountService();
  AccountService(const AccountService&) = delete;
  AccountService& operator=(const AccountService&) = delete;

  // Goes on with a sign-in from before. Does nothing where there never was one.
  void Resume();
  // The page has come into view.
  void Show();
  AccountView View() const;
  // Something in `View` or an outcome is new. On a thread of this class: hand it on. One handler.
  void Observe(std::function<void()> handler);
  // Hears what the service offers as its AI, once it has been asked: an address, or nothing.
  // On a worker, one call at a time, and once for every change.
  void ObserveOffer(std::function<void(const std::optional<std::string>&)> handler);

  // One thing at a time: false while another is under way.
  bool SignIn();
  void CancelSignIn();
  // The address the browser came back with. True when a sign-in was waiting for one.
  bool Answer(const std::string& address);
  bool Retry();
  bool SignOut();
  bool DeleteAccount(std::string password);
  bool ConfirmDeleted();
  bool Improve(bool agree);
  bool ForgetConversations();
  std::vector<AccountOutcome> TakeOutcomes();
  bool OpenInBrowser(const std::string& address) const { return parts_.open && parts_.open(address); }

  // Whether 犀术AI can be asked, as a sentence for the user when it cannot.
  std::string Unavailable() const;
  // A text AI like the others: see `GenerateText`. Blocks until the answer is whole.
  bool Generate(const Settings& config, const Generation& job,
                const std::function<bool(const std::string&)>& chunk,
                const std::function<bool()>& cancelled, std::string* error);

  // Gives up what is under way and waits for it, also when another thread does it already.
  // Not from a handler.
  void Close();

 private:
  std::shared_ptr<xsime::service::UserService> User();  // makes it; blocks; nothing when it cannot be
  std::shared_ptr<xsime::service::UserService> Existing() const;
  bool Work(std::function<void()> work);
  bool Do(AccountAction action, bool wanted, std::function<void(xsime::service::UserService&)> work);
  void Changed();
  void Tell();

  const Parts parts_;
  xsime::service::SignInPage sign_in_;
  std::mutex ending_, making_;
  mutable std::mutex mutex_;
  std::shared_ptr<xsime::service::UserService> user_;
  bool failed_ = false, closing_ = false, showing_ = false;
  AccountAction action_ = AccountAction::kNone;
  bool wanted_ = false;
  std::deque<AccountOutcome> outcomes_;
  std::function<void()> handler_;
  std::function<void(const std::optional<std::string>&)> offer_handler_;
  bool offer_known_ = false, telling_ = false;
  std::optional<std::string> offer_;
  struct Worker { std::thread thread; std::atomic_bool done = false; };
  std::list<Worker> workers_;
};
}  // namespace rimes::windows::workbench
