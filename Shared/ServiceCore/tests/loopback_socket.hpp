#pragma once
// A connection to this machine itself, the same on every system.
#include "harness.hpp"
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include <utility>

namespace xsime::service::testing {

class LoopbackSocket {
  public:
#ifdef _WIN32
    using Handle = SOCKET;
    static constexpr Handle kNone = INVALID_SOCKET;
#else
    using Handle = int;
    static constexpr Handle kNone = -1;
#endif
    /// For `Listen`.
    LoopbackSocket() : handle_(Open()) {}
    /// Connects, or is one that nobody answers.
    explicit LoopbackSocket(std::uint16_t port) : handle_(Open()) {
        const auto address = At(port);
        (void)connect(handle_, reinterpret_cast<const sockaddr*>(&address), sizeof address);
    }
    LoopbackSocket(LoopbackSocket&& other) noexcept : handle_(std::exchange(other.handle_, kNone)) {}
    LoopbackSocket(const LoopbackSocket&) = delete;
    LoopbackSocket& operator=(const LoopbackSocket&) = delete;
    ~LoopbackSocket() {
        if (handle_ == kNone) return;
#ifdef _WIN32
        closesocket(handle_);
#else
        close(handle_);
#endif
    }

    /// On a port the system chooses.
    std::uint16_t Listen() {
        auto address = At(0);
        socklen_t length = sizeof address;
        REQUIRE(bind(handle_, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0 && listen(handle_, 16) == 0);
        REQUIRE(getsockname(handle_, reinterpret_cast<sockaddr*>(&address), &length) == 0);
        return ntohs(address.sin_port);
    }
    LoopbackSocket Accept() const { return LoopbackSocket(Known{accept(handle_, nullptr, nullptr)}); }
    /// Adds what comes next. False when the other side has gone.
    bool Read(std::string& to) const {
        char part[4'096];
        const auto count = recv(handle_, part, sizeof part, 0);
        if (count <= 0) return false;
        to.append(part, static_cast<std::size_t>(count));
        return true;
    }
    /// False when the other side has gone.
    bool Say(std::string_view text) const {
        while (!text.empty()) {
#ifdef MSG_NOSIGNAL
            const auto count = send(handle_, text.data(), text.size(), MSG_NOSIGNAL);
#else
            const auto count = send(handle_, text.data(), static_cast<int>(text.size()), 0);
#endif
            if (count <= 0) return false;
            text.remove_prefix(static_cast<std::size_t>(count));
        }
        return true;
    }
    /// Ends the talk in both directions, also for a thread that is reading.
    void Shutdown() const {
#ifdef _WIN32
        shutdown(handle_, SD_BOTH);
#else
        shutdown(handle_, SHUT_RDWR);
#endif
    }

  private:
    struct Known {
        Handle handle;
    };
    explicit LoopbackSocket(Known known) : handle_(known.handle) {}
    static Handle Open() {
#ifdef _WIN32
        static const int started = [] {
            WSADATA data;
            return WSAStartup(MAKEWORD(2, 2), &data);
        }();
        REQUIRE(started == 0);
#endif
        return socket(AF_INET, SOCK_STREAM, 0);
    }
    static sockaddr_in At(std::uint16_t port) {
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons(port);
        return address;
    }
    Handle handle_;
};

} // namespace xsime::service::testing
