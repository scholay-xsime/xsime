#include "sync_server.hpp"
#include "posix_files.hpp"
#include "private_files.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <condition_variable>
#include <map>
#include <mutex>
#include <optional>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <thread>
#include <unistd.h>
#include <utility>

namespace rimes::capsule::cloud {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
namespace sync = capsule_sync;
namespace fs = std::filesystem;

constexpr auto kAfterCloudChange = 750ms;
constexpr auto kAfterLocalChange = 500ms;
constexpr auto kAfterUnlock = 250ms;
constexpr auto kAfterConflict = 1000ms;
constexpr auto kSilentPass = 300ms; // a quick routine pass is not announced
constexpr int kQuickRetries = 10;
constexpr auto kNoAnswer = "云端文件夹没有响应";

// Every step of the engine passes here: proof of life, and the place where a
// pass can stop. The engine is safe to end between any two steps.
class WatchedFiles : public sync::PosixFiles {
public:
    WatchedFiles(std::atomic<std::uint64_t>& steps, const std::atomic<bool>& stop) : steps_(steps), stop_(stop) {}
    sync::Item Inspect(const fs::path& path) override { Step(); return PosixFiles::Inspect(path); }
    std::vector<std::string> List(const fs::path& path) override { Step(); return PosixFiles::List(path); }
    std::string Read(const fs::path& path, std::uint64_t maximum, sync::Place place) override {
        Step();
        return PosixFiles::Read(path, maximum, place);
    }
    void EnsureDirectory(const fs::path& path, sync::Place place) override {
        Step();
        PosixFiles::EnsureDirectory(path, place);
    }
    void Write(const fs::path& path, std::string_view bytes, bool create_only) override {
        Step();
        PosixFiles::Write(path, bytes, create_only);
    }
    void Remove(const fs::path& path) override { Step(); PosixFiles::Remove(path); }
    std::unique_ptr<Guard> Lock(const fs::path& path) override { Step(); return PosixFiles::Lock(path); }
    fs::path Resolve(const fs::path& path) override { Step(); return PosixFiles::Resolve(path); }
    bool Writable(const fs::path& path) override { Step(); return PosixFiles::Writable(path); }

private:
    void Step() {
        ++steps_;
        if (stop_.load()) throw sync::Failure(sync::Error::FileOperation, "已停止");
    }
    std::atomic<std::uint64_t>& steps_;
    const std::atomic<bool>& stop_;
};

struct Job {
    bool choose = false;
    std::uint64_t request = 0;
    Choice choice; // for a new folder only its path
};
struct Outcome {
    enum Kind { Done, Stopped, Occupied, Failed } kind = Failed;
    Job job;
    sync::Result result;
    sync::Error code = sync::Error::FileOperation;
    std::string message;
};

class Server {
public:
    Server(const ServerOptions& options, int input, int output)
        : options_(options), store_(options.library), input_(input), output_(output), paused_(options.paused) {
        events_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        watch_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (events_ < 0) throw std::runtime_error("eventfd unavailable");
    }

