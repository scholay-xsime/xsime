#pragma once
// The private connection between rimes-account, which alone holds the sign-in,
// and the programs that use it: one JSON object to a line.
#include <chrono>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>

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

// The name is an abstract one, so nothing is left behind when a process dies, and it can be
// taken only once: that is what keeps rimes-account single. It follows from the user's data
// folder. Whoever answers has to be this user: the system says who that is.
Handle Listen();                     // empty while another one has the name
Handle Connect();                    // empty when nobody answers
Handle Accept(const Handle& listener); // empty for a stranger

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
