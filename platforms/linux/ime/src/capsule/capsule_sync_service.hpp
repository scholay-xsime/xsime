#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <sys/types.h>
#include <vector>

#include <fcitx-utils/event.h>

#include "cloud_status.hpp"

namespace fcitx {

// Keeps rimes-capsule-sync running while a cloud folder is chosen, with or
// without a Capsule window. Runs on the Fcitx event loop and never opens the
// cloud folder: a network drive that hangs holds only the helper, and nothing
// here waits for the helper.
class CapsuleSyncService {
public:
    using SyncStatus = rimes::capsule::cloud::SyncStatus;
    // changed: the pass wrote or removed local entries.
    CapsuleSyncService(EventLoop& loop, const std::filesystem::path& library, std::function<void(bool changed)> notify);
    ~CapsuleSyncService();
    CapsuleSyncService(const CapsuleSyncService&) = delete;
    CapsuleSyncService& operator=(const CapsuleSyncService&) = delete;

    const SyncStatus& status() const { return status_; }
    pid_t HelperPid() const { return helper_.pid; }
    void SetPaused(bool paused); // locked screen
    void SyncNow();
    // The answer arrives as status().request and status().error.
    void Choose(const std::string& folder);
    void TurnOff();

private:
    struct Helper {
        pid_t pid = 0;
        int fd = -1;
        std::unique_ptr<EventSourceIO> events;
        std::string incoming;
        bool spoke = false, closed = false;
    };
    struct Ending {
        pid_t pid;
        std::uint64_t kill_at;
    };
    bool Start();
    void Retire(std::uint64_t patience_us);
    void Send(const rimes::capsule::cloud::Json& line);
    void Read();
    void Receive(const std::string& line);
    void Answer(const std::string& error);
    void ForgetChoice();
    void Report(bool changed = false);
    void Schedule(std::uint64_t delay_us);
    void Tick();

    EventLoop& loop_;
    std::filesystem::path library_;
    rimes::capsule::cloud::ChoiceStore store_;
    std::function<void(bool)> notify_;
    Helper helper_;
    std::vector<Ending> endings_;
    std::unique_ptr<EventSourceTime> timer_;
    std::uint64_t start_at_ = 0, off_at_ = 0, timer_at_ = 0;
    std::uint64_t request_ = 0;
    unsigned failures_ = 0;
    bool paused_ = false, stuck_ = false;
    SyncStatus status_, reported_;
};

} // namespace fcitx
