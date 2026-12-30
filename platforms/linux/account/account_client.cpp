#include "account_client.hpp"
#include <array>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace rimes::account {
namespace {
using Clock = std::chrono::steady_clock;
constexpr auto kStep = 50ms;

std::string Program() {
    if (const char* path = std::getenv("RIMES_ACCOUNT"); path && *path) return path;
    return access(RIMES_INSTALLED_ACCOUNT, X_OK) == 0 ? RIMES_INSTALLED_ACCOUNT : RIMES_BUILD_ACCOUNT;
}
// It belongs to the session and not to whoever needed it first.
bool Launch() {
    const auto program = Program();
    std::array<char*, 2> arguments{const_cast<char*>("rimes-account"), nullptr};
    const pid_t child = fork();
    if (child < 0) return false;
    if (child == 0) {
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, nullptr);
        setsid();
        if (fork() != 0) _exit(0);
        const int nothing = open("/dev/null", O_RDWR);
        for (const int fd : {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO}) dup2(nothing, fd);
        syscall(SYS_close_range, 3U, ~0U, 0U);
        if (chdir("/") != 0) _exit(127);
        execv(program.c_str(), arguments.data());
        _exit(127);
    }
    while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {}
    return true;
}
// A connection that was greeted: one that ends itself just now does not greet.
std::unique_ptr<Line> Reach(const std::atomic<bool>& cancelled, bool may_launch = true) {
    const auto end = Clock::now() + 10s;
    auto launch_at = Clock::now();
    while (!cancelled.load() && Clock::now() < end) {
        if (auto handle = Connect()) {
            auto line = std::make_unique<Line>(std::move(handle));
            Json greeting;
            Line::Got got;
            do got = line->Next(greeting, kStep);
            while (got == Line::Got::Nothing && !cancelled.load() && Clock::now() < end);
            if (got == Line::Got::Message) return line;
        } else if (!may_launch) {
            return nullptr;
        } else if (Clock::now() >= launch_at) {
            if (!Launch()) return nullptr;
            launch_at = Clock::now() + 3s;
        }
        std::this_thread::sleep_for(kStep);
    }
    return nullptr;
}
Reply Failure(const char* kind, const char* message) { return {false, {}, kind, kind, message}; }
Reply Cancelled() { return Failure("cancelled", "已取消"); }
Reply Unavailable() { return Failure("unavailable", "账号服务没有启动，请重新安装犀术IME 后再试。"); }
Reply Ask(const std::unique_ptr<Line>& line, const std::string& name, const Json& arguments, const std::atomic<bool>& cancelled, const Hooks& hooks,
          std::chrono::milliseconds limit) {
    const auto end = Clock::now() + limit;
    if (cancelled.load()) return Cancelled();
    if (!line || !line->Send({{"call", name}, {"arguments", arguments}})) return Unavailable();
    for (;;) {
        if (cancelled.load()) return Cancelled();
        if (Clock::now() >= end) return Failure("timeout", "等了太久没有回应，请重试");
        Json message;
        const auto got = line->Next(message, kStep);
        if (got == Line::Got::Nothing) continue;
        if (got == Line::Got::Closed) return Failure("unavailable", "账号服务中断了，请重试。");
        try {
            if (message.contains("progress")) {
                if (hooks.progress) hooks.progress(message["progress"].at("answer"), message["progress"].at("thinking"));
            } else if (message.contains("open")) {
                line->Send({{"opened", hooks.open && hooks.open(message["open"])}});
            } else if (message.contains("error")) {
                const auto& error = message["error"];
                return {false, {}, error.at("kind"), error.at("code"), error.at("message")};
            } else if (message.contains("result")) {
                return {true, message["result"], {}, {}, {}};
            }
        } catch (const Json::exception&) {
            return Unavailable();
        }
    }
}
} // namespace

Reply Call(const std::string& name, const Json& arguments, const std::atomic<bool>& cancelled, const Hooks& hooks, std::chrono::milliseconds limit) {
    return Ask(Reach(cancelled), name, arguments, cancelled, hooks, limit);
}

bool Answer(const std::string& address) {
    const std::atomic<bool> cancelled{false};
    const auto line = Reach(cancelled, false);
    if (!line) return false;
    const auto reply = Ask(line, "answer", {{"address", address}}, cancelled, {}, 10s);
    return reply.ok && reply.result == true;
}

bool Watch(const std::atomic<bool>& cancelled, const std::function<void(const Json&)>& receive, const std::string& what) {
    const auto line = Reach(cancelled);
    if (!line || !line->Send({{"call", "watch"}, {"arguments", {{"for", what}}}})) return false;
    while (!cancelled.load()) {
        Json message;
        const auto got = line->Next(message, kStep);
        if (got == Line::Got::Closed) break;
        if (got == Line::Got::Message && (message.contains("state") || message.contains("phones"))) receive(message);
    }
    return true;
}

std::filesystem::path DevicesFolder() {
    try {
        return runtime::UserRoot() / "service/devices";
    } catch (const std::exception&) {
        return {}; // no folder of the user's
    }
}
bool AreDevicesUsed() {
    std::error_code ignored;
    const auto folder = DevicesFolder();
    return !folder.empty() && std::filesystem::exists(folder, ignored);
}
void KeepDevices() {
    if (AreDevicesUsed()) Launch(); // one that is there already is not disturbed
}
} // namespace rimes::account
