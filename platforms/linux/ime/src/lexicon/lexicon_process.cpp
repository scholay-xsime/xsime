#include "lexicon_process.hpp"
#include <cerrno>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace rimes::linuxime {
bool LexiconProcess::Start(const std::filesystem::path& shared, const std::filesystem::path& user, const std::filesystem::path& log,
                           const std::string& order) noexcept {
    try {
        Kill();
        reader_ = {};
        int pair[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) != 0) return false;
        socket_ = pair[0];
        fcntl(socket_, F_SETFL, O_NONBLOCK);
        const char* program = access(RIMES_INSTALLED_LEXICON_WORKER, X_OK) == 0 ? RIMES_INSTALLED_LEXICON_WORKER : RIMES_BUILD_LEXICON_WORKER;
        std::string values[] = {program, shared.string(), user.string(), log.string()};
        char* arguments[] = {values[0].data(), values[1].data(), values[2].data(), values[3].data(), nullptr};
        posix_spawn_file_actions_t actions;
        int status = posix_spawn_file_actions_init(&actions);
        if (status == 0) {
            status = posix_spawn_file_actions_adddup2(&actions, pair[1], 0);
#if defined(__GLIBC__)
#if __GLIBC_PREREQ(2, 34)
            if (status == 0) status = posix_spawn_file_actions_addclosefrom_np(&actions, 3);
#endif
#endif
            if (status == 0) status = posix_spawn(&pid_, program, &actions, nullptr, arguments, environ);
            posix_spawn_file_actions_destroy(&actions);
        }
        close(pair[1]);
        if (status != 0) {
            pid_ = -1;
            Close();
            return false;
        }
        if (lexicon::channel::Send(socket_, order)) return true;
    } catch (...) {}
    Kill();
    return false;
}
void LexiconProcess::WaitForRelease(int milliseconds) noexcept {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    try {
        for (bool released = false; !released;) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
            pollfd source{socket_, POLLIN, 0};
            if (left <= 0 || poll(&source, 1, static_cast<int>(left)) == 0) return;
            // The records follow within the same moment; the end of the child
            // is what counts.
            if (Read([](const std::string&) {}) == lexicon::channel::Input::Closed) released = true;
        }
    } catch (...) {}
}
void LexiconProcess::Kill() noexcept {
    if (pid_ > 0) {
        kill(pid_, SIGKILL);
        int status = 0;
        while (waitpid(pid_, &status, 0) < 0 && errno == EINTR) {}
        pid_ = -1;
    }
    Close();
}
void LexiconProcess::Close() noexcept {
    if (socket_ >= 0) close(socket_);
    socket_ = -1;
}
} // namespace rimes::linuxime
