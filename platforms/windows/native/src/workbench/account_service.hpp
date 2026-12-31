#pragma once
#include <atomic>
#include <chrono>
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

// The user's account at xsime.com, 犀术AI and the user's own devices, for the one Broker that
// has the settings window.
// Shared/ServiceCore does the work. Here it gets its place on this computer and its threads:
// nothing in this file makes a caller wait except `Generate`, which runs on the worker that
// asks a text AI. Nobody who never opened the page has a folder, a thread or a request for it.
namespace rimes::windows::workbench {

enum class AccountAction {
  kNone, kSignIn, kRetry, kSignOut, kDeleteAccount, kConfirmDeleted, kImprove, kForgetConversations,
  kPair, kRename, kRemoveDevice, kSetSync, kResetSync, kClearSync, kUseServer
};

// Whether an address may be handed to the system's browser: a page of the web over HTTPS, or
// over plain HTTP only on this computer and the user's own network, where a server of the
// user's own may be. The shell would run anything else.
bool MayOpenInBrowser(const std::string& address);

// What the page draws from.
struct AccountView {
  // The place for the sign-in cannot be opened. Typing and everything else go on without it.
  bool failed = false;
  xsime::service::ServiceAccountState state;
  std::optional<xsime::service::ServiceMembership> membership;
  std::string host, account_page, privacy_page;
  xsime::service::DeviceLinkState devices;
  // What the user asked for and is under way, and for a switch what they want.
  AccountAction action = AccountAction::kNone;
  bool wanted = false;
  // Whether text plug-ins ask 犀术AI now. Whoever draws the page fills it in.
  bool uses_service_ai = false;
  // Whether a phone's question has been on the screen long enough to be answered with yes. The
  // page fills it in: a click meant for something else must not let a phone in.
  bool may_allow = false;
};

// How something the user asked for in a question went, to be said where they asked.
struct AccountOutcome {
  AccountAction action = AccountAction::kNone;
  bool wanted = false, done = false;
  std::string message;  // Why not. Empty when the page says it already.
};

// What became of a text on its way to another device.
struct SendNote {
  std::uint64_t id = 0;
  std::string text;
  bool problem = false, last = true;  // not the last while it is still being sent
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

  // Where texts from other devices go, and the settings that sync. Before anything else is used.
  void Provide(std::shared_ptr<xsime::service::DeviceTextInbox> inbox, std::shared_ptr<xsime::service::SyncedSettingsSource> settings,
               std::function<void()> stop = {});  // called when all of it ends, so that neither keeps it waiting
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
  // 服务器地址: the user's own server, or the official service for an empty text. Signs out first.
  // The outcome says why not.
  bool UseServer(std::string address);
  bool DeleteAccount(std::string password);
  bool ConfirmDeleted();
  bool Improve(bool agree);
  bool ForgetConversations();
  std::vector<AccountOutcome> TakeOutcomes();

  // 我的设备 has come into view, or has gone. A code nobody can see any more is void.
  void ShowDevices();
  void HideDevices();
  // Costs nothing and waits for nothing; empty where nobody ever signed in.
  xsime::service::DeviceLinkState DeviceState() const;
  bool ShowCode();
  void AllowPairing();
  void DeclinePairing();
  void ClosePairing();
  bool Rename(std::string name);
  bool RemoveDevice(xsime::service::DeviceId device);
  bool SetSync(bool on);
  bool ResetSync();
  bool ClearSync();
  void SettingsChanged();  // costs nothing where nothing syncs
  void InboxHasRoom();
  void Refresh();  // after the computer has slept
  // Sends a text the user chose to send. The notes with the number it returns say how that
  // went; there are none for 0, a second click within a second.
  std::uint64_t SendText(std::string text, std::string title, xsime::service::DeviceId to, std::string name);
  std::vector<SendNote> TakeSendNotes();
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
  bool Devices(std::function<void(xsime::service::UserService&)> work);  // for whoever has one already
  void Changed();
  void Tell();

  const Parts parts_;
  xsime::service::SignInPage sign_in_;
  std::mutex ending_, making_;
  mutable std::mutex mutex_;
  std::shared_ptr<xsime::service::UserService> user_;
  std::shared_ptr<xsime::service::DeviceTextInbox> inbox_;
  std::shared_ptr<xsime::service::SyncedSettingsSource> settings_;
  std::function<void()> stop_providing_;
  bool failed_ = false, closing_ = false, showing_ = false;
  bool devices_shown_ = false, showing_devices_ = false;
  std::uint64_t devices_visit_ = 0;
  std::condition_variable wake_;  // for whoever waits a moment, when all of it ends
  struct Sending { std::uint64_t id = 0; std::string name; std::chrono::steady_clock::time_point began; bool told = false; std::optional<SendNote> note; };
  std::list<Sending> sendings_;
  std::uint64_t last_sending_ = 0;
  std::size_t last_sent_ = 0;
  std::chrono::steady_clock::time_point last_sent_at_{};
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
