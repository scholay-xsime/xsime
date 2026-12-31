#include "buffer_protocol.hpp"
#include "capsule_hash.hpp"
#include "mailbox_buffer_client.hpp"
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
namespace rimes::mailbox {
namespace {
void Need(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}
std::string SendReceipt(const Json& identity, const std::function<bool()>& current);
} // namespace
std::string ReceiveInBuffer(const Json& thread, const std::string& message,
                            const std::function<bool()>& current) {
    return SendReceipt({{"thread", thread.at("id")},
                        {"message", message},
                        {"module", Module(thread)},
                        {"revision", Revision(thread)}},
                       current);
}
std::string ReceiveMailInBuffer(const std::string& account_id, std::uint32_t uid,
                                const std::string& text, const std::function<bool()>& current) {
    std::string thread = account_id;
    for (auto& c : thread)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return SendReceipt({{"thread", thread},
                        {"message", std::to_string(uid)},
                        {"module", "mail"},
                        {"revision", rimes::capsule::Sha256Hex(text)}},
                       current);
}
namespace {
struct Link {
    int value;
    ~Link() { close(value); }
};
// The socket of the Buffer in the input method, of this user only.
int Connect() {
    std::string path;
    if (const auto* value = std::getenv("RIMES_BUFFER_SOCKET"); value && *value)
        path = value;
    else if (const auto* value = std::getenv("XDG_RUNTIME_DIR"); value && *value)
        path = std::string(value) + "/rimes-buffer.sock";
    else
        path = "/tmp/rimes-buffer-" + std::to_string(geteuid()) + ".sock";
    struct stat info {};
    Need(!lstat(path.c_str(), &info) && S_ISSOCK(info.st_mode) && info.st_uid == geteuid() &&
             (info.st_mode & 0077) == 0,
         "请先启动 Fcitx5 并启用犀术IME");
    const int socket_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    Need(socket_fd >= 0, "无法连接缓冲区");
    Link owner{socket_fd};
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    Need(path.size() < sizeof(address.sun_path), "缓冲区地址过长");
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    const int connected =
        connect(socket_fd, reinterpret_cast<sockaddr*>(&address), sizeof(address));
    Need(connected == 0, "缓冲区暂时无法连接，请重试");
    ucred peer{};
    socklen_t length = sizeof(peer);
    Need(!getsockopt(socket_fd, SOL_SOCKET, SO_PEERCRED, &peer, &length) && peer.uid == geteuid(),
         "缓冲区身份校验失败");
    owner.value = -1; // the caller's now
    return socket_fd;
}
void Send(int socket_fd, const Json& command, const std::function<bool()>& current) {
    std::string frame;
    Need(rimes::buffer::EncodeFrame(command.dump(), &frame), "收件请求过长");
    Need(current() && send(socket_fd, frame.data(), frame.size(), MSG_NOSIGNAL) ==
                          static_cast<ssize_t>(frame.size()),
         "接收已取消或连接中断");
}
// What the Buffer says, one message after the other, until `handle` has its answer or the time is over.
bool Listen(int socket_fd, const std::function<bool()>& current, int seconds,
            const std::function<bool(const Json&)>& handle) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    std::string incoming;
    while (current() && std::chrono::steady_clock::now() < deadline) {
        pollfd wait{socket_fd, POLLIN, 0};
        const auto ready = poll(&wait, 1, 50);
        if (ready < 0 && errno == EINTR)
            continue;
        Need(ready >= 0, "缓冲区连接中断");
        if (!ready)
            continue;
        char bytes[16384];
        const auto size = recv(socket_fd, bytes, sizeof(bytes), 0);
        if (size < 0 && (errno == EINTR || errno == EAGAIN))
            continue;
        Need(size > 0 && incoming.size() + size <= rimes::buffer::kMaxFrameBytes + 16384,
             "缓冲区连接中断或响应过大");
        incoming.append(bytes, size);
        while (incoming.size() >= 4) {
            std::uint32_t count = 0;
            Need(rimes::buffer::DecodeFrameHeader(incoming.data(), &count), "缓冲区响应无效");
            if (incoming.size() < count + 4)
                break;
            const auto value = Json::parse(incoming.substr(4, count));
            incoming.erase(0, count + 4);
            if (handle(value))
                return true;
        }
    }
    return false;
}
std::string SendReceipt(const Json& identity, const std::function<bool()>& current) {
    const Link link{Connect()};
    Send(link.value, {{"v", 1}, {"op", "status"}}, current);
    const auto request = rimes::capsule::NewUuidV4();
    bool sent = false;
    std::string answer;
    const bool answered = Listen(link.value, current, 10, [&](const Json& value) {
        if (!sent && value.value("type", "") == "snapshot") {
            Need(!value.value("secure", true) && !value.value("password_field", true),
                 "当前输入状态无法接收，请返回普通输入框后重试");
            if (value.value("mailbox_scope", "").empty())
                return false;
            Json command = identity;
            command["v"] = 1;
            command["op"] = "receive_mailbox";
            command["id"] = request;
            command["scope"] = value.at("mailbox_scope");
            command["generation"] = value.at("generation");
            Send(link.value, command, current);
            sent = true;
        } else if (value.value("type", "") == "mailbox_result" && value.value("id", "") == request) {
            if (!value.value("ok", false))
                throw std::runtime_error(value.value("message", "未能加入缓冲区"));
            answer = value.at("message");
            return true;
        }
        return false;
    });
    if (!answered)
        throw std::runtime_error("接收已取消或超时，请刷新收件状态后重试");
    return answer;
}
} // namespace
// The same question every window of the Buffer asks; nothing is changed by it.
std::string BufferText(const std::function<bool()>& current) {
    const Link link{Connect()};
    Send(link.value, {{"v", 1}, {"op", "status"}}, current);
    std::string text;
    const bool answered = Listen(link.value, current, 3, [&](const Json& value) {
        if (value.value("type", "") != "snapshot")
            return false;
        Need(!value.value("secure", true) && !value.value("password_field", true),
             "当前是受保护的输入，无法取用");
        text = value.value("staged_text", "");
        return true;
    });
    Need(answered, "缓冲区没有应答，请重试");
    return text;
}
} // namespace rimes::mailbox
