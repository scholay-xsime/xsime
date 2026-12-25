#pragma once
#include <functional>
#include <optional>
#include <string>
#include <string_view>

// Lines between the input method and its lexicon worker, over one socket pair:
//   -> {"request":"<id>"} or {}   what to do; {} is the daily record
//   <- ready, ready to write      checked and waiting; nothing was opened yet
//   -> go, with the lock          the user dictionaries are closed and yours
//   <- released                   they are closed again
//   <- {"ok":...}                 the result, counts only
namespace rimes::lexicon::channel {
inline constexpr char kReady[] = "ready", kReadyToWrite[] = "ready to write", kGo[] = "go", kReleased[] = "released";
inline constexpr std::size_t kLineLimit = 4096;
bool Send(int socket, std::string_view line, int descriptor = -1); // never raises SIGPIPE
enum class Input { More, Waiting, Closed };
class Reader {
public:
    // One read; passes complete lines on. Closed also for a line that is too long.
    Input Read(int socket, const std::function<void(const std::string&)>& line, int* descriptor = nullptr);
private:
    std::string pending_;
};
} // namespace rimes::lexicon::channel
