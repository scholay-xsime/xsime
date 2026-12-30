#include "service_account.hpp"
#include "file_lock.hpp"
#include "json_reading.hpp"
#include "service_text.hpp"
#include "text.hpp"
#include <algorithm>

namespace xsime::service {
using json::Json;

std::string ServiceCredentials::DisplayName() const {
    if (!email.empty()) return email;
    if (identities.empty()) return {};
    const auto& identity = identities.front();
    return identity.label.empty() ? identity.PlatformName() : identity.PlatformName() + " · " + identity.label;
}

Bytes ServiceCredentials::Encode() const {
    Json out{{"address", address}, {"email", email}, {"accessToken", access_token}, {"accessExpiresAt", access_expires_at}, {"refreshToken", refresh_token}};
    for (const auto& identity : identities) out["identities"].push_back({{"platform", identity.platform}, {"label", identity.label}});
    if (membership) {
        out["membership"] = {{"plan", membership->plan}, {"entitlements", membership->entitlements}};
        if (membership->until) out["membership"]["until"] = *membership->until;
    }
    if (improvement) out["improvement"] = *improvement;
    if (has_replaced_unreadable) out["replacedUnreadable"] = true;
    return json::Write(out);
}

std::optional<ServiceCredentials> ServiceCredentials::Decode(std::string_view data) {
    const Json in = json::Object(data);
    const auto address = json::Text(in, "address"), email = json::Text(in, "email"), access = json::Text(in, "accessToken"), refresh = json::Text(in, "refreshToken");
    const auto expires = json::Number(in, "accessExpiresAt");
    if (!address || !email || !access || !refresh || !expires) return std::nullopt;
    ServiceCredentials out{*address, *email, *access, *expires, *refresh, {}, {}, json::Flag(in, "improvement")};
    if (const Json& identities = json::At(in, "identities"); identities.is_array())
        for (const auto& item : identities) out.identities.push_back({json::Text(item, "platform").value_or(""), json::Text(item, "label").value_or("")});
    if (const Json& stored = json::At(in, "membership"); stored.is_object()) {
        ServiceMembership membership{json::Text(stored, "plan").value_or(""), json::Number(stored, "until")};
        if (const Json& names = json::At(stored, "entitlements"); names.is_array())
            for (const auto& name : names) membership.entitlements.push_back(json::Text(name).value_or(""));
        out.membership = std::move(membership);
    }
    out.has_replaced_unreadable = json::Flag(in, "replacedUnreadable").value_or(false);
    return out;
}

namespace {
/// Ends each request also when `closing` is called off.
class ClosingTransport final : public Transport {
  public:
    ClosingTransport(std::shared_ptr<Transport> transport, CancelToken closing) : transport_(std::move(transport)), closing_(std::move(closing)) {}
    void Stream(const HttpRequest& request, const std::function<bool(int)>& status, const std::function<bool(std::string_view)>& data, const CancelToken& cancel) override {
        const CancelSource either({cancel, closing_});
        transport_->Stream(request, status, data, either.token());
    }

