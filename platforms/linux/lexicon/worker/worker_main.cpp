#include "lexicon_channel.hpp"
#include "rime_dictionaries.hpp"
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
using namespace rimes::lexicon;
// The input method hands over the lock it holds on the user dictionaries. Check
// that it is the lock of this very folder before opening anything.
bool HoldsLock(int descriptor, const std::filesystem::path& user) {
    struct stat inherited{}, expected{};
    return fstat(descriptor, &inherited) == 0 && lstat((user / ".rimes-engine.lock").c_str(), &expected) == 0 &&
           S_ISREG(inherited.st_mode) && S_ISREG(expected.st_mode) && inherited.st_dev == expected.st_dev &&
           inherited.st_ino == expected.st_ino && inherited.st_uid == geteuid() && inherited.st_nlink == 1 &&
           flock(descriptor, LOCK_EX | LOCK_NB) == 0;
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    umask(0077);
    constexpr int kSocket = 0;
    channel::Reader reader;
    std::vector<std::string> lines;
    int lock = -1;
    const auto next = [&]() -> std::string {
        while (lines.empty())
            if (reader.Read(kSocket, [&](const std::string& line) { lines.push_back(line); }, &lock) == channel::Input::Closed)
                throw std::runtime_error("input method gone");
        const auto line = lines.front();
        lines.erase(lines.begin());
        return line;
    };
    Json result;
    try {
        const auto order = Json::parse(next());
        const Storage storage(argv[2]);
        const auto request = order.contains("request") ? Request::Read(storage, order.at("request").get<std::string>()) : Request{};
        Task task(storage, request);
        if (task.Prepare()) {
            RimeDictionaries rime(argv[1], argv[2], argv[3]);
            channel::Send(kSocket, request.Writes() ? channel::kReadyToWrite : channel::kReady);
            if (next() != channel::kGo || !HoldsLock(lock, argv[2])) return 3;
            // From here on the work is finished even if the input method ends.
            task.Run(rime);
            close(lock);
            channel::Send(kSocket, channel::kReleased);
            result = task.Finish();
        } else result = {{"ok", true}, {"idle", true}, {"message", ""}};
    } catch (const std::exception& error) { result = FailureResult(error); }
    channel::Send(kSocket, result.dump());
    return 0;
}
