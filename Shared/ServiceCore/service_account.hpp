#pragma once
// This device's session with one service: sign-in, token refresh and sign-out.
#include "service_ai.hpp"
#include "service_client.hpp"
#include "visits.hpp"
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace xsime::service {

/// Where device keys and session tokens are kept. Nothing stored here is synced or exported.
/// Any thread may call, several at once. Throws `SystemError` when the store does not answer:
/// that is not the same as an item that is not there.
class ServiceSecretStore {
  public:
    virtual ~ServiceSecretStore() = default;
    virtual std::optional<Bytes> Read(const std::string& key) = 0;
    virtual void Write(const std::string& key, const Bytes& data) = 0;
    virtual void Delete(const std::string& key) = 0;
    /// The user has just done something that needs what is kept here. A store that asks for a
    /// password may do so again, although the user closed the question a moment ago. Never for
    /// what runs by itself: the question would come back all the time.
    virtual void AskAgain() {}
};

/// A signed-in session as persisted on the device.
struct ServiceCredentials {
    std::string address, email, access_token;
    WallTime access_expires_at = 0;
    std::string refresh_token;
    /// The platforms the account is linked to.
    std::vector<ServiceIdentity> identities;
    /// What the service's owner has granted the account, as the service last said.
    std::optional<ServiceMembership> membership;
    /// Whether the service may use the account's conversations to improve the answers. Nothing
    /// where the service does not offer the choice.
    std::optional<bool> improvement;
    /// This sign-in took the place of one that could not be read, and the keys of this device,
    /// which are kept beside it, have not been looked at since. Kept in here, so that it is
    /// written together with the sign-in and goes with it.
    bool has_replaced_unreadable = false;

    /// An account without an address has no password either: its owner signs in through a
    /// platform, and the service deletes it only from its own page.
    bool HasPassword() const { return !email.empty(); }
    /// Whether both name the same account, whatever their tokens are. One whose address or platforms
    /// have changed at the service counts as another.
    bool IsSameAccount(const ServiceCredentials& other) const {
        return address == other.address && email == other.email && (HasPassword() || identities == other.identities);
    }
    /// What to call the account on screen: its address, or who it is on its platform.
    std::string DisplayName() const;

    Bytes Encode() const;
    /// Nothing for what cannot be read.
    static std::optional<ServiceCredentials> Decode(std::string_view data);

    friend bool operator==(const ServiceCredentials& a, const ServiceCredentials& b) {
        return a.address == b.address && a.email == b.email && a.access_token == b.access_token && a.access_expires_at == b.access_expires_at
               && a.refresh_token == b.refresh_token && a.identities == b.identities && a.membership == b.membership && a.improvement == b.improvement
               && a.has_replaced_unreadable == b.has_replaced_unreadable;
    }
    friend bool operator!=(const ServiceCredentials& a, const ServiceCredentials& b) { return !(a == b); }
};

/// What the signed-in service's AI offers the account now.
struct ServiceAiStatus {
    /// Where requests go. Nothing when the service has no AI for this account: it is switched
    /// off, or it allows the account no requests at all.
    std::optional<std::string> offer = {};
    std::optional<ServiceAiAllowance> allowance = {};
    std::optional<ServiceAiModelNotice> model = {};
};

struct ServiceAccountOptions {
    /// A file every process that shares the store can open. Holding a lock on it while refreshing
    /// keeps two of them from presenting the same refresh token at once, which the service
    /// treats as theft and answers by ending the session. Empty: there is no other process.
    std::filesystem::path refresh_lock = {};
    /// How long to wait for the other one, in seconds.
    double patience = 10;
    WallClock now = Now;
};

/// Accounts are optional; nothing here runs unless the user signs in. All methods may be
/// called from any thread, and those that ask the service block until it has answered: call
/// them away from the thread that draws. They throw `ServiceError`, `NetworkError`,
/// `SystemError` (this device's store) and `CancelledError`.
class ServiceAccount {
  public:
    static constexpr const char* kCredentialsKey = "site-credentials";
    /// Why the service ended the last sign-in on this device.
    static constexpr const char* kEndingKey = "site-ending";
    /// Refresh this long before the access token expires.
    static constexpr double kRefreshMargin = 60;

    ServiceAccount(std::shared_ptr<ServiceSecretStore> store, std::shared_ptr<Transport> transport, ServiceAccountOptions options = {});
    ~ServiceAccount() { Close(); }

    /// Calls off every request that is under way, and each that comes after, for a program that
    /// ends: they throw `CancelledError`. The sign-in stays as it is and the next start goes on
    /// with it.
    void CallOff() { closing_.Cancel(); }
    /// The same, and waits until no other thread is in a method any more.
    void Close();

    /// The stored session, or nothing when signed out. Always re-read: another process sharing the
    /// store may have refreshed or signed out.
    /// Throws `SystemError` when the store cannot be read now, as while it is locked.
    std::optional<ServiceCredentials> Stored() const;
    /// The same, with nothing also when the store cannot be read now.
    std::optional<ServiceCredentials> Credentials() const;
    /// False when the store itself cannot be read now, as while it is locked. Nothing is known
    /// of the session then, and it must not be taken for a signed-out one.
    bool IsReadable() const;
    /// The user has opened a page that needs the sign-in: see `ServiceSecretStore::AskAgain`. The
    /// methods here for what only a user does (signing in and out, deleting, the choice about
    /// conversations) do this by themselves.
    void AskAgain() const { store_->AskAgain(); }
    /// What a method here threw, as something that `service_text::Message` has a sentence for.
    ServiceError Trouble(const SystemError& error) const;

    /// Starts a sign-in: the caller opens `url` in the system browser and brings back the
    /// address the page answers with. Nothing is sent or stored yet.
    ServiceSignInRequest BeginSignIn(std::string_view address) const;
    /// Finishes a sign-in with the address the browser came back with, and stores the session.
    ServiceCredentials CompleteSignIn(const ServiceSignInRequest& request, std::string_view callback, const std::string& device_name, const CancelToken& cancel = {});
    /// The keys of this device have been looked at: see `ServiceCredentials::has_replaced_unreadable`.
    /// When this cannot be written now they are looked at once more, which does no harm.
    void KeysAreSettled();
    /// Why the service ended the sign-in that was here, until there is a new one or the user
    /// signs out. Another process is often the one that is told, and this one has the page to
    /// say it on.
    std::optional<ServiceError> Ending() const;

    /// Runs `operation(client, token)` with a valid access token, refreshing it first when it is
    /// about to expire and once more if the service rejects it. Throws a 401 `ServiceError` when
    /// the session is gone; the stored session is cleared in that case.
    template <typename Operation> auto Authorized(Operation&& operation) {
        const Visits::Visit visit(visits_);
        ServiceCredentials current = Fresh();
        const ServiceClient client(current.address, transport_);
        try {
            return operation(client, current.access_token);
        } catch (const ServiceError& error) {
            if (!error.IsUnauthorized()) throw;
        }
        current = Refreshed(current);
        return operation(client, current.access_token);
    }
    /// A valid access token for a request made elsewhere, and when it expires.
    std::pair<std::string, WallTime> AccessToken();

    /// The built-in AI the signed-in service offers this account, and the requests it has left.
    /// A service whose AI is switched off answers 403: that is "no AI", not a failure.
    ServiceAiStatus AiStatus(const CancelToken& cancel = {});
    /// Asks the service how it knows the account now and stores the answer: an address, a
    /// platform or a membership can come or go at the service without this device trading
    /// tokens. Returns the session as stored afterwards.
    ///
    /// A site that does not serve the route, or answers it with something this build cannot
    /// read, changes nothing and is not an error: what the last token answer said stands.
    ServiceCredentials RefreshAccount(const CancelToken& cancel = {});
    /// Says for the account whether the service may use its conversations to improve the answers,
    /// and stores the choice. Saying no also has the service delete what it kept for this. A
    /// failure to reach the service leaves the choice as it was here; whether it was made there
    /// all the same, `RefreshAccount` tells.
    void SetImprovement(bool agree, const CancelToken& cancel = {});
    /// Asks the service whether this sign-in still stands, by trading the refresh token for a
    /// new pair. Throws a 401 `ServiceError`, with the stored session cleared, when the service
    /// has ended it (the account was deleted on the site's page, say). Any other failure
    /// leaves the session as it was.
    void CheckSession();

    /// Deletes the account at the service, then forgets the session here. A wrong password
    /// (`account_wrong_password`) or a failure to reach the service leaves everything as it was.
    /// Data on this device is not touched.
    void DeleteAccount(const std::string& password, const CancelToken& cancel = {});
    /// Signs this device out. The local session is cleared even if the service is unreachable.
    /// Throws `SystemError` when the store does not let go of it: the user is still signed in then.
    void SignOut();
    /// Forgets the sign-in because the user is done with it, not because the service ended it.
    /// Throws `SystemError` like `SignOut`.
    void Forget();

    /// Asks 犀术AI as the signed-in account and returns the whole answer, trying the other ways
    /// to ask for `question.thinking` when the service does not take one. Throws the service's
    /// refusal as a `ServiceError`, which `Explain` words, and `AnswerError` for an answer that is
    /// not whole. On either, what `progress` showed is to be taken off the screen.
    /// `question.while_typing` is said only to a service that offers the choice `improvement`.
    std::string AskAi(const AiQuestion& question, const AiProgress& progress, const CancelToken& cancel = {});
    /// Has the service delete the questions and answers it kept of this account to improve the
    /// answers. It asks the model nothing and uses up no request, and it leaves the account's
    /// choice as it is: `SetImprovement(false)` ends the keeping, and deletes them too.
    void ForgetConversations(const CancelToken& cancel = {});
    /// Words a refusal of `AskAi`. When a period is used up the service is asked once more for
    /// the time it starts again, which the refusal itself does not carry.
    std::string Explain(const ServiceError& refusal, bool chinese, const CancelToken& cancel = {});

  private:
    ServiceCredentials Fresh();
    ServiceCredentials Refreshed(const ServiceCredentials& stale);
    ServiceCredentials Trade(const ServiceCredentials& stale);
    ServiceCredentials FromTokens(const ServiceTokens& tokens, const std::string& address) const;
    /// Runs `work(is_guarded)` while no other process changes the session. `is_guarded` is false
    /// when another process might be at it all the same, because the file cannot be opened. Throws
    /// `ServiceError::RefreshBusy` when there was no turn to have or this is being closed; the
    /// session is then as it was. Going ahead without a turn would show the service one refresh
    /// token twice and end the sign-in.
    ServiceCredentials InTurn(const std::function<ServiceCredentials(bool is_guarded)>& work);
    /// Writes something the service said of the account into the stored session, and returns the
    /// session as it is stored then.
    ServiceCredentials Amend(const std::function<void(ServiceCredentials&)>& change);

    const std::shared_ptr<ServiceSecretStore> store_;
    CancelSource closing_;
    Visits visits_;
    /// Ends every request when this is closed, whoever asked for it.
    const std::shared_ptr<Transport> transport_;
    const ServiceAccountOptions options_;

    /// Held for a moment only, never while the service is asked or a turn is waited for: what is
    /// read from the store under it is still there when it is written.
    mutable std::mutex mutex_;
    std::optional<std::shared_future<ServiceCredentials>> refreshing_;
    /// How often the account's choice was changed from here, to tell an older answer by.
    int choices_ = 0;
    /// The spelling of each level of thinking the service took last.
    int spelling_[kAiThinkingLevels] = {};
};

} // namespace xsime::service
