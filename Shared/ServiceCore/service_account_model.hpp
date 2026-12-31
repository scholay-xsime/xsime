#pragma once
// What an account page shows and does, without the page. Follows `ServiceAccountModel` in
// RimesCore.
#include "service_account.hpp"
#include "service_address.hpp"
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace xsime::service {

/// All an account page draws from.
struct ServiceAccountState {
    enum class Phase {
        SignedOut,
        /// The sign-in page is open in the browser.
        SigningIn,
        SignedIn,
    };
    Phase phase = Phase::SignedOut;
    /// Something the user asked for is running. Asking the service again on its own is not:
    /// the screen stays usable meanwhile.
    bool busy = false;
    /// `service_text::Message` words it.
    std::optional<ServiceError> error = {};
    std::optional<ServiceCredentials> credentials = {};
    /// The address of the service's built-in AI, when it has one for this account, and the
    /// requests left.
    std::optional<std::string> ai = {};
    std::optional<ServiceAiAllowance> ai_allowance = {};
    /// What the service says of the model behind its AI. `built_in_ai::ModelNotice` is what to show.
    std::optional<ServiceAiModelNotice> ai_model = {};
    /// True once the service has said what it offers in this session, and while nobody is signed
    /// in. Until then `ai` says nothing: not that there is no AI.
    bool ai_checked = false;
    /// True once the stored session has been read: until then `phase` is a guess.
    bool loaded = false;
    /// The account was deleted from this screen. Cleared by the next sign-in.
    bool account_deleted = false;
    /// Rises with every sign-in made here, so that one that follows a sign-out at once is seen.
    int sign_ins = 0;
    /// The service a sign-in from here goes to: the official one, or the user's own server.
    std::string address = {};
    /// Whether the service in use is the official one: the one signed in at, or else the one a
    /// sign-in would go to. A server of the user's own has no 犀术AI, no choice about it and no members.
    bool is_official = true;
    /// The address the texts about the server are made from (`service_text::ServerValue`,
    /// `SignedOutNote`): the official one for whatever plays the official service, a practice
    /// service too, so that a page never says two things about one server.
    std::string ShownAddress() const { return is_official ? std::string(service_address::kOfficial) : credentials ? credentials->address : address; }

    /// Whether the service may use the account's conversations to improve the answers, for the
    /// switch on the account screen. Nothing where the service does not offer the choice: then
    /// there is no switch.
    std::optional<bool> Improvement() const { return credentials && is_official ? credentials->improvement : std::nullopt; }
};

/// Opens the sign-in page and waits for the address it answers with. Throws
/// `ServiceError::SignInCancelled` when the user gives up. `SignInPage` is one.
using ServiceBrowser = std::function<std::string(const std::string& page)>;

/// Waits for the browser to come back. The page answers on `xsime://sign-in`, which the system
/// hands to the app in its own way, often to a new process that passes it on.
class SignInPage {
  public:
    /// `open` shows the address in the system's browser and says whether that could be done.
    explicit SignInPage(std::function<bool(const std::string&)> open) : open_(std::move(open)) {}
    /// Blocks until `Answer` or `Cancel`. Throws `CancelledError` when `cancel` is called off.
    std::string Open(const std::string& page, const CancelToken& cancel = {});
    /// The address the system handed over. True when it answers the page that is open, by agreeing
    /// or by declining. Any other is refused and the wait goes on: every web page and program can
    /// open such an address.
    bool Answer(const std::string& address);
    /// The user no longer wants to sign in: the browser does not say when its page is closed.
    void Cancel();
    /// Cancels, also whatever is opened from now on, for a program that ends.
    void Close();

  private:
    const std::function<bool(const std::string&)> open_;
    std::mutex mutex_;
    std::condition_variable changed_;
    bool is_waiting_ = false, is_over_ = false, is_closed_ = false;
    /// The `state` of the page that is open, which its answer carries.
    std::optional<std::string> page_state_, answer_;
};

struct ServiceAccountListener {
    /// Something in `state()` is different. Called on the thread of whatever changed it, and
    /// never while a lock is held.
    std::function<void()> changed = {};
    /// The user has given the account up on this device, by signing out or deleting it:
    /// `DeviceLink::SignedOut` belongs here. Not called for a sign-in that the service ended by
    /// itself, which signing in again goes on from.
    std::function<void()> left = {};
    /// Keeps the address the user changed to for the next start; nothing for the official one.
    /// What it throws is shown as the change's error, and the address stays as it was.
    std::function<void(const std::optional<std::string>& address)> save_address = {};
};

/// Every action blocks until it is done, so each runs away from the thread that draws. They may
/// run at once: what the user asks for comes before looking at the account again. None throws.
class ServiceAccountModel {
  public:
    using Listener = ServiceAccountListener;

    /// `device_name` is sent at sign-in so the account's owner can tell its devices apart; empty
    /// sends none. `official` is the official service's address: another only where a stand-in
    /// plays its part. `plain` is where an address the user types may be plain HTTP.
    ServiceAccountModel(std::shared_ptr<ServiceAccount> account, std::string address, std::string device_name, Listener listener = {}, WallClock now = Now,
                        std::string official = ServiceClient::kOfficialAddress, service_address::PlainHttp plain = service_address::PlainHttp::kOwnNetwork);

    ServiceAccountState state() const;
    /// The account's membership while it lasts, or nothing for an ordinary account. One that has
    /// ended is an ordinary account again, whether or not the service has been asked since. A
    /// server of the user's own has no memberships, whatever it answers: nothing is shown or
    /// asked for there.
    std::optional<ServiceMembership> Membership() const;
    /// Whether the service in use is the official one: the one signed in at, or else the one a
    /// sign-in would go to.
    bool IsOfficial() const;
    /// Moves this device to another service: the user's own server, or the official service for
    /// an empty text. Whoever is signed in is signed out first, at the service they signed in
    /// at, and `left` clears what this device kept as one of that account's devices. Returns
    /// true when `state().address` is the one asked for; otherwise `error` says why and the
    /// address is as it was.
    bool UseServer(const std::string& text);
    /// Where the account itself (its password) is managed, in a browser.
    std::string AccountPage() const;
    /// The service's own privacy notice, which says what it keeps and for how long.
    std::string PrivacyPage() const;

    /// Shows the stored session, if any, and refreshes it from the service. While the store
    /// cannot be read nothing changes, except that `error` says so when nothing is loaded yet.
    void Load(const CancelToken& cancel = {});
    /// Asks the service how it knows this account and what it offers it now. While it cannot
    /// be reached, what was known before stays as it is. What the user does meanwhile comes
    /// first: an answer that arrives after a sign-out or another sign-in is dropped.
    void Refresh(const CancelToken& cancel = {});
    /// The same, only when the service was last asked longer ago than this, for a page that
    /// comes back into view.
    void RefreshIfOlderThan(double seconds, const CancelToken& cancel = {});

    /// Signs in through the service's own page: the password is typed there, never here.
    void SignIn(const ServiceBrowser& browser);
    /// Does nothing while something else the user asked for is under way: it must not look done
    /// when the sign-in is still on this device.
    void SignOut();
    /// Forgets the last error, so a new dialog does not open on an old message.
    void ClearError();

    /// Deletes the account for good after the user typed its password again. Returns true when
    /// it is gone; on a wrong password or a failure `error` says why and the session stays.
    bool DeleteAccount(const std::string& password);
    /// An account without a password is deleted on the service's own page, after signing in
    /// with its platform again. Call this when the user comes back from there: it asks the
    /// service, and returns true when the account is gone and this device has been signed out.
    bool ConfirmDeletedOnSite();
    /// Says for the account whether the service may use its conversations to improve the answers.
    /// Returns true when the service has it so; otherwise `error` says why, and what is shown is
    /// what the service then says it holds to.
    bool SetImprovement(bool agree);
    /// Has the service delete the questions and answers it kept of this account to improve the
    /// answers. Returns true when they are gone; otherwise `error` says why.
    bool ForgetConversations();

    /// Waits until no other thread is in a method any more, for a program that ends. Closing the
    /// account, and the sign-in page, is what makes them come back.
    void Close() { visits_.WaitForOthers(); }

  private:
    /// Asks the service once. True when another process changed the sign-in meanwhile, so that the
    /// answer says little: then ask again. Never when `is_last`.
    bool Ask(bool is_last, const CancelToken& cancel);
    void Change(const std::function<void(ServiceAccountState&)>& change);
    /// Runs one user action, recording its error and clearing the session when it has ended.
    void Run(const std::function<void()>& action);
    ServiceError Failure(const std::exception_ptr& error) const;
    bool HasEnded(const ServiceError& failure) const;
    /// Call with the lock held.
    void ShowSignedOut(ServiceAccountState& state);
    /// For a sign-in that is new here: the service has not said yet what it offers this account.
    void ForgetTheOffer(ServiceAccountState& state);
    void Left() const;

    Visits visits_;
    const std::shared_ptr<ServiceAccount> account_;
    const std::string device_name_, official_;
    const service_address::PlainHttp plain_;
    const Listener listener_;
    const WallClock now_;

    mutable std::mutex mutex_;
    ServiceAccountState state_;
    /// When the service last answered for this account.
    std::optional<WallTime> checked_at_;
    /// Counts sign-ins and sign-outs, so an answer about the session before one is dropped.
    int session_ = 0;
    /// The session a refresh is asking about now.
    std::optional<int> refreshing_;
    /// The error the last refresh left, cleared by the next one that succeeds.
    std::optional<ServiceError> refresh_failure_;
};

} // namespace xsime::service
