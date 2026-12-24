#pragma once
// Calling work off: a request that nobody waits for any more, or everything at once when
// the program ends.
#include <functional>
#include <memory>
#include <stdexcept>
#include <vector>

namespace xsime::service {

/// Ends work that was called off. Nothing has failed.
struct CancelledError : std::runtime_error {
    CancelledError() : std::runtime_error("cancelled") {}
};

/// What the work looks at. The default one is never called off.
class CancelToken {
  public:
    CancelToken() = default;

    bool IsCancelled() const;
    void ThrowIfCancelled() const {
        if (IsCancelled()) throw CancelledError();
    }
    /// Waits this long. False when it was called off instead.
    bool Sleep(double seconds) const;

    /// Runs `work` when it is called off, at once when it already is, on the thread that does so.
    /// Destroying the registration waits for a `work` that is running on another thread.
    class Registration {
      public:
        Registration() = default;
        Registration(Registration&& other) noexcept : state_(std::move(other.state_)), id_(other.id_) { other.state_ = nullptr; }
        Registration& operator=(Registration&& other) noexcept;
        ~Registration() { Reset(); }
        void Reset();

      private:
        friend class CancelToken;
        std::shared_ptr<struct CancelState> state_;
        std::size_t id_ = 0;
    };
    [[nodiscard]] Registration OnCancel(std::function<void()> work) const;

  private:
    friend class CancelSource;
    explicit CancelToken(std::shared_ptr<struct CancelState> state) : state_(std::move(state)) {}
    std::shared_ptr<struct CancelState> state_;
};

/// Calls work off. It is also called off when one of the `parents` is.
class CancelSource {
  public:
    explicit CancelSource(const std::vector<CancelToken>& parents = {});
    void Cancel();
    CancelToken token() const { return CancelToken(state_); }

  private:
    std::shared_ptr<struct CancelState> state_;
    std::vector<CancelToken::Registration> parents_;
};

} // namespace xsime::service
