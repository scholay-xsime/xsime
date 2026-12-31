#include "service_account_model.hpp"
#include "text.hpp"
#include "url.hpp"
#include <future>

namespace xsime::service {
using Phase = ServiceAccountState::Phase;

// The browser

namespace {
/// Whether the address answers the page with this `state`, by a code or by a refusal.
bool Answers(const std::string& address, const std::string& state) {
    ServiceSignInRequest request;
    request.state = state;
    try {
        (void)ServiceClient::CodeFrom(address, request);
        return true;
    } catch (const ServiceError& refusal) {
        return refusal == ServiceError::SignInCancelled();
    }
}
} // namespace

std::string SignInPage::Open(const std::string& page, const CancelToken& cancel) {
    const auto registration = cancel.OnCancel([this] { Cancel(); });
    std::optional<std::string> asked;
    if (const auto url = Url::Parse(page))
        for (const auto& [name, value] : url->QueryItems())
            if (name == "state") asked = value;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        // The user started again: whoever waited for the page before has been given up.
        is_over_ = true;
        changed_.notify_all();
        changed_.wait(lock, [&] { return !is_waiting_; });
        if (is_closed_) throw CancelledError();
        is_waiting_ = true;
        is_over_ = cancel.IsCancelled();
        answer_.reset();
        page_state_ = asked;
    }
    bool could_open = false;
    std::exception_ptr failure;
    try {
        could_open = open_(page);
    } catch (...) {
        failure = std::current_exception();
    }
    std::unique_lock<std::mutex> lock(mutex_);
    if (could_open) changed_.wait(lock, [&] { return is_over_; });
    is_waiting_ = false;
    changed_.notify_all();
    if (failure) std::rethrow_exception(failure);
    cancel.ThrowIfCancelled();
    if (is_closed_) throw CancelledError();
    if (!could_open) throw ServiceError::SignInUnavailable();
    if (!answer_) throw ServiceError::SignInCancelled();
    return *std::move(answer_);
}

bool SignInPage::Answer(const std::string& address) {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (!is_waiting_ || is_over_ || !page_state_ || !Answers(address, *page_state_)) return false;
    answer_ = address;
    is_over_ = true;
    changed_.notify_all();
    return true;
}

void SignInPage::Cancel() {
    const std::lock_guard<std::mutex> lock(mutex_);
    is_over_ = true;
    changed_.notify_all();
}

void SignInPage::Close() {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        is_closed_ = true;
    }
    Cancel();
}

// The page

namespace {
/// As it is kept and compared. One that cannot be used stays as it was written, and is refused
/// when a sign-in goes there.
std::string Kept(const std::string& address) {
    try {
        return service_address::Normalize(address);
    } catch (const ServiceError&) {
        return address;
    }
}
} // namespace

ServiceAccountModel::ServiceAccountModel(std::shared_ptr<ServiceAccount> account, std::string address, std::string device_name, Listener listener, WallClock now,
                                         std::string official, service_address::PlainHttp plain)
    : account_(std::move(account)), device_name_(std::move(device_name)), official_(Kept(official)), plain_(plain), listener_(std::move(listener)), now_(std::move(now)) {
    state_.address = Kept(address);
    state_.is_official = state_.address == official_;
}

ServiceAccountState ServiceAccountModel::state() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}

std::optional<ServiceMembership> ServiceAccountModel::Membership() const {
    const auto shown = state();
    if (!shown.is_official) return std::nullopt;
    if (!shown.credentials || !shown.credentials->membership || !shown.credentials->membership->IsActive(now_())) return std::nullopt;
    return shown.credentials->membership;
}

bool ServiceAccountModel::IsOfficial() const {
    return state().is_official;
}

std::string ServiceAccountModel::AccountPage() const {
    const auto shown = state();
    return ServiceClient::Normalize(shown.credentials ? shown.credentials->address : shown.address) + "/account/";
}

std::string ServiceAccountModel::PrivacyPage() const {
    const auto shown = state();
    return ServiceClient::Normalize(shown.credentials ? shown.credentials->address : shown.address) + "/privacy/";
}

