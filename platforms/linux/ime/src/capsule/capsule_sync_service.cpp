#include "capsule_sync_service.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fcitx {
namespace {
using rimes::capsule::cloud::Json;
using rimes::capsule::cloud::Phase;
constexpr std::uint64_t kSecond = 1000000;
constexpr std::uint64_t kFirstStart = kSecond; // the lock state is known by then
constexpr std::uint64_t kLongestPause = 300 * kSecond;

std::string HelperProgram() {
    if (const char* path = std::getenv("RIMES_CAPSULE_SYNC"); path && *path) return path;
    return access(RIMES_INSTALLED_CAPSULE_SYNC, X_OK) == 0 ? RIMES_INSTALLED_CAPSULE_SYNC : RIMES_BUILD_CAPSULE_SYNC;
}
std::uint64_t Now() { return now(CLOCK_MONOTONIC); }
} // namespace

CapsuleSyncService::CapsuleSyncService(EventLoop& loop, const std::filesystem::path& library,
                                       std::function<void(bool)> notify)
    : loop_(loop), library_(library), store_(library), notify_(std::move(notify)) {
    timer_ = loop.addTimeEvent(CLOCK_MONOTONIC, Now() + kFirstStart, 1000, [this](EventSourceTime*, uint64_t) {
        Tick();
        return true;
    });
    timer_->setEnabled(false);
    if (store_.Exists()) {
        status_.phase = Phase::Idle;
        status_.configured = true;
        status_.message = "等待同步";
        start_at_ = Now() + kFirstStart;
        Schedule(kFirstStart);
    }
    reported_ = status_;
}

CapsuleSyncService::~CapsuleSyncService() {
    // The helper ends by itself once its input closes; never wait for it.
    helper_.events.reset();
    if (helper_.fd >= 0) close(helper_.fd);
}

void CapsuleSyncService::SetPaused(bool paused) {
    if (paused_ == paused) return;
    paused_ = paused;
    Send({{"op", paused ? "pause" : "resume"}});
}

void CapsuleSyncService::SyncNow() {
    if (!status_.configured) return;
    if (helper_.fd < 0) Start();
    Send({{"op", "now"}});
    Report();
}

void CapsuleSyncService::Choose(const std::string& folder) {
    ++request_;
    status_.choosing = true;
    status_.error.clear();
    off_at_ = 0;
    if (stuck_ || helper_.closed) Retire(0);
    if (helper_.fd >= 0 || Start()) Send({{"op", "choose"}, {"path", folder}, {"request", request_}});
    else Answer("同步程序无法启动，请重新安装 XSIME");
    Report();
}

void CapsuleSyncService::TurnOff() {
    if (status_.choosing) Answer("同步已关闭");
    start_at_ = 0;
    if (helper_.fd >= 0 && !stuck_ && !helper_.closed) {
        Send({{"op", "off"}});
        off_at_ = Now() + 2 * kSecond;
        Schedule(2 * kSecond);
    } else {
        Retire(0);
        ForgetChoice();
    }
    Report();
}

void CapsuleSyncService::ForgetChoice() {
    off_at_ = start_at_ = 0;
    const auto request = status_.request;
    status_ = {};
    status_.request = request;
    try {
        store_.Remove();
    } catch (const std::exception&) {
        status_.configured = true;
        status_.phase = Phase::Failed;
        status_.message = "无法停用同步，请检查本机目录权限";
    }
}

bool CapsuleSyncService::Start() {
    start_at_ = 0;
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) != 0) return false;
    const auto program = HelperProgram();
    const auto library = library_.string();
    std::array<char*, 5> arguments{const_cast<char*>("rimes-capsule-sync"), const_cast<char*>("--library"),
        const_cast<char*>(library.c_str()), paused_ ? const_cast<char*>("--paused") : nullptr, nullptr};
    const pid_t pid = fork();
    if (pid == 0) {
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, nullptr);
        if (dup2(pair[1], STDIN_FILENO) < 0 || dup2(pair[1], STDOUT_FILENO) < 0) _exit(127);
        syscall(SYS_close_range, 3U, ~0U, 0U);
        execv(program.c_str(), arguments.data());
        _exit(127);
    }
    close(pair[1]);
    if (pid < 0) {
        close(pair[0]);
        return false;
    }
    fcntl(pair[0], F_SETFL, fcntl(pair[0], F_GETFL, 0) | O_NONBLOCK);
    helper_ = {};
    helper_.pid = pid;
    helper_.fd = pair[0];
    helper_.events = loop_.addIOEvent(pair[0], IOEventFlag::In, [this](EventSourceIO*, int, IOEventFlags) {
        Read();
        return true;
    });
    return true;
}

