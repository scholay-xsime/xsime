#include "account_server.hpp"
#include "built_in_ai.hpp"
#include "codex_channel.hpp"
#include "service_bridge.hpp"
#include <algorithm>
#include <condition_variable>
#include <gio/gio.h>
#include <poll.h>
#include <set>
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
                                  "deleteAccount", "confirmDeletedOnSite", "setImprovement", "forgetConversations", "ask"};

class Server {
public:
    explicit Server(ServerParts parts)
        : root_(parts.root), has_keyring_(std::move(parts.has_keyring)), quiet_(parts.quiet), settings_(root_ / "configuration"),
          bridge_(std::move(parts.service), [](const std::string& page) { return Connection::current && Connection::current->Open(page); }, [this] { Changed(); }) {}
    void Run(Listener& listener);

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
    };

    void Talk(Connection& connection);
    void Watch(Connection& connection);
    Json Answer(const std::string& name, const Json& arguments, Connection& connection, const CancelToken& cancel);
    Json State();
    void Changed();
    void SyncProviders();
    std::string KeyringMessage() const { return has_keyring_ && !has_keyring_() ? kNoKeyring : kLockedKeyring; }
    static bool IsReplaced() {
        std::error_code ignored;
        const auto program = std::filesystem::read_symlink("/proc/self/exe", ignored).string();
        constexpr std::string_view kDeleted = " (deleted)";
        return program.size() > kDeleted.size() && program.compare(program.size() - kDeleted.size(), kDeleted.size(), kDeleted) == 0;
    }

    const std::filesystem::path root_;
    const std::function<bool()> has_keyring_;
    const std::chrono::milliseconds quiet_;
    runtime::ConfigurationStore settings_;
    std::atomic<bool> has_provider_problem_{false};

    std::mutex telling_; // from reading the state until it is sent: the last word is the newest
    std::mutex mutex_;
    std::condition_variable left_;
    std::set<Connection*> connections_, watchers_;
    std::size_t open_ = 0;
    Clock::time_point used_at_ = Clock::now();
    // Last: its threads use everything above.
    ServiceBridge bridge_;
};
thread_local Server::Connection* Server::Connection::current = nullptr;

void Server::Run(Listener& listener) {
    for (;;) {
        // Only for the session bus: when that goes, so does the session, and GIO ends this process.
        while (g_main_context_iteration(nullptr, FALSE)) {}
        bool may_accept = false, is_idle = false;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            may_accept = connections_.size() < kMostConnections;
            is_idle = open_ == 0 && Clock::now() - used_at_ > quiet_;
        }
        if (is_idle) break;
        if (!may_accept) {
            std::this_thread::sleep_for(50ms);
            continue;
        }
        pollfd one{listener.get(), POLLIN, 0};
        if (poll(&one, 1, 1000) <= 0) continue;
        auto handle = listener.Accept();
        if (!handle) continue;
        const std::lock_guard<std::mutex> lock(mutex_);
        // After an update the new program answers. The caller was not greeted and starts it.
        if (connections_.empty() && IsReplaced()) break;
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
}

void Server::Talk(Connection& connection) {
    Json request;
    const auto closed = [&] {
        connection.Answer(std::nullopt);
        const std::lock_guard<std::mutex> lock(mutex_);
        --open_;
        used_at_ = Clock::now();
    };
    if (!connection.line.Send({{"hello", 1}}) || connection.line.Next(request, 10s) != Line::Got::Message || !request.value("call", Json()).is_string()) {
        closed();
        return;
    }
    const std::string name = request["call"];
    if (name == "watch") {
        Watch(connection);
        closed();
        return;
    }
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
    closed();
    // The page in the browser is still there when the settings window is not.
    if (name != "signIn") cancel.Cancel();
    work.join();
}

void Server::Watch(Connection& connection) {
    auto first = State();
    first["words"] = Json::parse(bridge_.Call("words", "{}")).at("result");
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        watchers_.insert(&connection);
    }
    if (connection.line.Send(first)) {
        Json ignored;
        {
            // Once more: something may have changed before it was among them.
            const std::lock_guard<std::mutex> lock(telling_);
            connection.line.Send(State());
        }
        while (connection.line.Next(ignored, 1h) != Line::Got::Closed) {}
    }
    const std::lock_guard<std::mutex> lock(mutex_);
    watchers_.erase(&connection);
}

Json Server::State() {
    auto account = Json::parse(bridge_.Call("state", "{}")).at("result").at("account");
    if (account.at("error").is_object() && account["error"].at("code") == kStoreLocked) account["error"]["message"] = KeyringMessage();
    return {{"state", std::move(account)}, {"providerProblem", has_provider_problem_.load()}};
}

// On the bridge's own thread, one after the other.
void Server::Changed() {
    SyncProviders();
    const std::lock_guard<std::mutex> telling(telling_);
    const auto state = State();
    const std::lock_guard<std::mutex> lock(mutex_);
    // One that takes nothing for a while is shut down by its line.
    for (auto* watcher : watchers_) watcher->line.Send(state);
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
        return {{"error", {{"kind", "argument"}, {"code", "argument"}, {"message", "no such call"}}}};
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

void Serve(Listener& listener, ServerParts parts) {
    Server server(std::move(parts));
    server.Run(listener);
}
} // namespace rimes::account