void ServiceAccountModel::Change(const std::function<void(ServiceAccountState&)>& change) {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        change(state_);
        state_.is_official = Kept(state_.credentials ? state_.credentials->address : state_.address) == official_;
    }
    if (listener_.changed) listener_.changed();
}

void ServiceAccountModel::Left() const {
    if (listener_.left) listener_.left();
}

/// Trouble on this device is known by the system's number: it must not send anyone looking for
/// a network.
ServiceError ServiceAccountModel::Failure(const std::exception_ptr& error) const {
    ServiceError failure(0, "unknown");
    try {
        std::rethrow_exception(error);
    } catch (const ServiceError& known) {
        failure = known;
    } catch (const NetworkError& network) {
        failure = ServiceError(0, "network", network.what());
    } catch (const CancelledError&) {
        failure = ServiceError(0, "cancelled");
    } catch (const SystemError& trouble) {
        failure = account_->Trouble(trouble);
    } catch (const std::exception& other) {
        failure = ServiceError(0, other.what());
    }
    // A session that is gone may have been ended by the service while another process was asking.
    // That is what to say then, not only that nobody is signed in.
    if (failure.code == ServiceError::SignedOut().code) return account_->Ending().value_or(failure);
    return failure;
}

/// The service has ended the sign-in. A session that only cannot be read now has not ended.
bool ServiceAccountModel::HasEnded(const ServiceError& failure) const {
    try {
        return failure.IsUnauthorized() && !account_->Stored();
    } catch (const SystemError&) {
        return false;
    }
}

void ServiceAccountModel::ShowSignedOut(ServiceAccountState& state) {
    ++session_;
    checked_at_.reset();
    ServiceAccountState next;
    next.busy = state.busy;
    next.error = state.error;
    next.account_deleted = state.account_deleted;
    next.sign_ins = state.sign_ins;
    next.address = state.address;
    next.ai_checked = true;
    next.loaded = true;
    state = std::move(next);
}

void ServiceAccountModel::ForgetTheOffer(ServiceAccountState& state) {
    checked_at_.reset();
    state.ai.reset();
    state.ai_allowance.reset();
    state.ai_model.reset();
    state.ai_checked = false;
}

void ServiceAccountModel::Run(const std::function<void()>& action) {
    bool is_mine = false;
    Change([&](ServiceAccountState& state) {
        if (state.busy) return;
        is_mine = true;
        state.busy = true;
        state.error.reset();
    });
    if (!is_mine) return;
    std::optional<ServiceError> failure;
    try {
        action();
    } catch (...) {
        failure = Failure(std::current_exception());
    }
    const bool has_ended = failure && HasEnded(*failure);
    Change([&](ServiceAccountState& state) {
        // Closing the sign-in page is a choice, not something to report.
        if (failure && *failure != ServiceError::SignInCancelled() && failure->code != "cancelled") state.error = failure;
        if (has_ended) ShowSignedOut(state);
        state.busy = false;
    });
}

void ServiceAccountModel::Load(const CancelToken& cancel) {
    const Visits::Visit visit(visits_);
    std::optional<ServiceCredentials> stored;
    try {
        stored = account_->Stored();
    } catch (const SystemError&) {
        // Nothing is known of the session. The page says so, and signing in is there for whoever
        // does not get the old one back.
        Change([&](ServiceAccountState& state) {
            if (!state.busy && !state.loaded) state.error = ServiceError::StoreLocked();
        });
        return;
    }
    // It does open after all.
    const auto clear = [](ServiceAccountState& state) {
        if (state.error && state.error->IsStoreLocked()) state.error.reset();
    };
    if (!stored) {
        const auto ending = account_->Ending();
        Change([&](ServiceAccountState& state) {
            state.loaded = true;
            // A sign-in that has begun meanwhile says by itself how it goes.
            if (state.busy) return;
            clear(state);
            ShowSignedOut(state);
            if (ending) state.error = ending;
        });
        return;
    }
    Change([&](ServiceAccountState& state) {
        clear(state);
        if (state.phase != Phase::SignedIn || !state.credentials || !state.credentials->IsSameAccount(*stored)) {
            // Another process has signed in. An answer about the account before is dropped.
            ++session_;
            ForgetTheOffer(state);
        }
        state.credentials = std::move(stored);
        state.phase = Phase::SignedIn;
        state.loaded = true;
    });
    Refresh(cancel);
}

