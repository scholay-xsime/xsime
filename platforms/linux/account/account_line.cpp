#include "account_line.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

namespace rimes::account {
namespace {
constexpr std::size_t kLongest = 4 * 1024 * 1024; // a whole answer, or a question with pictures

constexpr char kSocket[] = "socket";

// Every program has to come to the same answer, also one that was started without $XDG_RUNTIME_DIR.
std::filesystem::path Folder() {
    const auto root = runtime::UserRoot().lexically_normal();
    const char* given = std::getenv("XDG_RUNTIME_DIR");
    for (const std::filesystem::path place : {std::string(given ? given : ""), "/run/user/" + std::to_string(geteuid())}) {
        std::error_code error;
        const auto real = place.is_absolute() ? std::filesystem::canonical(place, error) : std::filesystem::path();
        struct stat status {};
        // Where others can write, they could put a folder of their own in the way.
        if (real.empty() || error || stat(real.c_str(), &status) != 0 || status.st_uid != geteuid() || (status.st_mode & 022) != 0) continue;
        return real / ("xsime-account-" + runtime::Sha256(root.string()).substr(0, 16));
    }
    return root / "service/run";
}
Handle Place(const std::filesystem::path& folder) { return Handle(open(folder.c_str(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)); }
// By the folder that is held open: a path of any length has room in it.
sockaddr_un Address(const Handle& place) {
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::snprintf(address.sun_path, sizeof address.sun_path, "/proc/self/fd/%d/%s", place.get(), kSocket);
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

Listener::Listener(const std::filesystem::path& folder) : folder_(folder), place_(Place(folder)) {}
std::unique_ptr<Listener> Listener::Open() {
    std::unique_ptr<Listener> listener(new Listener(Folder()));
    const auto& place = listener->place_;
    for (const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);;) {
        try {
            listener->lock_.emplace(listener->folder_.Lock(false, "lock"));
            break;
        } catch (const runtime::StorageBusy&) {}
        // With its socket the other one is there to stay. Without, it is about to end.
        if (faccessat(place.get(), kSocket, F_OK, AT_SYMLINK_NOFOLLOW) == 0 || std::chrono::steady_clock::now() >= end) return nullptr;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    unlinkat(place.get(), kSocket, 0);
    auto handle = Socket();
    const auto address = Address(place);
    if (!handle || bind(handle.get(), reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0 || listen(handle.get(), 16) != 0)
        throw std::runtime_error("The account's socket cannot be made");
    listener->handle_ = std::move(handle);
    return listener;
}
void Listener::Close() {
    if (!handle_) return;
    unlinkat(place_.get(), kSocket, 0);
    handle_.Reset();
}
Handle Connect() {
    try {
        const runtime::PrivateDirectory folder(Folder()); // this user's own, or it throws
        const auto place = Place(folder.Path());
        const auto address = Address(place);
        auto handle = Socket();
        if (handle && connect(handle.get(), reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0 && IsThisUser(handle.get())) return handle;
    } catch (const std::exception&) {}
    return Handle();
}
Handle Listener::Accept() {
    Handle handle(accept4(handle_.get(), nullptr, nullptr, SOCK_CLOEXEC));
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
