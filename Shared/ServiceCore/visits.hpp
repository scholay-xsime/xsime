#pragma once
// Who is inside an object right now, so that closing it can wait for them.
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

namespace xsime::service {

class Visits {
  public:
    /// From here to the end of the block the calling thread is inside. Goes before everything else
    /// in a method, so that it ends last.
    class Visit {
      public:
        explicit Visit(Visits& visits) : visits_(visits) {
            const std::lock_guard<std::mutex> lock(visits_.mutex_);
            ++visits_.inside_[std::this_thread::get_id()];
        }
        ~Visit() {
            const std::lock_guard<std::mutex> lock(visits_.mutex_);
            const auto mine = visits_.inside_.find(std::this_thread::get_id());
            if (--mine->second > 0) return;
            visits_.inside_.erase(mine);
            visits_.changed_.notify_all();
        }
        Visit(const Visit&) = delete;
        Visit& operator=(const Visit&) = delete;

      private:
        Visits& visits_;
    };

    /// Waits until no other thread is inside. The one that asks may be: it cannot wait for itself.
    void WaitForOthers() {
        std::unique_lock<std::mutex> lock(mutex_);
        changed_.wait(lock, [&] { return inside_.empty() || (inside_.size() == 1 && inside_.count(std::this_thread::get_id()) != 0); });
    }

  private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::map<std::thread::id, int> inside_;
};

} // namespace xsime::service