void ServiceAccountModel::RefreshIfOlderThan(double seconds, const CancelToken& cancel) {
    const Visits::Visit visit(visits_);
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (state_.phase != Phase::SignedIn || (checked_at_ && now_() - *checked_at_ <= seconds)) return;
    }
    Refresh(cancel);
}

void ServiceAccountModel::Refresh(const CancelToken& cancel) {
    const Visits::Visit visit(visits_);
    if (Ask(false, cancel)) (void)Ask(true, cancel);
}

bool ServiceAccountModel::Ask(bool is_last, const CancelToken& cancel) {
    int asked = 0;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (refreshing_ == session_ || state_.busy) return false;
        asked = session_;
        refreshing_ = asked;
    }
    const auto before = account_->Credentials();
    bool asks_again = false;
    std::optional<ServiceError> failure;
    ServiceAiStatus status;
    try {
        // Asked together: neither answer waits for the other, and the screen shows both at once.
        CancelSource together({cancel});
        // 犀术AI is the official service's: a server of the user's own is not asked for it, and need not know the question.
        const bool has_ai = !before || Kept(before->address) == official_;
        auto offered = std::async(std::launch::async, [&] { return has_ai ? account_->AiStatus(together.token()) : ServiceAiStatus{}; });
        try {
            (void)account_->RefreshAccount(together.token());
        } catch (...) {
            together.Cancel();
            offered.wait();
            throw;
        }
        status = offered.get();
    } catch (...) {
        failure = Failure(std::current_exception());
    }
    const bool was_gone = failure && HasEnded(*failure);
    const auto stored = account_->Credentials();
    const bool has_ended = was_gone && !stored;
    Change([&](ServiceAccountState& state) {
        if (refreshing_ == asked) refreshing_.reset();
        if (asked != session_) return;
        const auto known = before ? before : state.credentials;
        if (known && stored && !known->IsSameAccount(*stored)) {
            // What came may be about the account before, and a failure may come from the change.
            ++session_;
            state.credentials = stored;
            ForgetTheOffer(state);
            asks_again = !is_last;
            if (asks_again || !failure) return;
        }
        if (failure) {
            // Whoever asked did not wait for the answer: a page was closed, or the program ends. Nothing has failed.
            if (!has_ended && (cancel.IsCancelled() || failure->code == "cancelled")) return;
            if (!is_last && failure->IsUnauthorized() && known && stored && known->refresh_token != stored->refresh_token) {
                // The same account was signed out and in again just now.
                asks_again = true;
                return;
            }
            state.error = failure;
            refresh_failure_ = failure;
            if (has_ended) ShowSignedOut(state);
            return;
        }
        if (stored) state.credentials = stored;
        state.ai = status.offer;
        state.ai_allowance = status.allowance;
        state.ai_model = status.model;
        state.ai_checked = true;
        checked_at_ = now_();
        if (refresh_failure_ && state.error == refresh_failure_) state.error.reset();
        refresh_failure_.reset();
    });
    return asks_again;
}

void ServiceAccountModel::SignIn(const ServiceBrowser& browser) {
    const Visits::Visit visit(visits_);
    bool is_done = false;
    Run([&] {
        const std::string address = state().address;
        const auto request = account_->BeginSignIn(address);
        Change([](ServiceAccountState& state) { state.phase = Phase::SigningIn; });
        std::optional<ServiceCredentials> credentials;
        try {
            credentials = account_->CompleteSignIn(request, browser(request.url), device_name_);
        } catch (...) {
            Change([](ServiceAccountState& state) {
                if (state.phase == Phase::SigningIn) state.phase = Phase::SignedOut;
            });
            throw;
        }
        Change([&](ServiceAccountState& state) {
            state.credentials = std::move(credentials);
            ForgetTheOffer(state);
            ++session_;
            ++state.sign_ins;
            state.account_deleted = false;
            state.loaded = true;
            state.phase = Phase::SignedIn;
        });
        is_done = true;
    });
    if (is_done) Refresh();
}