  private:
    const std::shared_ptr<Transport> transport_;
    const CancelToken closing_;
};
} // namespace

ServiceAccount::ServiceAccount(std::shared_ptr<ServiceSecretStore> store, std::shared_ptr<Transport> transport, ServiceAccountOptions options)
    : store_(std::move(store)), transport_(std::make_shared<ClosingTransport>(std::move(transport), closing_.token())), options_(std::move(options)) {}

// Session state

std::optional<ServiceCredentials> ServiceAccount::Stored() const {
    const auto data = store_->Read(kCredentialsKey);
    return data ? ServiceCredentials::Decode(*data) : std::nullopt;
}

std::optional<ServiceCredentials> ServiceAccount::Credentials() const {
    try {
        return Stored();
    } catch (const SystemError&) {
        return std::nullopt;
    }
}

bool ServiceAccount::IsReadable() const {
    try {
        (void)Stored();
        return true;
    } catch (const SystemError&) {
        return false;
    }
}

ServiceError ServiceAccount::Trouble(const SystemError& error) const {
    if (dynamic_cast<const StoreLockedError*>(&error) == nullptr && IsReadable()) return {0, error.what()};
    auto locked = ServiceError::StoreLocked();
    locked.message = error.what();
    return locked;
}

void ServiceAccount::Close() {
    CallOff();
    visits_.WaitForOthers();
}

ServiceCredentials ServiceAccount::FromTokens(const ServiceTokens& tokens, const std::string& address) const {
    return {address,
            tokens.account.email,
            tokens.access_token,
            options_.now() + static_cast<double>(tokens.expires_in),
            tokens.refresh_token,
            tokens.account.identities,
            tokens.account.membership,
            tokens.account.improvement};
}

// Sign-in

ServiceSignInRequest ServiceAccount::BeginSignIn(std::string_view address) const { return ServiceClient(address, transport_).SignInRequest(); }

ServiceCredentials ServiceAccount::CompleteSignIn(const ServiceSignInRequest& request, std::string_view callback, const std::string& device_name, const CancelToken& cancel) {
    const Visits::Visit visit(visits_);
    const std::string code = ServiceClient::CodeFrom(callback, request);
    const ServiceClient client(request.address, transport_);
    auto next = FromTokens(client.Exchange(code, request, device_name, cancel), client.origin());
    const std::lock_guard<std::mutex> lock(mutex_);
    // Now, and not before the browser was opened: the user may have closed a question since.
    AskAgain();
    try {
        const auto before = Stored();
        next.has_replaced_unreadable = before && before->has_replaced_unreadable;
    } catch (const SystemError&) {
        next.has_replaced_unreadable = true;
    }
    store_->Write(kCredentialsKey, next.Encode());
    try {
        store_->Delete(kEndingKey);
    } catch (const SystemError&) {
    }
    return next;
}

std::optional<ServiceError> ServiceAccount::Ending() const {
    try {
        const auto data = store_->Read(kEndingKey);
        if (!data) return std::nullopt;
        const Json ending = json::Object(*data);
        const auto code = json::Text(ending, "code");
        if (!code) return std::nullopt;
        return ServiceError(401, *code, "", json::Text(ending, "reason"));
    } catch (const SystemError&) {
        return std::nullopt;
    }
}

// Authorized calls

ServiceCredentials ServiceAccount::Fresh() {
    auto current = Stored();
    if (!current) throw ServiceError::SignedOut();
    return current->access_expires_at - options_.now() < kRefreshMargin ? Refreshed(*current) : *std::move(current);
}

ServiceCredentials ServiceAccount::Refreshed(const ServiceCredentials& stale) {
    // Callers of one process share a refresh. It is not called off with the one who began it.
    std::promise<ServiceCredentials> answer;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (refreshing_) {
            const auto other = *refreshing_;
            lock.unlock();
            return other.get();
        }
        refreshing_ = answer.get_future().share();
    }
    const auto finish = [&] {
        const std::lock_guard<std::mutex> lock(mutex_);
        refreshing_.reset();
    };
    try {
        ServiceCredentials next;
        try {
            next = InTurn([&](bool) { return Trade(stale); });
        } catch (const ServiceError& error) {
            if (!error.IsRefreshBusy()) throw;
            // The other process may have stored its answer by now.
            auto stored = Credentials();
            if (!stored || stored->refresh_token == stale.refresh_token) throw;
            next = *std::move(stored);
        }
        finish();
        answer.set_value(next);
        return next;
    } catch (...) {
        finish();
        answer.set_exception(std::current_exception());
        throw;
    }
}

/// Trades the refresh token for a new pair and stores it. Only ever run in turn.
ServiceCredentials ServiceAccount::Trade(const ServiceCredentials& stale) {
    // Another process may already have rotated the tokens. Reusing a rotated refresh
    // token ends the session on the server, so adopt the stored ones instead.
    const auto stored = Stored();
    if (!stored) throw ServiceError::SignedOut();
    if (stored->refresh_token != stale.refresh_token) return *stored;
    const ServiceClient client(stale.address, transport_);
    std::optional<ServiceTokens> tokens;
    try {
        tokens = client.Refresh(stale.refresh_token, closing_.token());
    } catch (const ServiceError& error) {
        // A failure of any other kind (no network, too many requests, a fault at the service)
        // leaves the session in place.
        if (!error.EndsSession()) throw;
        const std::lock_guard<std::mutex> lock(mutex_);
        const auto current = Credentials();
        if (current && current->refresh_token == stale.refresh_token) {
            try {
                store_->Delete(kCredentialsKey);
            } catch (const SystemError&) {
            }
            Json ending{{"code", error.code}};
            if (error.reason) ending["reason"] = *error.reason;
            try {
                store_->Write(kEndingKey, json::Write(ending));
            } catch (const SystemError&) {
            }
        }
        throw ServiceError(401, error.code, error.message, error.reason);
    }
    // Signing out, or in again, waits for no turn. What it left meanwhile stands.
    const std::lock_guard<std::mutex> lock(mutex_);
    const auto current = Stored();
    if (!current) throw ServiceError::SignedOut();
    if (current->refresh_token != stale.refresh_token) return *current;
    auto next = FromTokens(*tokens, stale.address);
    // An answer that leaves the choice out does not take it back: `me` says whether it is still offered.
    if (!next.improvement) next.improvement = current->improvement;
    next.has_replaced_unreadable = current->has_replaced_unreadable;
    store_->Write(kCredentialsKey, next.Encode());
    return next;
}

