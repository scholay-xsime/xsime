#include "lexicon_service.hpp"
#include "chord/chord_service.hpp"
#include "engine/rime_user_lock.hpp"
#include "fcitx/rimes_ime.hpp"
#include "fcitx/rimes_state.hpp"
#include "lexicon_process.hpp"
#include "lexicon_protocol.hpp"
#include "lexicon_task.hpp"
#include <fcitx-utils/dbus/bus.h>
#include <fcitx-utils/event.h>
#include <fcitx-utils/log.h>
#include <fcitx/inputcontextmanager.h>

namespace fcitx {
namespace {
FCITX_DEFINE_LOG_CATEGORY(rimes_log, "rimes");
namespace lx = rimes::lexicon;
using lx::Json;
constexpr std::uint64_t kSecond = 1000000, kTick = kSecond / 10;
// A person who asked waits a moment for their own unfinished input. The daily
// record waits until nobody has typed for a while.
constexpr std::uint64_t kAskedQuiet = kSecond / 2, kDailyQuiet = 5 * kSecond;
constexpr std::uint64_t kAskedPatience = 10 * kSecond, kDailyPatience = 300 * kSecond, kPrepareTimeout = 60 * kSecond;
constexpr char kNotFinished[] = "学习词库暂时无法处理，请稍后再试。";
Json Refusal(const std::string& message) { return {{"ok", false}, {"message", message}}; }
} // namespace

struct LexiconService::Impl {
    enum class Phase { Idle, Preparing, Waiting, Working, Reopening, Ending };
    struct Job {
        std::string request; // empty: the daily record
        std::unique_ptr<dbus::Message> reply;
        int interrupted = 0;
    };
    RimesIme& ime;
    rimes::linuxime::RimeEngineOptions options;
    // With an imported scheme library librime works in that library's folder.
    // Our own dictionaries are then free, and typing goes on.
    bool separate = false;
    bool enabled = false, daily = false;
    Phase phase = Phase::Idle;
    std::optional<Job> job, next;
    bool writes = false, again = false;
    Json result;
    int reopen_attempts = 0;
    std::uint64_t entered = 0, last_key = 0;
    std::vector<std::string> lines;
    bool closed = false;
    rimes::linuxime::LexiconProcess process;
    rimes::linuxime::RimeUserLock lock;
    std::unique_ptr<EventSourceIO> watch;
    std::unique_ptr<EventSourceTime> ticker, schedule;
    std::unique_ptr<dbus::Bus> bus;
    std::unique_ptr<dbus::Slot> service;