void ServiceAccountModel::ClearError() {
    Change([](ServiceAccountState& state) { state.error.reset(); });
}

bool ServiceAccountModel::DeleteAccount(const std::string& password) {
    const Visits::Visit visit(visits_);
    if (password.empty()) return false;
    bool is_deleted = false;
    Run([&] {
        account_->DeleteAccount(password);
        is_deleted = true;
    });
    if (!is_deleted) return false;
    Change([&](ServiceAccountState& state) {
        ShowSignedOut(state);
        state.account_deleted = true;
    });
    Left();
    return true;
}

bool ServiceAccountModel::ConfirmDeletedOnSite() {
    const Visits::Visit visit(visits_);
    if (state().phase != Phase::SignedIn) return false;
    Run([&] {
        account_->CheckSession();
        auto stored = account_->Credentials();
        Change([&](ServiceAccountState& state) { state.credentials = std::move(stored); });
    });
    if (state().phase != Phase::SignedOut) return false;
    try {
        account_->Forget();
    } catch (const SystemError&) {
        // The sign-in is gone already. This was for what is left besides.
    }
    Change([](ServiceAccountState& state) {
        state.error.reset();
        state.account_deleted = true;
    });
    Left();
    return true;
}

bool ServiceAccountModel::SetImprovement(bool agree) {
    const Visits::Visit visit(visits_);
    bool is_done = false;
    Run([&] {
        account_->SetImprovement(agree);
        Change([&](ServiceAccountState& state) {
            if (state.credentials) state.credentials->improvement = agree;
        });
        is_done = true;
    });
    // An answer that was lost says nothing of the choice: the service may have it all the same.
    // What is shown is to be what the service holds to, so it is asked.
    if (!is_done && state().phase == Phase::SignedIn) Refresh();
    return is_done;
}

bool ServiceAccountModel::ForgetConversations() {
    const Visits::Visit visit(visits_);
    bool is_gone = false;
    Run([&] {
        account_->ForgetConversations();
        is_gone = true;
    });
    return is_gone;
}

bool ServiceAccountModel::UseServer(const std::string& text) {
    const Visits::Visit visit(visits_);
    std::string next;
    try {
        next = Trimmed(text).empty() ? official_ : service_address::Normalize(text, plain_);
    } catch (const ServiceError& refusal) {
        Change([&](ServiceAccountState& state) {
            if (!state.busy) state.error = refusal;
        });
        return false;
    }
    bool is_same = false, has_left = false, is_done = false;
    Run([&] {
        if (next == state().address) {
            is_same = true;
            return;
        }
        // Throws while the store does not open: a sign-in may be there unseen, and it would
        // come back later as a session at the old address.
        if (account_->Stored()) {
            account_->SignOut();
            has_left = true;
        }
        if (listener_.save_address) listener_.save_address(next == official_ ? std::nullopt : std::optional<std::string>(next));
        is_done = true;
    });
    if (is_same) return true;
    if (has_left || is_done) {
        Change([&](ServiceAccountState& state) {
            ShowSignedOut(state);
            if (!is_done) return;
            state.address = next;
            state.account_deleted = false;
        });
    }
    if (has_left) Left();
    return is_done;
}

void ServiceAccountModel::SignOut() {
    const Visits::Visit visit(visits_);
    bool is_done = false;
    Run([&] {
        account_->SignOut();
        is_done = true;
    });
    if (!is_done) return;
    Change([&](ServiceAccountState& state) { ShowSignedOut(state); });
    Left();
}

} // namespace xsime::service