// Gives up the current helper. It gets patience_us to finish its step.
void CapsuleSyncService::Retire(std::uint64_t patience_us) {
    stuck_ = false;
    if (helper_.fd < 0) return;
    helper_.events.reset();
    close(helper_.fd);
    if (patience_us == 0) kill(helper_.pid, SIGKILL);
    endings_.push_back({helper_.pid, Now() + std::max(patience_us, kSecond)});
    helper_ = {};
    Schedule(100000);
}

void CapsuleSyncService::Send(const Json& line) {
    if (helper_.fd < 0 || helper_.closed) return;
    const auto bytes = line.dump(-1, ' ', false, Json::error_handler_t::replace) + "\n";
    if (send(helper_.fd, bytes.data(), bytes.size(), MSG_DONTWAIT | MSG_NOSIGNAL) !=
        static_cast<ssize_t>(bytes.size())) {
        helper_.closed = true;
        Schedule(0);
    }
}

void CapsuleSyncService::Read() {
    std::array<char, 8192> block{};
    for (;;) {
        const auto count = recv(helper_.fd, block.data(), block.size(), MSG_DONTWAIT);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (count > 0) helper_.incoming.append(block.data(), static_cast<std::size_t>(count));
        if (count <= 0 || helper_.incoming.size() > 64 * 1024) {
            // Its own event source must not be freed inside this callback.
            helper_.closed = true;
            helper_.events->setEnabled(false);
            Schedule(0);
            break;
        }
        for (auto end = helper_.incoming.find('\n'); end != std::string::npos; end = helper_.incoming.find('\n')) {
            const auto line = helper_.incoming.substr(0, end);
            helper_.incoming.erase(0, end + 1);
            Receive(line);
        }
    }
}

void CapsuleSyncService::Receive(const std::string& line) {
    helper_.spoke = true;
    const auto value = Json::parse(line, nullptr, false);
    if (!value.is_object()) return;
    bool changed = false;
    try {
        if (value.contains("answer")) {
            if (value.at("answer") == request_ && status_.choosing) Answer(value.at("error"));
        } else if (const auto next = rimes::capsule::cloud::DecodeStatus(value.at("status"))) {
            const auto request = status_.request;
            const auto error = status_.error;
            const bool choosing = status_.choosing;
            status_ = *next;
            status_.request = request;
            status_.error = error;
            status_.choosing = choosing;
            stuck_ = value.at("stuck");
            changed = value.at("changed");
            if (status_.phase == Phase::Synced) failures_ = 0;
        }
    } catch (const Json::exception&) {
        return;
    }
    Report(changed);
}

void CapsuleSyncService::Answer(const std::string& error) {
    status_.choosing = false;
    status_.request = request_;
    status_.error = error;
}

void CapsuleSyncService::Report(bool changed) {
    if (status_ == reported_ && !changed) return;
    reported_ = status_;
    notify_(changed);
}

void CapsuleSyncService::Schedule(std::uint64_t delay_us) {
    const auto when = Now() + delay_us;
    if (timer_at_ && timer_at_ <= when) return;
    timer_at_ = when;
    timer_->setTime(when);
    timer_->setOneShot();
}

void CapsuleSyncService::Tick() {
    timer_at_ = 0;
    const auto time = Now();
    if (helper_.closed) {
        const bool spoke = helper_.spoke;
        Retire(3 * kSecond);
        if (status_.choosing) Answer(spoke ? "同步程序意外退出，请重试" : "同步程序无法启动，请重新安装 XSIME");
        if (!store_.Exists()) {
            const auto request = status_.request;
            const auto error = status_.error;
            status_ = {};
            status_.request = request;
            status_.error = error;
            off_at_ = 0;
        } else if (!off_at_) {
            if (!spoke) {
                status_.phase = Phase::Failed;
                status_.message = "同步程序无法启动，请重新安装 XSIME";
            } else if (status_.phase == Phase::Syncing) {
                status_.phase = Phase::Idle;
                status_.message = "等待同步";
            }
            start_at_ = time + std::min(kLongestPause, (5 * kSecond) << std::min(failures_++, 6U));
        }
    }
    if (off_at_ && time >= off_at_) {
        Retire(0);
        ForgetChoice();
    }
    if (start_at_ && time >= start_at_) Start();
    for (auto ending = endings_.begin(); ending != endings_.end();) {
        const auto ended = waitpid(ending->pid, nullptr, WNOHANG);
        if (ended == ending->pid || (ended < 0 && errno == ECHILD)) {
            ending = endings_.erase(ending);
            continue;
        }
        if (time >= ending->kill_at) {
            // A process inside a dead drive survives even this until the
            // drive answers. It has no open socket and cannot write the choice.
            kill(ending->pid, SIGKILL);
            ending->kill_at = time + 60 * kSecond;
        }
        ++ending;
    }
    if (!endings_.empty()) Schedule(kSecond);
    for (const auto at : {start_at_, off_at_})
        if (at) Schedule(at > time ? at - time : 0);
    Report();
}

} // namespace fcitx
