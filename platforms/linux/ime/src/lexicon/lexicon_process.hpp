#pragma once
#include "lexicon_channel.hpp"
#include <filesystem>
#include <sys/types.h>

namespace rimes::linuxime {
// The child that works on the user dictionaries while librime here has let go
// of them. Kill waits for the child's death: only then are the files free.
class LexiconProcess {
public:
    ~LexiconProcess() { Kill(); }
    bool Start(const std::filesystem::path& shared, const std::filesystem::path& user, const std::filesystem::path& log,
               const std::string& order) noexcept;
    int Socket() const { return socket_; }
    bool Go(int lock) const { return lexicon::channel::Send(socket_, lexicon::channel::kGo, lock); }
    lexicon::channel::Input Read(const std::function<void(const std::string&)>& line) { return reader_.Read(socket_, line); }
    void WaitForRelease(int milliseconds) noexcept; // only when the input method ends
    void Kill() noexcept;
private:
    void Close() noexcept;
    lexicon::channel::Reader reader_;
    int socket_ = -1;
    pid_t pid_ = -1;
};
} // namespace rimes::linuxime
