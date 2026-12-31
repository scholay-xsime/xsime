#include "account_server.hpp"
#include "built_in_ai.hpp"
#include "codex_channel.hpp"
#include "device_inbox.hpp"
#include "device_link_text.hpp"
#include "device_settings.hpp"
#include "service_bridge.hpp"
#include <algorithm>
#include <condition_variable>
#include <ctime>
#include <deque>
#include <gio/gio.h>
#include <poll.h>
#include <set>
#include <sys/inotify.h>
#include <thread>

namespace rimes::account {
namespace {
using namespace xsime::service;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

constexpr char kNoKeyring[] = "这台电脑没有可用的密码库，无法保存登录。请安装并启用 GNOME 钥匙环（gnome-keyring）或 KWallet，重新登录桌面后再试。";
constexpr char kLockedKeyring[] = "系统的密码库（钥匙环）没有解锁，读不到保存的登录。请解锁后再试。";
constexpr char kStoreLocked[] = "store_locked";
constexpr std::size_t kMostConnections = 24;
// What XSIME's programs ask for, besides "watch". ServiceBridge knows more than that.
constexpr const char* kCalls[] = {"state", "showAccount", "load", "clearError", "signIn", "cancelSignIn", "answer", "signOut",
                                  "deleteAccount", "confirmDeletedOnSite", "setImprovement", "forgetConversations", "ask",
                                  "showDevices", "rename", "remove", "showCode", "allowPairing", "declinePairing", "closePairing", "send",
                                  "setSync", "resetSync", "clearSync", "syncNow", "useServer"};
// How long a code may be nowhere on the screen: the page is drawn anew now and then.
constexpr auto kPairingPatience = 2s;

const Json kNoSuchCall{{"error", {{"kind", "argument"}, {"code", "argument"}, {"message", "no such call"}}}};
// Why texts for this computer have to stay at the service, in one line for 我的设备.
const char* Words(DeviceInbox::Obstacle obstacle) {
    using Obstacle = DeviceInbox::Obstacle;
    switch (obstacle) {
    case Obstacle::SwitchedOff: return "“收件”关着，有新的文字在等。在“插件”里打开就会收到。";
    case Obstacle::ManyWait: return "收件里待处理的太多，有新的文字在等。看过、处理或删除几条就会收到。";
    case Obstacle::Full: return "Mailbox 满了，有新的文字在等。删除几条就会收到。";
    case Obstacle::None: break;
    }
    return "";
}

// Work that asks the service, done one after the other on a thread of its own.
class Chores {
public:
    ~Chores() { Close(); }
    void Do(std::function<void()> work) {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (is_closed_) return;
        waiting_.push_back(std::move(work));
        if (!thread_.joinable()) thread_ = std::thread([this] { Run(); });
        wake_.notify_all();
    }
    // Waits until `condition`, for one of the chores. False when it is to end.
    bool Pause(std::chrono::milliseconds time) {
        std::unique_lock<std::mutex> lock(mutex_);
        return !wake_.wait_for(lock, time, [&] { return is_closed_; });
    }
    void Close() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            is_closed_ = true;
            wake_.notify_all();
        }
        if (thread_.joinable()) thread_.join();
    }
private:
    void Run() {
        std::unique_lock<std::mutex> lock(mutex_);
        for (;;) {
            wake_.wait(lock, [&] { return is_closed_ || !waiting_.empty(); });
            if (is_closed_) return;
            const auto work = std::move(waiting_.front());
            waiting_.pop_front();
            lock.unlock();
            try { work(); } catch (const std::exception&) {} // how it went is in the state
            lock.lock();
        }
    }
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::function<void()>> waiting_;
    bool is_closed_ = false;
    std::thread thread_;
};

// Tells that something in these folders was saved, which always ends with a new name. A lock is
// opened and closed for reading, too: to be told of that would never come to an end.
class FolderWatch {
public:
    FolderWatch() : handle_(inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) {}
    int get() const { return handle_.get(); }
    // A name for the folder, never 0; or -1.
    int Add(const std::filesystem::path& folder) {
        return handle_ ? inotify_add_watch(handle_.get(), folder.c_str(), IN_MOVED_TO | IN_DELETE | IN_ONLYDIR) : -1;
    }
    std::set<int> Take() {
        std::set<int> folders;
        alignas(inotify_event) char buffer[4096];
        for (ssize_t size; handle_ && (size = read(handle_.get(), buffer, sizeof buffer)) > 0;)
            for (ssize_t at = 0; at < size;) {
                const auto* event = reinterpret_cast<const inotify_event*>(buffer + at);
                folders.insert(event->wd);
                at += static_cast<ssize_t>(sizeof(inotify_event) + event->len);
            }
        return folders;
    }
private:
    Handle handle_;
};

