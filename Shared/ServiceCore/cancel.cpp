#include "cancel.hpp"
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

namespace xsime::service {

struct CancelState {
    std::mutex mutex;
    std::condition_variable changed;
    bool is_cancelled = false;
    std::size_t next = 1;
    std::map<std::size_t, std::function<void()>> work;
    /// The one that is running now, and where.
    std::size_t running = 0;
    std::thread::id runner;
};

bool CancelToken::IsCancelled() const {
    if (!state_) return false;
    const std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->is_cancelled;
}

bool CancelToken::Sleep(double seconds) const {
    const auto span = std::chrono::duration<double>(seconds);
    if (!state_) {
        std::this_thread::sleep_for(span);
        return true;
    }
    std::unique_lock<std::mutex> lock(state_->mutex);
    return !state_->changed.wait_for(lock, span, [&] { return state_->is_cancelled; });
}

CancelToken::Registration CancelToken::OnCancel(std::function<void()> work) const {
    Registration registration;
    if (!state_) return registration;
    {
        const std::lock_guard<std::mutex> lock(state_->mutex);
        if (!state_->is_cancelled) {
            registration.state_ = state_;
            registration.id_ = state_->next++;
            state_->work.emplace(registration.id_, std::move(work));
            return registration;
        }
    }
    work();
    return registration;
}

CancelToken::Registration& CancelToken::Registration::operator=(Registration&& other) noexcept {
    if (this != &other) {
        Reset();
        state_ = std::move(other.state_);
        id_ = other.id_;
        other.state_ = nullptr;
    }
    return *this;
}

void CancelToken::Registration::Reset() {
    if (!state_) return;
    {
        std::unique_lock<std::mutex> lock(state_->mutex);
        state_->work.erase(id_);
        if (state_->runner != std::this_thread::get_id()) state_->changed.wait(lock, [&] { return state_->running != id_; });
    }
    state_ = nullptr;
}

CancelSource::CancelSource(const std::vector<CancelToken>& parents) : state_(std::make_shared<CancelState>()) {
    for (const auto& parent : parents)
        parents_.push_back(parent.OnCancel([state = std::weak_ptr<CancelState>(state_)] {
            const auto child = state.lock();
            if (!child) return;
            CancelSource source;
            source.state_ = child;
            source.Cancel();
        }));
}

void CancelSource::Cancel() {
    // Kept here as well: the work may end the last source.
    const auto state = state_;
    std::unique_lock<std::mutex> lock(state->mutex);
    if (state->is_cancelled) return;
    state->is_cancelled = true;
    state->changed.notify_all();
    while (!state->work.empty()) {
        const auto first = state->work.begin();
        const auto work = std::move(first->second);
        state->running = first->first;
        state->runner = std::this_thread::get_id();
        state->work.erase(first);
        lock.unlock();
        work();
        lock.lock();
        state->running = 0;
        state->runner = {};
        state->changed.notify_all();
    }
}

} // namespace xsime::service
