#pragma once
// The private connection between rimes-account, which alone holds the sign-in,
// and the programs that use it: one JSON object to a line.
#include <chrono>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>

#include "private_files.hpp"

namespace rimes::account {
using Json = nlohmann::json;

class Handle {
public:
    explicit Handle(int fd = -1) : fd_(fd) {}
    ~Handle() { Reset(); }
    Handle(Handle&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
    Handle& operator=(Handle&& other) noexcept { std::swap(fd_, other.fd_); return *this; }
    int get() const { return fd_; }
    explicit operator bool() const { return fd_ >= 0; }
    void Reset();
private:
    int fd_;
};

// The socket is a file in a folder that only this user can enter, so that nobody else can take
// its place, and a program in a sandbox or a container does not find it: $XDG_RUNTIME_DIR, or
// else the user's data folder. The lock beside it keeps rimes-account single; it goes with the
// process, however that ends, and a socket that a dead one left behind is then replaced.
class Listener {
public:
    ~Listener() { Close(); }
    // Empty while another one is there. Throws when there is no safe place.
    static std::unique_ptr<Listener> Open();
    int get() const { return handle_.get(); }
    Handle Accept(); // empty for a stranger
    void Close();    // nobody can come any more; no other one begins before this process ends
private:
    explicit Listener(const std::filesystem::path& folder);
    runtime::PrivateDirectory folder_;
    Handle place_, handle_;
    std::optional<runtime::FileLock> lock_;
};
Handle Connect(); // empty when nobody answers

class Line {
public:
    explicit Line(Handle handle) : handle_(std::move(handle)) {}
    // Any thread. False once the other side is gone or takes nothing for five seconds.
    bool Send(const Json& message);
    enum class Got { Message, Nothing, Closed };
    // One thread. Waits no longer than `patience`.
    Got Next(Json& message, std::chrono::milliseconds patience);
    void Shutdown();
private:
    Handle handle_;
    std::mutex sending_;
    std::string pending_;
    std::size_t searched_ = 0;
};
} // namespace rimes::account