// The time this computer has slept since it was started.
std::chrono::milliseconds Slept() {
    const auto read = [](clockid_t clock) {
        timespec time{};
        clock_gettime(clock, &time);
        return std::chrono::seconds(time.tv_sec) + std::chrono::nanoseconds(time.tv_nsec);
    };
    return std::chrono::duration_cast<std::chrono::milliseconds>(read(CLOCK_BOOTTIME) - read(CLOCK_MONOTONIC));
}

class Server {
public:
    explicit Server(ServerParts parts)
        : root_(parts.root), has_keyring_(std::move(parts.has_keyring)), is_keyring_locked_(std::move(parts.is_keyring_locked)), quiet_(parts.quiet),
          settings_(root_ / "configuration"), inbox_(std::make_shared<DeviceInbox>(root_, std::move(parts.received))), synced_(std::make_shared<DeviceSettings>(root_)),
          bridge_(With(std::move(parts.service), inbox_, synced_), [](const std::string& page) { return Connection::current && Connection::current->Open(page); },
                  [this] { Changed(); }) {}
    Ended Run(Listener& listener);

private:
    // One connection carries one call.
    struct Connection {
        explicit Connection(Handle handle) : line(std::move(handle)) {}
        // On the thread that runs a sign-in: asks the program at the other end to show the page.
        bool Open(const std::string& page) {
            std::unique_lock<std::mutex> lock(mutex);
            opened.reset();
            if (is_closed || !line.Send({{"open", page}})) return false;
            return answered.wait_for(lock, 30s, [&] { return opened || is_closed; }) && opened.value_or(false);
        }
        void Answer(std::optional<bool> value) {
            const std::lock_guard<std::mutex> lock(mutex);
            if (value) opened = value;
            else is_closed = true;
            answered.notify_all();
        }
        static thread_local Connection* current;
        Line line;
        std::mutex mutex;
        std::condition_variable answered;
        std::optional<bool> opened;
        bool is_closed = false;
        // For one that watches: what it is shown, and what it was shown last.
        enum class View { Account, Devices, Sync, Phones } view = View::Account;
        Json shown;
    };
    static UserServiceParts With(UserServiceParts parts, std::shared_ptr<DeviceInbox> inbox, std::shared_ptr<DeviceSettings> settings) {
        parts.inbox = std::move(inbox);
        parts.settings = std::move(settings);
        return parts;
    }

    void Talk(Connection& connection);
    void Watch(Connection& connection, const Json& arguments);
    Json Answer(const std::string& name, const Json& arguments, Connection& connection, const CancelToken& cancel);
    Json State();
    Json DevicesPage(Json state);
    static Json Phones(const Json& state);
    void Show(Connection& connection, const Json& state);
    void Changed();
    void Tell();
    void SyncProviders();
    void BeADevice();
    bool AreDevicesInUse();
    void ClosePairingNobodySees();
    void TakeWhatWaits();
    std::string KeyringMessage() const { return has_keyring_ && !has_keyring_() ? kNoKeyring : kLockedKeyring; }
    static bool IsReplaced() {
        std::error_code ignored;
        const auto program = std::filesystem::read_symlink("/proc/self/exe", ignored).string();
        constexpr std::string_view kDeleted = " (deleted)";
        return program.size() > kDeleted.size() && program.compare(program.size() - kDeleted.size(), kDeleted.size(), kDeleted) == 0;
    }

    const std::filesystem::path root_;
    const std::function<bool()> has_keyring_, is_keyring_locked_;
    const std::chrono::milliseconds quiet_;
    runtime::ConfigurationStore settings_;
    const std::shared_ptr<DeviceInbox> inbox_;
    const std::shared_ptr<DeviceSettings> synced_;
    DeviceInbox::Obstacle told_obstacle_ = DeviceInbox::Obstacle::None; // to the pages, by Run
    std::atomic<bool> has_provider_problem_{false}, is_waiting_for_keyring_{false};

    std::mutex telling_; // from reading the state until it is sent: the last word is the newest
    std::mutex mutex_;
    std::condition_variable left_;
    std::set<Connection*> connections_, watchers_;
    std::size_t open_ = 0;
    Clock::time_point used_at_ = Clock::now(), code_seen_at_ = Clock::now();
    // Last: its threads use everything above.
    ServiceBridge bridge_;
    // And these use it.
    Chores chores_, starting_;
};
thread_local Server::Connection* Server::Connection::current = nullptr;