    int Run() {
        try {
            choice_ = store_.Load();
            if (choice_) Settle(Phase::Idle, "等待同步");
        } catch (const std::exception&) {
            damaged_ = true;
            Settle(Phase::Failed, "同步设置无法读取，请重新选择文件夹");
        }
        Publish(settled_);
        // Not at once: a new folder may already wait in the input, chosen
        // because the old one hangs.
        if (choice_) Ask(kAfterUnlock);
        // Never joined: a hanging drive may keep it for good.
        std::thread([this] { Work(); }).detach();
        for (;;) {
            if (!Running()) Begin();
            Wait();
            if (!ReadInput()) return Leave(0);
            ReadWatch();
            if (!Finish()) return Leave(0);
            if (!Supervise()) return Leave(1);
        }
    }

private:
    // --- the thread that may block -------------------------------------
    void Work() {
        for (;;) {
            Job job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                wake_.wait(lock, [&] { return job_.has_value(); });
                job = *job_;
            }
            auto outcome = job.choose ? Choose(job) : Pass(job);
            if (stop_.load() && outcome.kind == Outcome::Failed) outcome.kind = Outcome::Stopped;
            outcome.job = std::move(job);
            {
                std::lock_guard<std::mutex> lock(mutex_);
                job_.reset();
                outcome_ = std::move(outcome);
            }
            const std::uint64_t one = 1;
            while (write(events_, &one, sizeof(one)) < 0 && errno == EINTR) {}
        }
    }
    template <class Body> static Outcome Try(Body body) {
        Outcome outcome;
        try {
            body(outcome);
            outcome.kind = Outcome::Done;
        } catch (const runtime::StorageBusy&) {
            outcome.kind = Outcome::Occupied;
        } catch (const sync::Failure& failure) {
            outcome.code = failure.code;
            outcome.message = failure.what();
        } catch (const std::exception&) {
            outcome.message = "云端同步文件操作失败，请检查本机目录权限";
        }
        return outcome;
    }
    Outcome Choose(Job& job) {
        return Try([&](Outcome&) {
            WatchedFiles files(steps_, stop_);
            sync::RootRules rules;
            rules.local_root = options_.library;
            rules.home = options_.home;
            rules.forbidden = options_.forbidden;
            // Linux cannot tell a synced folder from any other one; the folder
            // window says so instead of asking a second time.
            rules.allow_ordinary_folder = true;
            job.choice.folder = sync::ValidateRoot(job.choice.folder, rules, files);
            job.choice.library_id = sync::Engine::PrepareLibrary(job.choice.folder, files);
        });
    }
    Outcome Pass(Job& job) {
        return Try([&](Outcome& outcome) {
            WatchedFiles files(steps_, stop_);
            const auto& choice = job.choice;
            // One folder per library: a pass that hangs in a dead drive must
            // not hold the lock of the folder chosen instead.
            const auto directory = store_.Directory() / choice.library_id;
            const auto one_pass = runtime::PrivateDirectory(directory).Lock(false, "worker.lock");
            // Choosing wrote the marker. An empty mount point has none.
            if (files.Inspect(choice.folder / ".rimes-capsule-sync" / "library.json").kind != sync::ItemKind::File)
                throw sync::Failure(sync::Error::Unavailable, "已设置的文件夹目前不在本机，本机内容没有改动");
            Observe(choice.folder);
            sync::Engine engine({options_.library, choice.folder, sync::StatePath(directory, choice.library_id),
                                 choice.library_id}, files);
            outcome.result = engine.Synchronize();
            Observe(choice.folder);
        });
    }
    // Adding a watch asks the file system, so it belongs to this thread.
    void Observe(const fs::path& folder) {
        if (watch_ < 0) return;
        if (folder != observed_) {
            std::map<int, bool> old;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                old.swap(cloud_watch_);
            }
            for (const auto& [watch, cloud] : old) inotify_rm_watch(watch_, watch);
            observed_ = folder;
        }
        const auto add = [&](const fs::path& path, bool cloud) {
            ++steps_;
            const int watch = inotify_add_watch(watch_, path.c_str(), IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM |
                IN_DELETE | IN_DELETE_SELF | IN_MOVE_SELF | IN_ONLYDIR);
            if (watch < 0) return; // the timer still runs
            std::lock_guard<std::mutex> lock(mutex_);
            cloud_watch_[watch] = cloud;
        };
        add(options_.library / "entries", false);
        for (const auto* name : {"", "v1/entries", "v1/assets", "v1/tombstones"}) add(folder / name, true);
    }

    // --- the thread that never blocks ----------------------------------
    bool Running() {
        std::lock_guard<std::mutex> lock(mutex_);
        return job_.has_value() || outcome_.has_value();
    }
    void Ask(Clock::duration delay) {
        const auto when = Clock::now() + delay;
        if (!due_ || when < *due_) due_ = when;
    }
    void Start(Job job) {
        stop_ = false;
        started_ = moved_ = Clock::now();
        seen_ = steps_.load();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            job_ = std::move(job);
        }
        wake_.notify_one();
    }
    void Begin() {
        if (paused_) return;
        if (requested_) {
            Start(*requested_);
            requested_.reset();
            choosing_ = true;
            return;
        }
        if (!choice_ || !due_ || Clock::now() < *due_) return;
        due_.reset();
        again_ = false;
        announced_ = false;
        Start({false, 0, *choice_});
        if (asked_) Announce();
        asked_ = false;
    }
    void Announce() {
        announced_ = true;
        auto status = settled_;
        status.phase = Phase::Syncing;
        status.message = "正在同步";
        Publish(status);
    }
    void Wait() {
        auto until = Clock::now() + 1h;
        if (Running()) until = Clock::now() + (announced_ || choosing_ ? 1000ms : kSilentPass);
        else if (due_ && !paused_) until = *due_;
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - Clock::now()).count() + 1;
        std::array<pollfd, 3> fds{{{input_, POLLIN, 0}, {events_, POLLIN, 0}, {watch_, POLLIN, 0}}};
        poll(fds.data(), watch_ < 0 ? 2 : 3, static_cast<int>(std::max<long long>(left, 0)));
        std::uint64_t count;
        while (read(events_, &count, sizeof(count)) < 0 && errno == EINTR) {}
    }
    bool ReadInput() {
        for (;;) {
            pollfd ready{input_, POLLIN, 0};
            if (poll(&ready, 1, 0) <= 0) return true;
            std::array<char, 4096> block{};
            const auto count = read(input_, block.data(), block.size());
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) return false;
            pending_.append(block.data(), static_cast<std::size_t>(count));
            if (pending_.size() > 64 * 1024) return false;
            for (auto end = pending_.find('\n'); end != pending_.npos; end = pending_.find('\n')) {
                const auto line = Json::parse(pending_.substr(0, end), nullptr, false);
                pending_.erase(0, end + 1);
                try {
                    if (line.is_object() && !Command(line)) return false;
                } catch (const Json::exception&) {} // not a command of this version
            }
        }
    }
    bool Command(const Json& line) {
        const auto text = [&](const char* key) {
            const auto found = line.find(key);
            return found != line.end() && found->is_string() ? found->get<std::string>() : std::string();
        };
        const auto op = text("op");
        if (op == "now") {
            asked_ = true;
            Ask(0ms);
        } else if (op == "pause") {
            paused_ = true;
            stop_ = true;
            Refuse("屏幕已锁定，请重新选择文件夹");
        } else if (op == "resume") {
            paused_ = false;
            if (choice_) Ask(kAfterUnlock);
        } else if (op == "choose") {
            Job job{true, line.value("request", std::uint64_t{0}), {{}, text("path")}};
            if (paused_) {
                Answer(job.request, "屏幕已锁定，请重新选择文件夹");
                return choice_ || damaged_;
            }
            Refuse("已改选其他文件夹");
            requested_ = std::move(job);
            stop_ = true; // the running pass makes room
        } else if (op == "off") {
            try {
                store_.Remove();
            } catch (const std::exception&) {
                Settle(Phase::Failed, "无法停用同步，请检查本机目录权限");
                Publish(settled_);
                return true;
            }
            return false;
        }
        return true;
    }
    void ReadWatch() {
        if (watch_ < 0) return;
        alignas(inotify_event) std::array<char, 16384> block{};
        for (;;) {
            const auto count = read(watch_, block.data(), block.size());
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) return;
            for (std::size_t at = 0; at + sizeof(inotify_event) <= static_cast<std::size_t>(count);) {
                const auto* event = reinterpret_cast<const inotify_event*>(block.data() + at);
                // Dot names are files on their way, ours and the sync program's.
                const bool finished = !event->len || event->name[0] != '.';
                bool cloud = true;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    const auto found = cloud_watch_.find(event->wd);
                    if (found != cloud_watch_.end()) cloud = found->second;
                }
                if (finished && !(event->mask & IN_IGNORED) && choice_) {
                    if (Running()) again_ = true;
                    else Ask(cloud ? kAfterCloudChange : kAfterLocalChange);
                }
                at += sizeof(inotify_event) + event->len;
            }
        }
    }
    bool Finish() {
        std::optional<Outcome> outcome;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            outcome.swap(outcome_);
        }
        if (!outcome) return true;
        const bool was_stuck = std::exchange(stuck_, false);
        if (outcome->job.choose) {
            choosing_ = false;
            if (outcome->kind != Outcome::Done) {
                if (outcome->kind != Outcome::Stopped) Answer(outcome->job.request, outcome->message);
                if (choice_) Ask(0ms);
                return choice_ || damaged_ || requested_;
            }
            try {
                store_.Save(outcome->job.choice);
            } catch (const std::exception&) {
                Answer(outcome->job.request, "无法保存同步设置，请检查本机目录权限");
                return choice_ || damaged_ || requested_;
            }
            choice_ = outcome->job.choice;
            damaged_ = false;
            settled_ = {};
            Settle(Phase::Idle, "等待同步");
            Publish(settled_);
            Answer(outcome->job.request, "");
            asked_ = true;
            Ask(0ms);
            return true;
        }
        Ask(options_.every);
        if (again_) Ask(kAfterCloudChange);
        bool changed = false;
        if (outcome->kind == Outcome::Done) {
            retries_ = 0;
            occupied_.reset();
            const auto& result = outcome->result;
            settled_.synced_at = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            settled_.conflicts = result.conflicts;
            settled_.deferred = result.deferred;
            Settle(Phase::Synced, sync::CompletionMessage(result));
            changed = result.downloaded > 0 || result.deleted > 0;
        } else if (outcome->kind == Outcome::Occupied) {
            // Another login session, or a helper that cannot be ended yet.
            if (!occupied_) occupied_ = Clock::now();
            const bool late = Clock::now() - *occupied_ > options_.quiet;
            if (late) Settle(Phase::Unavailable, "上一次同步还没有结束，云端文件夹可能没有响应");
            Ask(kAfterConflict);
            if (!late && !announced_) return true;
        } else if (outcome->kind == Outcome::Failed) {
            const bool moving = outcome->code == sync::Error::Conflict;
            if (moving && ++retries_ <= kQuickRetries) Ask(kAfterConflict);
            const bool gone = outcome->code == sync::Error::Unavailable || outcome->code == sync::Error::InvalidRoot;
            Settle(gone ? Phase::Unavailable : Phase::Failed, outcome->message);
        } else {
            Ask(0ms); // stopped for a lock or a new folder
        }
        if (outcome->kind != Outcome::Stopped || announced_ || was_stuck) Publish(settled_, changed);
        return true;
    }
    // False when only a new process can go on.
    bool Supervise() {
        if (!Running()) return true;
        const auto now = Clock::now();
        const auto steps = steps_.load();
        if (steps != seen_) {
            seen_ = steps;
            moved_ = now;
            if (std::exchange(stuck_, false)) Announce();
        }
        if (!choosing_ && !announced_ && now - started_ >= kSilentPass) Announce();
        if (now - moved_ < options_.quiet) return true;
        if (choosing_) {
            std::lock_guard<std::mutex> lock(mutex_);
            if (job_) Answer(job_->request, std::string(kNoAnswer) + "，请检查网络或挂载后重新选择");
            return false;
        }
        if (requested_) {
            Answer(requested_->request, std::string("原来的") + kNoAnswer + "，请重新选择");
            return false;
        }
        if (!std::exchange(stuck_, true)) {
            announced_ = true;
            auto status = settled_;
            status.phase = Phase::Unavailable;
            status.message = std::string(kNoAnswer) + "，恢复后会自动继续";
            Publish(status);
        }
        return true;
    }
    void Refuse(const std::string& reason) {
        if (choosing_) {
            std::lock_guard<std::mutex> lock(mutex_);
            if (job_ && job_->choose) Answer(job_->request, reason);
        }
        if (requested_) Answer(requested_->request, reason);
        requested_.reset();
    }
    void Settle(Phase phase, std::string message) {
        settled_.phase = phase;
        settled_.configured = choice_.has_value() || damaged_;
        settled_.folder = choice_ ? choice_->folder.filename().string() : "";
        settled_.message = std::move(message);
    }
    void Publish(const SyncStatus& status, bool changed = false) {
        Send({{"status", Encode(status)}, {"changed", changed}, {"stuck", stuck_}});
    }
    void Answer(std::uint64_t request, const std::string& error) { Send({{"answer", request}, {"error", error}}); }
    void Send(const Json& line) {
        const auto bytes = line.dump(-1, ' ', false, Json::error_handler_t::replace) + "\n";
        for (std::size_t at = 0; at < bytes.size();) {
            const auto count = write(output_, bytes.data() + at, bytes.size() - at);
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) return; // the closed input ends the loop
            at += static_cast<std::size_t>(count);
        }
    }
    // Lets the current step end, so no half-written file stays behind.
    int Leave(int code) {
        stop_ = true;
        for (int i = 0; i < 100 && Running(); ++i) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (outcome_) break;
            }
            std::this_thread::sleep_for(10ms);
        }
        return code;
    }

    const ServerOptions options_;
    const ChoiceStore store_;
    const int input_, output_;
    int events_ = -1, watch_ = -1;
    std::string pending_;

    std::mutex mutex_; // job_, outcome_, cloud_watch_
    std::condition_variable wake_;
    std::optional<Job> job_;
    std::optional<Outcome> outcome_;
    std::map<int, bool> cloud_watch_;
    std::atomic<std::uint64_t> steps_{0};
    std::atomic<bool> stop_{false};
    fs::path observed_; // working thread only

    std::optional<Choice> choice_;
    std::optional<Job> requested_;
    std::optional<Clock::time_point> due_, occupied_;
    Clock::time_point started_{}, moved_{};
    std::uint64_t seen_ = 0;
    int retries_ = 0;
    bool paused_ = false, damaged_ = false, choosing_ = false, announced_ = false, asked_ = false, again_ = false,
         stuck_ = false;
    SyncStatus settled_;
};
} // namespace

int Serve(const ServerOptions& options, int input, int output) {
    // Leaked on purpose: the working thread may outlive this call.
    return (new Server(options, input, output))->Run();
}
} // namespace rimes::capsule::cloud
