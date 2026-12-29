#include "account_line.hpp"
#include "private_files.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

namespace rimes::account {
namespace {
constexpr std::size_t kLongest = 4 * 1024 * 1024; // a whole answer, or a question with pictures

struct Address {
    sockaddr_un value{};
    socklen_t size = 0;
};
Address Name() {
    const auto name = "org.scholay.rimes.account." + runtime::Sha256(runtime::UserRoot().lexically_normal().string()).substr(0, 32);
    Address address;
    address.value.sun_family = AF_UNIX;
    std::memcpy(address.value.sun_path + 1, name.data(), name.size()); // the zero in front makes it abstract
    address.size = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + name.size());
    return address;
}
Handle Socket() {
    Handle handle(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0));
    const timeval patience{5, 0};
    if (handle) setsockopt(handle.get(), SOL_SOCKET, SO_SNDTIMEO, &patience, sizeof patience);
    return handle;
}
bool IsThisUser(int fd) {
    ucred peer{};
    socklen_t size = sizeof peer;
    return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 && peer.uid == geteuid();
}
} // namespace

void Handle::Reset() {
    if (fd_ >= 0) close(std::exchange(fd_, -1));
}

Handle Listen() {
    auto handle = Socket();
    const auto name = Name();
    if (!handle || bind(handle.get(), reinterpret_cast<const sockaddr*>(&name.value), name.size) != 0 || listen(handle.get(), 16) != 0) return Handle();
    return handle;
}
Handle Connect() {
    auto handle = Socket();
    const auto name = Name();
    if (!handle || connect(handle.get(), reinterpret_cast<const sockaddr*>(&name.value), name.size) != 0 || !IsThisUser(handle.get())) return Handle();
    return handle;
}
Handle Accept(const Handle& listener) {
    Handle handle(accept4(listener.get(), nullptr, nullptr, SOCK_CLOEXEC));
    const timeval patience{5, 0};
    if (handle) setsockopt(handle.get(), SOL_SOCKET, SO_SNDTIMEO, &patience, sizeof patience);
    return handle && IsThisUser(handle.get()) ? std::move(handle) : Handle();
}

bool Line::Send(const Json& message) {
    const auto bytes = message.dump(-1, ' ', false, Json::error_handler_t::replace) + "\n";
    if (bytes.size() > kLongest) return false;
    const std::lock_guard<std::mutex> lock(sending_);
    for (std::size_t sent = 0; sent < bytes.size();) {
        const auto count = send(handle_.get(), bytes.data() + sent, bytes.size() - sent, MSG_NOSIGNAL);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            Shutdown(); // half a line may be on its way: nothing can follow it
            return false;
        }
        sent += static_cast<std::size_t>(count);
    }
    return true;
}

Line::Got Line::Next(Json& message, std::chrono::milliseconds patience) {
    const auto end = std::chrono::steady_clock::now() + patience;
    for (;;) {
        if (const auto found = pending_.find('\n', searched_); found != std::string::npos) {
            message = Json::parse(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(found), nullptr, false);
            pending_.erase(0, found + 1);
            searched_ = 0;
            return message.is_object() ? Got::Message : Got::Closed;
        }
        searched_ = pending_.size();
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count();
        pollfd one{handle_.get(), POLLIN, 0};
        const int ready = poll(&one, 1, static_cast<int>(std::max<decltype(left)>(left, 0)));
        if (ready < 0 && errno == EINTR) continue;
        if (ready == 0) return Got::Nothing;
        std::array<char, 16384> block;
        const auto count = ready < 0 ? -1 : recv(handle_.get(), block.data(), block.size(), 0);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0 || pending_.size() + static_cast<std::size_t>(count) > kLongest) return Got::Closed;
        pending_.append(block.data(), static_cast<std::size_t>(count));
    }
}

void Line::Shutdown() { shutdown(handle_.get(), SHUT_RDWR); }
} // namespace rimes::account