Ended Server::Run(Listener& listener) {
    FolderWatch folders;
    const int configuration = folders.Add(root_ / "configuration");
    int mailbox = -1, plugins = -1;
    auto slept = Slept();
    auto looked_at = Clock::now();
    auto ended = Ended::Quiet;
    BeADevice();
    for (;;) {
        // Only for the session bus: when that goes, so does the session, and GIO ends this process.
        while (g_main_context_iteration(nullptr, FALSE)) {}
        bool may_accept = false, is_idle = false, is_alone = false;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            may_accept = connections_.size() < kMostConnections;
            is_idle = open_ == 0 && Clock::now() - used_at_ > quiet_;
            // One that only wants to know the phones comes back by itself.
            is_alone = connections_.size() == watchers_.size() &&
                       std::all_of(watchers_.begin(), watchers_.end(), [](const Connection* one) { return one->view == Connection::View::Phones; });
        }
        if (is_idle && !AreDevicesInUse()) break;
        if (is_alone && Clock::now() - looked_at > 10s) {
            looked_at = Clock::now();
            if (IsReplaced()) {
                if (AreDevicesInUse()) ended = Ended::Replaced;
                break;
            }
        }
        ClosePairingNobodySees();
        if (const auto now = Slept(); now - slept > 5s) {
            // The connection from before is gone, and the other side may not have said so.
            slept = now;
            if (bridge_.service().WasUsed()) chores_.Do([this] { bridge_.service().devices().Refresh(); });
        }
        if (const auto obstacle = inbox_->WaitsFor(); obstacle != told_obstacle_) {
            told_obstacle_ = obstacle;
            chores_.Do([this] { Tell(); });
        }
        if (inbox_->IsOneWaiting()) {
            const auto before = std::pair(mailbox, plugins);
            if (mailbox < 0) mailbox = folders.Add(root_ / "mailbox");
            if (plugins < 0) plugins = folders.Add(root_ / "plugins");
            // What changed before somebody looked is not told any more.
            if (before != std::pair(mailbox, plugins)) TakeWhatWaits();
        }
        if (!may_accept) {
            std::this_thread::sleep_for(50ms);
            continue;
        }
        pollfd both[] = {{listener.get(), POLLIN, 0}, {folders.get(), POLLIN, 0}};
        const auto patience = std::clamp(quiet_ / 4, std::chrono::milliseconds(50), is_alone ? 5000ms : 1000ms);
        if (poll(both, 2, static_cast<int>(patience.count())) <= 0) continue;
        if (both[1].revents) {
            const auto changed = folders.Take();
            if (changed.count(configuration)) chores_.Do([this] { if (synced_->HaveChanged()) bridge_.service().devices().SettingsChanged(); });
            if (changed.count(mailbox) || changed.count(plugins)) {
                inbox_->Changed();
                TakeWhatWaits();
            }
        }
        if (!both[0].revents) continue;
        auto handle = listener.Accept();
        if (!handle) continue;
        const std::lock_guard<std::mutex> lock(mutex_);
        // After an update the new program answers. The caller was not greeted and starts it.
        if (connections_.empty() && IsReplaced()) {
            ended = Ended::Replaced;
            break;
        }
        used_at_ = Clock::now();
        ++open_;
        auto* connection = new Connection(std::move(handle));
        connections_.insert(connection);
        std::thread([this, connection] {
            try { Talk(*connection); } catch (const std::exception&) {}
            const std::lock_guard<std::mutex> lock(mutex_);
            connections_.erase(connection);
            delete connection;
            left_.notify_all();
        }).detach();
    }
    listener.Close();
    bridge_.Close();
    std::unique_lock<std::mutex> lock(mutex_);
    for (auto* connection : connections_) connection->line.Shutdown();
    left_.wait(lock, [&] { return connections_.empty(); });
    lock.unlock();
    starting_.Close();
    chores_.Close();
    return ended;
}