ServiceCredentials ServiceAccount::InTurn(const std::function<ServiceCredentials(bool)>& work) {
    const CancelToken cancel = closing_.token();
    try {
        std::optional<FileLock> file;
        if (!options_.refresh_lock.empty()) {
            try {
                file.emplace(options_.refresh_lock);
            } catch (const SystemError&) {
                // The file cannot be opened. There would be no signed-in use at all if this ended it.
            }
        }
        if (file) {
            for (int attempts = static_cast<int>(std::max(options_.patience, 0.0) * 10); !file->TryLock(); --attempts) {
                if (attempts <= 0) throw ServiceError::RefreshBusy();
                if (!cancel.Sleep(0.1)) throw CancelledError();
            }
        }
        // Nothing is asked of the service when there is no time to store its answer.
        cancel.ThrowIfCancelled();
        return work(file || options_.refresh_lock.empty());
    } catch (const CancelledError&) {
        throw ServiceError::RefreshBusy();
    }
}

std::pair<std::string, WallTime> ServiceAccount::AccessToken() {
    const Visits::Visit visit(visits_);
    const auto current = Fresh();
    return {current.access_token, current.access_expires_at};
}

ServiceAiStatus ServiceAccount::AiStatus(const CancelToken& cancel) {
    const Visits::Visit visit(visits_);
    try {
        return Authorized([&](const ServiceClient& client, const std::string& token) {
            const auto session = client.AiSession(token, cancel);
            ServiceAiStatus status;
            if (!session.signed_in) return status;
            // An allowance of nothing is kept, so the account page can say why there is no AI.
            if (session.allowance.limit > 0) status.offer = client.AiBaseUrl();
            status.allowance = session.allowance;
            status.model = session.model;
            return status;
        });
    } catch (const ServiceError& error) {
        if (error.status != 403 && error.status != 404) throw;
        return {};
    }
}

ServiceCredentials ServiceAccount::RefreshAccount(const CancelToken& cancel) {
    const Visits::Visit visit(visits_);
    const auto choices = [&] {
        const std::lock_guard<std::mutex> lock(mutex_);
        return choices_;
    };
    const int asked = choices();
    const auto before = Stored();
    if (!before) throw ServiceError::SignedOut();
    std::optional<ServiceAccountInfo> answer;
    try {
        answer = Authorized([&](const ServiceClient& client, const std::string& token) { return client.Account(token, cancel); });
    } catch (const ServiceError& error) {
        if (error.IsUnauthorized()) throw;
    }
    auto known = Stored();
    if (!known) throw ServiceError::SignedOut();
    // Another process may have signed in with another account meanwhile, which this does not describe.
    if (!answer || !known->IsSameAccount(*before)) return *std::move(known);
    // Chosen here while this answer was on its way: it may be from before.
    if (asked != choices()) answer->improvement = known->improvement;
    if (known->email == answer->email && known->identities == answer->identities && known->membership == answer->membership && known->improvement == answer->improvement)
        return *std::move(known);
    return Amend([&](ServiceCredentials& current) {
        if (!current.IsSameAccount(*before)) return;
        current.email = answer->email;
        current.identities = answer->identities;
        current.membership = answer->membership;
        // A choice made since then waited for its turn as well, and stands.
        current.improvement = asked == choices_ ? answer->improvement : current.improvement;
    });
}

ServiceCredentials ServiceAccount::Amend(const std::function<void(ServiceCredentials&)>& change) {
    try {
        return InTurn([&](bool is_guarded) {
            // Read again in turn, and written only then: tokens another process has just traded must
            // not be put back as they were before.
            const std::lock_guard<std::mutex> lock(mutex_);
            auto current = Stored();
            if (!current) throw ServiceError::SignedOut();
            if (is_guarded) {
                change(*current);
                store_->Write(kCredentialsKey, current->Encode());
            }
            return *std::move(current);
        });
    } catch (const ServiceError& error) {
        if (!error.IsRefreshBusy()) throw;
        // Not written this time. The service is asked again before long.
        auto current = Stored();
        if (!current) throw ServiceError::SignedOut();
        return *std::move(current);
    }
}

