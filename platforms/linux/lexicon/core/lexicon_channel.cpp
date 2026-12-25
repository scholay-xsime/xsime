#include "lexicon_channel.hpp"
#include <cerrno>
#include <cstring>
#include <sys/socket.h>
#include <unistd.h>

namespace rimes::lexicon::channel {
bool Send(int socket, std::string_view text, int descriptor) {
    std::string line(text);
    line += '\n';
    iovec data{line.data(), line.size()};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))]{};
    msghdr message{};
    message.msg_iov = &data;
    message.msg_iovlen = 1;
    if (descriptor >= 0) {
        message.msg_control = control;
        message.msg_controllen = sizeof(control);
        auto* header = CMSG_FIRSTHDR(&message);
        header->cmsg_level = SOL_SOCKET;
        header->cmsg_type = SCM_RIGHTS;
        header->cmsg_len = CMSG_LEN(sizeof(int));
        std::memcpy(CMSG_DATA(header), &descriptor, sizeof(int));
    }
    ssize_t sent;
    do sent = sendmsg(socket, &message, MSG_NOSIGNAL); while (sent < 0 && errno == EINTR);
    return sent == static_cast<ssize_t>(line.size());
}
Input Reader::Read(int socket, const std::function<void(const std::string&)>& use, int* descriptor) {
    char bytes[1024];
    iovec data{bytes, sizeof(bytes)};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))]{};
    msghdr message{};
    message.msg_iov = &data;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof(control);
    const auto count = recvmsg(socket, &message, MSG_CMSG_CLOEXEC);
    if (count < 0 && (errno == EINTR || errno == EAGAIN)) return Input::Waiting;
    if (count <= 0) return Input::Closed;
    for (auto* header = CMSG_FIRSTHDR(&message); header; header = CMSG_NXTHDR(&message, header)) {
        if (header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS) continue;
        int received = -1;
        std::memcpy(&received, CMSG_DATA(header), sizeof(int));
        if (descriptor && *descriptor < 0) *descriptor = received;
        else close(received);
    }
    pending_.append(bytes, static_cast<std::size_t>(count));
    for (auto end = pending_.find('\n'); end != pending_.npos; end = pending_.find('\n')) {
        const auto line = pending_.substr(0, end);
        pending_.erase(0, end + 1);
        use(line);
    }
    return pending_.size() > kLineLimit ? Input::Closed : Input::More;
}
} // namespace rimes::lexicon::channel