// Goes on as one of the account's devices, where that was ever used. Nobody is asked for the
// password of the keyring for this: it waits until that is open.
void Server::BeADevice() {
    if (!bridge_.service().WasUsed()) return;
    is_waiting_for_keyring_ = true;
    starting_.Do([this] {
        while (is_keyring_locked_())
            if (!starting_.Pause(5s)) return;
        bridge_.service().Start();
        is_waiting_for_keyring_ = false;
    });
}
bool Server::AreDevicesInUse() {
    if (is_waiting_for_keyring_) return true;
    const auto state = bridge_.service().devices().State();
    return state.is_signed_in && (!state.devices.empty() || state.sync.kind != SettingsSyncState::Kind::Off);
}
void Server::TakeWhatWaits() {
    if (!inbox_->IsOneWaiting()) return;
    chores_.Do([this] {
        if (!inbox_->TakeWaiting()) return;
        bridge_.service().devices().InboxHasRoom();
        inbox_->Settle();
    });
}
// A code that is not on the screen is void, also when its window did not get to say so.
void Server::ClosePairingNobodySees() {
    const auto pairing = bridge_.service().devices().State().pairing.kind;
    const std::lock_guard<std::mutex> lock(mutex_);
    const bool is_seen = std::any_of(watchers_.begin(), watchers_.end(), [](const Connection* one) { return one->view == Connection::View::Devices; });
    if (is_seen || (pairing != DevicePairingState::Kind::Showing && pairing != DevicePairingState::Kind::Asking)) {
        code_seen_at_ = Clock::now();
    } else if (Clock::now() - code_seen_at_ > kPairingPatience) {
        code_seen_at_ = Clock::now();
        chores_.Do([this] { bridge_.service().devices().ClosePairing(); });
    }
}

void Server::Talk(Connection& connection) {
    Json request;
    // However this ends: a connection that still counted would keep the process for ever.
    struct Counted {
        ~Counted() { End(); }
        void End() {
            if (!std::exchange(is_open, false)) return;
            connection.Answer(std::nullopt);
            const std::lock_guard<std::mutex> lock(server.mutex_);
            --server.open_;
            server.used_at_ = Clock::now();
        }
        Server& server;
        Connection& connection;
        bool is_open = true;
    } counted{*this, connection};
    if (!connection.line.Send({{"hello", 1}}) || connection.line.Next(request, 10s) != Line::Got::Message || !request.value("call", Json()).is_string()) return;
    const std::string name = request["call"];
    if (name == "watch") return Watch(connection, request.value("arguments", Json::object()));
    CancelSource cancel;
    std::thread work([&] {
        Connection::current = &connection;
        Json reply;
        try {
            reply = Answer(name, request.value("arguments", Json::object()), connection, cancel.token());
        } catch (const std::exception&) {
            reply = {{"error", {{"kind", "system"}, {"code", "system"}, {"message", "操作没有完成，请重试。"}}}};
        }
        connection.line.Send(reply);
        connection.line.Shutdown(); // what was sent still arrives
    });
    Json message;
    for (;;) {
        const auto got = connection.line.Next(message, 1h);
        if (got == Line::Got::Closed) break;
        if (got == Line::Got::Message && message.contains("opened") && message["opened"].is_boolean()) connection.Answer(message["opened"].get<bool>());
    }
    counted.End();
    // The page in the browser is still there when the settings window is not.
    if (name != "signIn") cancel.Cancel();
    work.join();
}

void Server::Watch(Connection& connection, const Json& arguments) {
    using View = Connection::View;
    const auto wanted = arguments.is_object() ? arguments.value("for", Json("account")) : Json();
    if (wanted == "account") connection.view = View::Account;
    else if (wanted == "devices") connection.view = View::Devices;
    else if (wanted == "sync") connection.view = View::Sync;
    else if (wanted == "phones") connection.view = View::Phones;
    else {
        connection.line.Send(kNoSuchCall);
        return;
    }
    Json words;
    if (connection.view != View::Phones) words = Json::parse(bridge_.Call("words", "{}")).at("result");
    struct Watching {
        ~Watching() {
            const std::lock_guard<std::mutex> telling(server.telling_);
            const std::lock_guard<std::mutex> lock(server.mutex_);
            server.watchers_.erase(&connection);
        }
        Server& server;
        Connection& connection;
    } watching{*this, connection};
    {
        const std::lock_guard<std::mutex> telling(telling_);
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            watchers_.insert(&connection);
        }
        auto first = State();
        if (!words.is_null()) first["words"] = std::move(words);
        Show(connection, first);
    }
    Json ignored;
    while (connection.line.Next(ignored, 1h) != Line::Got::Closed) {}
}