void ServiceAccount::SetImprovement(bool agree, const CancelToken& cancel) {
    const Visits::Visit visit(visits_);
    AskAgain();
    Authorized([&](const ServiceClient& client, const std::string& token) { client.SetImprovement(agree, built_in_ai::kImproveNotice, token, cancel); });
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        ++choices_;
    }
    // The service has it. Where it cannot be written here now, the next look at the account brings it.
    try {
        (void)Amend([&](ServiceCredentials& current) { current.improvement = agree; });
    } catch (const ServiceError&) {
    } catch (const SystemError&) {
    }
}

void ServiceAccount::KeysAreSettled() {
    const Visits::Visit visit(visits_);
    try {
        (void)Amend([](ServiceCredentials& current) { current.has_replaced_unreadable = false; });
    } catch (const ServiceError&) {
    } catch (const SystemError&) {
    }
}

void ServiceAccount::CheckSession() {
    const Visits::Visit visit(visits_);
    AskAgain();
    const auto current = Stored();
    if (!current) throw ServiceError::SignedOut();
    (void)Refreshed(*current);
}

// Leaving

void ServiceAccount::DeleteAccount(const std::string& password, const CancelToken& cancel) {
    const Visits::Visit visit(visits_);
    AskAgain();
    Authorized([&](const ServiceClient& client, const std::string& token) { client.DeleteAccount(token, password, cancel); });
    try {
        Forget();
    } catch (const SystemError&) {
        // The account is gone all the same. What is left here is good for nothing.
    }
}

void ServiceAccount::Forget() {
    const Visits::Visit visit(visits_);
    const std::lock_guard<std::mutex> lock(mutex_);
    store_->Delete(kCredentialsKey);
    try {
        store_->Delete(kEndingKey);
    } catch (const SystemError&) {
        // Says why an earlier sign-in ended, and nothing else.
    }
}

void ServiceAccount::SignOut() {
    const Visits::Visit visit(visits_);
    AskAgain();
    // A store that does not open would keep the sign-in. Nobody is to be told that it is gone then.
    if (const auto current = Stored()) {
        try {
            ServiceClient(current->address, transport_).Revoke(current->refresh_token, closing_.token());
        } catch (const std::exception&) {
            // The service cannot be reached. The user has left all the same.
        }
    }
    Forget();
}

// 犀术AI

std::string ServiceAccount::AskAi(const AiQuestion& question, const AiProgress& progress, const CancelToken& cancel) {
    const Visits::Visit visit(visits_);
    const auto spellings = AiThinkingSpellings(question.thinking);
    const auto level = static_cast<std::size_t>(question.thinking);
    // This level's spellings in order, starting from the one the service accepted before.
    std::size_t index = 0;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        index = std::min(static_cast<std::size_t>(spelling_[level]), spellings.size() - 1);
    }
    for (;; ++index) {
        try {
            const auto text = Authorized([&](const ServiceClient& client, const std::string& token) {
                AiQuestion asked = question;
                if (asked.while_typing) {
                    // That came with the choice to improve the answers. A service from before it
                    // would hand the word on to its model. A sign-in that cannot be read says
                    // nothing of the choice, and the text is not sent then.
                    const auto current = Stored();
                    if (!current) throw ServiceError::SignedOut();
                    asked.while_typing = current->improvement.has_value();
                }
                return GenerateAnswer(*transport_, client.AiBaseUrl(), token, AiRequestBody(asked, spellings[index]), progress, cancel);
            });
            const std::lock_guard<std::mutex> lock(mutex_);
            spelling_[level] = static_cast<int>(index);
            return Trimmed(text);
        } catch (const ServiceError& refusal) {
            if (!refusal.MayBeSpelling() || index + 1 >= spellings.size()) throw;
        }
    }
}

void ServiceAccount::ForgetConversations(const CancelToken& cancel) {
    const Visits::Visit visit(visits_);
    AskAgain();
    Authorized([&](const ServiceClient& client, const std::string& token) { client.ForgetConversations(token, cancel); });
}

std::string ServiceAccount::Explain(const ServiceError& refusal, bool chinese, const CancelToken& cancel) {
    const Visits::Visit visit(visits_);
    std::optional<ServiceAiAllowance> allowance;
    if (UsedUp(refusal)) {
        try {
            allowance = AiStatus(cancel).allowance;
        } catch (const std::exception&) {
            // Worded without the time.
        }
    }
    return built_in_ai::Message(refusal, allowance, options_.now(), chinese);
}

} // namespace xsime::service