    Impl(RimesIme& owner, const rimes::linuxime::RimeEngineOptions& engine_options) : ime(owner), options(engine_options) {
        const auto root = rimes::runtime::UserRoot();
        separate = options.user_data_dir.lexically_normal() != root.lexically_normal();
        options.user_data_dir = root;
        ticker = ime.instance()->eventLoop().addTimeEvent(CLOCK_MONOTONIC, now(CLOCK_MONOTONIC), 0, [this](EventSourceTime*, std::uint64_t) {
            Tick();
            return true;
        });
        ticker->setEnabled(false);
        schedule = ime.instance()->eventLoop().addTimeEvent(
            CLOCK_MONOTONIC, now(CLOCK_MONOTONIC) + lx::kFirstCheckDelaySeconds * kSecond, kSecond, [this](EventSourceTime* timer, std::uint64_t) {
                if (phase == Phase::Idle && daily) Begin(Job{});
                timer->setNextInterval(lx::kCheckIntervalSeconds * kSecond);
                timer->setOneShot();
                return true;
            });
        bus = std::make_unique<dbus::Bus>(dbus::BusType::Session);
        if (!bus->isOpen()) return;
        bus->attachEventLoop(&ime.instance()->eventLoop());
        if (!bus->requestName(lx::kBusName, dbus::RequestNameFlag::None)) return;
        service = bus->addObject(lx::kBusPath, [this](dbus::Message& request) {
            if (request.type() != dbus::MessageType::MethodCall || request.interface() != lx::kBusInterface ||
                request.member() != "Command" || request.signature() != "s") return false;
            Job asked;
            asked.reply = std::make_unique<dbus::Message>(request.createReply());
            try {
                std::string bytes;
                request >> bytes;
                if (!request || bytes.size() > 1024) throw std::runtime_error("无效的词库请求");
                const auto command = Json::parse(bytes);
                if (command.at("op") == "run") {
                    asked.request = command.at("request").get<std::string>();
                    if (!lx::RequestID(asked.request)) throw std::runtime_error("无效的词库请求");
                } else if (command.at("op") != "check") throw std::runtime_error("无效的词库请求");
            } catch (const std::exception&) {
                Answer(asked, Refusal("无效的词库请求"));
                return true;
            }
            Accept(std::move(asked));
            return true;
        });
    }
    ~Impl() {
        // The engine stops right after this. Words that are being changed get
        // the moment they need; the next input method could not open the
        // dictionaries before that anyway.
        watch.reset();
        if (phase == Phase::Working && writes) process.WaitForRelease(3000);
        process.Kill();
        if (job) Answer(*job, Refusal(kNotFinished));
        if (next) Answer(*next, Refusal(kNotFinished));
    }
    static void Answer(Job& asked, const Json& value) {
        if (!asked.reply) return;
        *asked.reply << value.dump();
        asked.reply->send();
        asked.reply.reset();
    }
    bool Authorized() {
        const auto lease = ime.plugins().Authorize(lx::kPluginID, lx::kCapability);
        return enabled && lease && ime.acceptsPluginResult(*lease);
    }
    std::string Obstacle() {
        if (!Authorized()) return "请先启用词库学习。";
        if (ime.observationProtected()) return "屏幕已锁定，请解锁后再试。";
        if (!separate && !ime.engine().IsHealthy() && phase != Phase::Working) return lx::Message(lx::Error::EngineUnavailable);
        return {};
    }
    void Accept(Job asked) {
        if (asked.request.empty() && !daily) return Answer(asked, {{"ok", true}, {"idle", true}, {"message", ""}});
        if (const auto obstacle = Obstacle(); !obstacle.empty()) return Answer(asked, Refusal(obstacle));
        if (phase == Phase::Idle) return Begin(std::move(asked));
        if (next || !job || job->reply) return Answer(asked, Refusal("另一项学习词库操作还没有完成，请稍后再试。"));
        // Only the daily record is running: a person goes first. It comes back
        // with the next check.
        next = std::move(asked);
        if (phase == Phase::Preparing || phase == Phase::Waiting) Conclude(Refusal(""));
    }
    void Begin(Job asked) {
        job = std::move(asked);
        writes = again = false;
        result = Refusal(kNotFinished);
        reopen_attempts = 0;
        lines.clear();
        closed = false;
        entered = now(CLOCK_MONOTONIC);
        if (const auto obstacle = Obstacle(); !obstacle.empty()) return Conclude(Refusal(obstacle));
        if (!process.Start(options.shared_data_dir, options.user_data_dir, options.log_dir,
                           (job->request.empty() ? Json::object() : Json{{"request", job->request}}).dump()))
            return Conclude(result);
        phase = Phase::Preparing;
        // Only collects; the ticker acts, so that no source is removed inside
        // its own callback.
        watch = ime.instance()->eventLoop().addIOEvent(process.Socket(), IOEventFlag::In, [this](EventSourceIO* source, int, IOEventFlags) {
            closed = process.Read([this](const std::string& line) { lines.push_back(line); }) == lx::channel::Input::Closed;
            if (closed) source->setEnabled(false);
            Arm(0);
            return true;
        });
        Arm();
    }
    void Arm(std::uint64_t delay = kTick) {
        ticker->setTime(now(CLOCK_MONOTONIC) + delay);
        ticker->setOneShot();
    }
    void Handle(const std::string& line) {
        if (phase == Phase::Preparing && (line == lx::channel::kReady || line == lx::channel::kReadyToWrite)) {
            writes = line == lx::channel::kReadyToWrite;
            phase = Phase::Waiting;
            entered = now(CLOCK_MONOTONIC);
        } else if (phase == Phase::Working && line == lx::channel::kReleased) {
            Leave();
        } else {
            try {
                const auto value = Json::parse(line);
                (void)value.at("ok").get<bool>();
                (void)value.at("message").get<std::string>();
                result = value;
            } catch (const std::exception&) { result = Refusal(kNotFinished); }
        }
    }
    bool Quiet() {
        const auto idle = now(CLOCK_MONOTONIC) - last_key;
        if (last_key && idle < (job->request.empty() ? kDailyQuiet : kAskedQuiet)) return false;
        if (separate) return true;
        if (!ime.engine().IsHealthy() || (ime.chord() && ime.chord()->Busy())) return false;
        bool composing = false;
        ime.instance()->inputContextManager().foreach([&](InputContext* ic) {
            if (auto* state = ic->propertyFor(&ime.factory())) composing = composing || state->composing();
            return !composing;
        });
        return !composing;
    }
    // Closes the user dictionaries here and hands them to the child.
    void Enter() {
        if (const auto obstacle = Obstacle(); !obstacle.empty()) return Conclude(Refusal(obstacle));
        if (!Quiet()) {
            const bool asked = !job->request.empty();
            if (now(CLOCK_MONOTONIC) - entered < (asked ? kAskedPatience : kDailyPatience)) return Arm();
            return Conclude(Refusal("还有没输完的内容，请先上屏或取消，再试一次。"));
        }
        std::string error;
        if (separate) {
            if (!lock.Acquire(options.user_data_dir, &error)) return Conclude(Refusal(lx::Message(lx::Error::EngineUnavailable)));
        } else {
            ime.instance()->inputContextManager().foreach([&](InputContext* ic) {
                if (auto* state = ic->propertyFor(&ime.factory())) state->suspendSession();
                return true;
            });
            if (!ime.engine().BeginDictionaryWork(&error)) {
                Resume();
                return Conclude(Refusal(lx::Message(lx::Error::EngineUnavailable)));
            }
        }
        phase = Phase::Working;
        entered = now(CLOCK_MONOTONIC);
        if (!process.Go(separate ? lock.Descriptor() : ime.engine().UserLockDescriptor())) {
            Stop();
            return Leave();
        }
        Arm(kSecond);
    }
    void Resume() {
        ime.instance()->inputContextManager().foreachFocused([&](InputContext* ic) {
            if (auto* state = ic->propertyFor(&ime.factory()); state && ime.instance()->inputMethod(ic) == "rimes") state->resumeSession();
            return true;
        });
    }
    // The child has closed the dictionaries, or is dead.
    void Leave() {
        if (separate) lock.Release();
        else {
            std::string error;
            if (!ime.engine().EndDictionaryWork(&error)) {
                FCITX_LOGC(rimes_log, Error) << "lexicon-review: engine did not reopen: " << error;
                phase = Phase::Reopening;
                if (++reopen_attempts <= 5) return Arm(kSecond / 2);
                // Last resort: the same way back as after an update.
                if (!ime.engine().StartBackgroundMaintenance(true, &error))
                    FCITX_LOGC(rimes_log, Error) << "lexicon-review: redeploy failed: " << error;
            } else {
                FCITX_LOGC(rimes_log, Info) << "lexicon-review: dictionaries reopened after " << (now(CLOCK_MONOTONIC) - entered) / 1000 << " ms";
                Resume();
            }
        }
        phase = Phase::Ending;
        entered = now(CLOCK_MONOTONIC);
        Arm(process.Socket() < 0 ? 0 : kSecond);
    }
    void Conclude(const Json& value) {
        watch.reset();
        process.Kill();
        phase = Phase::Idle;
        ticker->setEnabled(false);
        auto finished = std::move(*job);
        job.reset();
        if (again && finished.interrupted < 5 && !next) {
            // Somebody typed; the record is read again when they pause.
            ++finished.interrupted;
            return Begin(std::move(finished));
        }
        const auto count = [&](const char* name) { return value.contains(name) && value.at(name).is_number() ? value.at(name).get<int>() : 0; };
        if (!value.value("idle", false))
            FCITX_LOGC(rimes_log, Info) << "lexicon-review: " << (finished.request.empty() ? "daily record" : "request")
                                        << (value.value("ok", false) ? " done" : " not done") << ", captured " << count("captured")
                                        << ", failed " << count("failed") << ", rows " << count("count");
        Answer(finished, value);
        if (next) {
            auto waiting = std::move(*next);
            next.reset();
            Begin(std::move(waiting));
        }
    }
    void Tick() {
        while (phase != Phase::Idle && !lines.empty()) {
            const auto line = std::move(lines.front());
            lines.erase(lines.begin());
            Handle(line);
        }
        if (closed || process.Socket() < 0) {
            if (phase == Phase::Working) return Leave();
            if (phase == Phase::Preparing || phase == Phase::Waiting || phase == Phase::Ending) return Conclude(result);
        }
        const auto elapsed = now(CLOCK_MONOTONIC) - entered;
        switch (phase) {
        case Phase::Idle: return;
        case Phase::Preparing:
        case Phase::Ending:
            if (elapsed > kPrepareTimeout) return Conclude(result);
            return Arm(kSecond);
        case Phase::Waiting: return Enter();
        case Phase::Reopening: return Leave();
        case Phase::Working:
            if (elapsed <= lx::kWorkTimeoutSeconds * kSecond) return Arm(kSecond);
            Stop();
            return Leave();
        }
    }
    void Stop() {
        watch.reset();
        process.Kill();
    }
    void KeyPressed() {
        last_key = now(CLOCK_MONOTONIC);
        // Reading can start over, a key cannot. While words are being changed
        // keys pass through, as they do during a deployment.
        if (phase != Phase::Working || separate || writes) return;
        again = true;
        Stop();
        Leave();
    }
    void Revoke(const std::string& reason) {
        if (next) { Answer(*next, Refusal(reason)); next.reset(); }
        again = false;
        if (phase == Phase::Preparing || phase == Phase::Waiting) Conclude(Refusal(reason));
    }
};

LexiconService::LexiconService(RimesIme& ime, const rimes::linuxime::RimeEngineOptions& options)
    : impl_(std::make_unique<Impl>(ime, options)) {}
LexiconService::~LexiconService() = default;
void LexiconService::Enable(bool enabled) {
    impl_->enabled = enabled;
    if (!enabled) impl_->Revoke("请先启用词库学习。");
}
void LexiconService::Configure(const rimes::runtime::Json& configuration) {
    impl_->daily = rimes::runtime::ConfigurationStore::NormalizePlugin(
                       lx::kPluginID, configuration.at("plugins").value(lx::kPluginID, Json::object())).at("recordsDaily");
}
void LexiconService::KeyPressed() { impl_->KeyPressed(); }
void LexiconService::SessionProtected() { impl_->Revoke("屏幕已锁定，请解锁后再试。"); }
} // namespace fcitx