// The state of everything. What of it leaves this process is in Show.
Json Server::State() {
    auto state = Json::parse(bridge_.Call("state", "{}")).at("result");
    auto& account = state.at("account");
    if (account.at("error").is_object() && account["error"].at("code") == kStoreLocked) account["error"]["message"] = KeyringMessage();
    return {{"state", std::move(account)}, {"providerProblem", has_provider_problem_.load()}, {"devices", DevicesPage(std::move(state.at("devices")))}};
}
Json Server::DevicesPage(Json state) {
    const auto now = bridge_.service().devices().State();
    using Problem = DeviceLinkProblem::Kind;
    using SyncProblem = SettingsSyncProblem::Kind;
    state["clockProblem"] = now.problem && (now.problem->kind == Problem::Clock || now.problem->kind == Problem::ClockBehind);
    // As on the Mac: what cannot be read here is not read by waiting either.
    state["sync"]["needsReset"] = now.sync.problem && (now.sync.problem->kind == SyncProblem::RolledBack || now.sync.problem->kind == SyncProblem::Unreadable);
    state["waiting"] = Words(inbox_->WaitsFor());
    return state;
}
Json Server::Phones(const Json& state) {
    const auto& devices = state.at("devices");
    const auto& recipients = devices.at("recipients");
    Json phones = Json::array();
    for (const auto& device : devices.at("devices"))
        if (!device.at("isComputer").get<bool>() && std::find(recipients.begin(), recipients.end(), device.at("id")) != recipients.end())
            phones.push_back({{"id", device.at("id")}, {"name", device.at("name")}});
    return {{"phones", std::move(phones)}, {"canSend", devices.at("canSend")}, {"membersOnly", device_link_text::MembersOnly(true)}};
}
// While `telling_` is held. The code that lets a phone in goes to the page that shows it, and to nobody else.
void Server::Show(Connection& connection, const Json& state) {
    Json message;
    switch (connection.view) {
    case Connection::View::Phones: message = Phones(state); break;
    case Connection::View::Account: message = state; message.erase("devices"); break;
    case Connection::View::Devices: message = state; break;
    case Connection::View::Sync:
        message = state;
        message["devices"].erase("pairing");
        break;
    }
    if (message == connection.shown) return;
    // One that takes nothing for a while is shut down by its line.
    connection.line.Send(message);
    message.erase("words");
    connection.shown = std::move(message);
}

// On the bridge's own thread, one after the other.
void Server::Changed() {
    SyncProviders();
    Tell();
}
void Server::Tell() {
    const std::lock_guard<std::mutex> telling(telling_);
    const auto state = State();
    const std::lock_guard<std::mutex> lock(mutex_);
    for (auto* watcher : watchers_) Show(*watcher, state);
}

void Server::SyncProviders() {
    const auto state = bridge_.service().page().state();
    if (!state.loaded || !state.ai_checked) return; // not known while offline: the list stays as it is
    try {
        // ChatGPT is what the plug-ins ask on a new computer. Only when it surely cannot answer
        // does 犀术AI take its place: a file that cannot be read says nothing.
        runtime::SyncBuiltInAI(settings_, state.ai, runtime::CodexCredential(root_).value_or(true));
        has_provider_problem_ = false;
    } catch (const std::exception&) {
        has_provider_problem_ = true;
    }
}

Json Server::Answer(const std::string& name, const Json& arguments, Connection& connection, const CancelToken& cancel) {
    if (std::none_of(std::begin(kCalls), std::end(kCalls), [&](const char* call) { return name == call; }))
        return kNoSuchCall;
    if (name == "state") return {{"result", State()["state"]}};
    if (name != "ask") {
        auto reply = Json::parse(bridge_.Call(name, arguments.dump(), {}, cancel));
        if (reply.contains("error") && reply["error"].at("code") == kStoreLocked) reply["error"]["message"] = KeyringMessage();
        return reply;
    }
    Clock::time_point last{};
    bool was_thinking = false;
    const AiProgress progress = [&](const std::string& answer, const std::string&) {
        // The thinking itself stays here: that the model thinks is all that is shown of it.
        const bool is_thinking = answer.empty();
        const auto now = Clock::now();
        if (is_thinking ? was_thinking : now - last < 33ms) return;
        was_thinking = is_thinking;
        last = now;
        connection.line.Send({{"progress", {{"answer", answer}, {"thinking", is_thinking}}}});
    };
    auto reply = Json::parse(bridge_.Call("ask", arguments.dump(), progress, cancel));
    if (!reply.contains("error")) return reply;
    if (reply["error"].at("code") == kStoreLocked) reply["error"]["message"] = KeyringMessage();
    if (reply["error"].at("kind") == "service") {
        // The service may have ended the sign-in with this answer. Then the page says so, too.
        auto& service = bridge_.service();
        try {
            if (service.page().state().phase == ServiceAccountState::Phase::SignedIn && !service.account().Stored()) service.page().Load(cancel);
        } catch (const std::exception&) {} // the keyring was locked meanwhile
    }
    return reply;
}
} // namespace

Ended Serve(Listener& listener, ServerParts parts) { return Server(std::move(parts)).Run(listener); }
} // namespace rimes::account
