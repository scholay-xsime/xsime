#include "buffer/buffer_service.hpp"
#include <fcitx-utils/eventdispatcher.h>
#include <fcitx/addonmanager.h>
#include <fcitx/inputcontextmanager.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

using namespace rimes::buffer;
void Check(bool value, const char* detail) { if (!value) throw std::runtime_error(detail); }

class Client final : public fcitx::InputContext {
public:
    explicit Client(fcitx::InputContextManager& manager) : InputContext(manager, "stream-fixture") { created(); }
    ~Client() override { destroy(); }
    const char* frontend() const override { return "stream-fixture"; }
    std::string text;
    int commits = 0;
private:
    void commitStringImpl(const std::string& value) override { text += value; ++commits; }
    void deleteSurroundingTextImpl(int, unsigned int) override {}
    void forwardKeyImpl(const fcitx::ForwardKeyEvent&) override {}
    void updatePreeditImpl() override {}
};
struct Question {
    std::string prompt;
    std::size_t maximum;
    std::shared_ptr<std::atomic<bool>> cancelled;
    rimes::runtime::StreamReceive answer;
};

// The production Buffer service with real key events and a real timer; only
// the AI and Rime are played by the test.
int main() {
    char pattern[] = "/tmp/xsime-stream-host-XXXXXX";
    const auto* directory = mkdtemp(pattern);
    if (!directory) return 1;
    const std::filesystem::path root(directory);
    for (const auto* variable : {"XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR"})
        setenv(variable, directory, 1);
    setenv("RIMES_BUFFER_SOCKET", (root / "buffer.sock").c_str(), 1);
    setenv("RIMES_BUFFER_DUMP", (root / "buffer.json").c_str(), 1);
    setenv("RIMES_BUFFER_HEADLESS", "1", 1);
    int status = 0;
    try {
        char name[] = "xsime-stream-fixture", disabled[] = "--disable=all";
        char* args[] = {name, disabled};
        fcitx::Instance instance(2, args);
        instance.addonManager().registerDefaultLoader(nullptr);
        fcitx::EventDispatcher startup;
        startup.attach(&instance.eventLoop());
        std::unique_ptr<Client> client;
        std::unique_ptr<fcitx::BufferService> host;
        std::unique_ptr<fcitx::EventSourceTime> later;
        std::vector<std::function<void()>> posted;
        std::mutex posted_mutex;
        auto drain = [&] {
            for (;;) {
                std::function<void()> fn;
                { std::lock_guard lock(posted_mutex); if (posted.empty()) break; fn = std::move(posted.front()); posted.erase(posted.begin()); }
                fn();
            }
        };
        auto guarded = [&](const auto& action) {
            try { action(); }
            catch (const std::exception& error) { std::cerr << "FAILED: " << error.what() << '\n'; status = 1; instance.exit(); }
        };
        auto shown = [&] {
            std::ifstream file(root / "buffer.json");
            Snapshot snapshot;
            Check(ParseSnapshot(std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>()), &snapshot), "snapshot unreadable");
            return snapshot;
        };
        // As in the input method: the Buffer first, then Rime, then the Buffer again.
        auto press = [&](const char* symbol) {
            for (const bool release : {false, true}) {
                fcitx::KeyEvent event(client.get(), fcitx::Key(symbol), release);
                if (!host->HandleEarlyKey(event, false)) host->AfterRime(client.get(), event, false, false, "", "");
            }
        };
        auto type = [&](const std::string& letters) { for (const char letter : letters) press(std::string(1, letter).c_str()); };
        auto command = [&](const std::string& json) {
            const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
            sockaddr_un address{}; address.sun_family = AF_UNIX;
            const auto path = host->SocketPath();
            Check(fd >= 0 && path.size() < sizeof(address.sun_path), "socket");
            std::copy(path.begin(), path.end(), address.sun_path);
            std::string frame;
            const bool sent = connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 && EncodeFrame(json, &frame) &&
                send(fd, frame.data(), frame.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(frame.size());
            Check(sent, "command not sent");
            // The connection is posted first and the command after it: go on until it stays quiet.
            for (int wait = 0, quiet = 0; wait < 400 && quiet < 20; ++wait) {
                bool some = false;
                { std::lock_guard lock(posted_mutex); some = !posted.empty(); }
                quiet = some ? 0 : quiet + 1;
                if (some) drain();
                usleep(5000);
            }
            close(fd);
        };
        rimes::plugins::Registry registry;
        constexpr auto id = "builtin.stream-input";
        registry.Register({id, "意识流输入", "1", rimes::plugins::Kind::Buffer, {"ai.generate"}});
        registry.ApplyState(id, true, true);
        rimes::runtime::ConfigurationStore config(root / "config");
        std::vector<Question> asked;
        auto readings = [](std::vector<std::string> texts) {
            std::vector<rimes::stream::Block> blocks;
            for (auto& text : texts) blocks.push_back({static_cast<int>(blocks.size()), std::move(text)});
            return blocks;
        };
        auto apply = [&](const char* connector) {
            auto next = config.Load();
            next["plugins"][id] = {{"connector", connector}, {"latency", "fast"}};
            config.Save(next, next.at("revision"));
            host->Configure(false, false, 760, config.Load().at("revision"), "night");
            host->Publish();
        };
        startup.schedule([&] { guarded([&] {
            client = std::make_unique<Client>(instance.inputContextManager());
            client->focusIn(); client->setCapabilityFlags(fcitx::CapabilityFlag::Preedit);
            host = std::make_unique<fcitx::BufferService>(&instance, [&](auto fn) { std::lock_guard lock(posted_mutex); posted.push_back(std::move(fn)); });
            host->BindPlugins(registry, [&](const auto& lease) { return registry.Accepts(lease); }, [&](auto which) { return config.Freeze(which); });
            host->BindStream([&](auto prompt, auto maximum, auto, auto cancelled, auto answer) {
                asked.push_back({std::move(prompt), maximum, std::move(cancelled), std::move(answer)});
            });
            host->ShowAndCapture(client.get());
            host->model().append("旧块", Origin::Rime);
            Check(host->SelectPlugin(id), "selection");

            apply("openai-compatible");
            const auto named = [&] { return shown().phase == DerivedPhase::Failed && shown().message == "请先在设置中配置 AI API" && asked.empty(); };
            Check(named(), "missing AI API not named");
            type("ni"); press("Return");
            Check(named() && shown().blocks.at(0).text == "ni", "missing AI API not named after Return");
            apply("codex-cli");
            press("BackSpace"); press("BackSpace");
            Check(shown().blocks.empty() && shown().empty && shown().message.empty(), "empty line not empty");

            {
                const fcitx::KeyEvent pause(client.get(), fcitx::Key("space")), letter(client.get(), fcitx::Key("n")),
                    shortcut(client.get(), fcitx::Key("Control+space")), up(client.get(), fcitx::Key("space"), true);
                Check(host->StreamTakesSpace(client.get(), pause, false), "Space left to a chord");
                Check(!host->StreamTakesSpace(client.get(), pause, true) && !host->StreamTakesSpace(client.get(), letter, false) &&
                    !host->StreamTakesSpace(client.get(), shortcut, false) && !host->StreamTakesSpace(client.get(), up, false), "chord key taken");
            }
            type("nihao");
            Check(shown().blocks.size() == 1 && shown().blocks[0].text == "nihao" && !shown().can_deliver, "line not shown");
            Check(host->model().staged_text() == "旧块", "line reached the person's own blocks");
            Check(asked.empty(), "asked at every key");
            later = instance.eventLoop().addTimeEvent(CLOCK_MONOTONIC, fcitx::now(CLOCK_MONOTONIC) + 2000000, 0,
                [&](fcitx::EventSourceTime* source, std::uint64_t) { source->setEnabled(false); guarded([&] {
                Check(asked.size() == 1 && asked[0].prompt.find("nihao") != std::string::npos && asked[0].maximum == 5, "pause did not ask once");
                Check(shown().phase == DerivedPhase::Running, "running not shown");
                asked[0].answer({readings({"你好"}), false, false, ""}); drain();
                Check(shown().results.size() == 1 && !shown().results[0].ready && !shown().can_deliver && shown().ai_text, "early reading not shown, or deliverable");
                press("Return");
                Check(client->text.empty(), "unfinished reading was delivered");
                // A pause key asks for the longer line at once; the old answer is not wanted any more.
                press("space"); type("shijie"); press("Return");
                Check(asked.size() == 2 && shown().message == "等待当前猜测首段 · 已合并最新输入", "more than two questions at once");
                asked[1].answer({readings({"你好"}), true, true, ""}); drain();
                const auto newest = asked.size() - 1;
                Check(newest == 2 && asked[newest].prompt.find("shijie") != std::string::npos, "newest line not asked after the wait");
                asked[newest].answer({readings({"你好世界。我来了。", "拟好时节。"}), true, true, ""}); drain();
                Check(asked[0].cancelled->load(), "older question still running");
                asked[0].answer({readings({"过时"}), true, true, ""}); drain();
                Check(shown().phase == DerivedPhase::Ready && shown().results.size() == 2 && shown().can_deliver, "readings not ready");
                Check(shown().results[0].text == "你好世界。我来了。" && shown().result_blocks.size() > 1, "pieces of the reading missing");
                press("Down");
                Check(shown().selected_result == shown().results[1].id, "Down did not choose the next reading");
                command(R"({"v":1,"op":"copy_result","id":"stream-0"})");
                command(R"({"v":1,"op":"select_result","id":"stream-0"})");
                Check(shown().selected_result == shown().results[0].id, "arrow button did not choose the reading");
                const auto first = shown().result_blocks[0].text;
                press("Return");
                Check(client->text == first && client->commits == 1 && shown().results.size() == 1, "Return did not send one piece");
                Check(host->SendAll() && client->text == "你好世界。我来了。", "rest of the reading not sent");
                Check(!host->SendAll() && shown().blocks.empty() && host->model().staged_text() == "旧块", "line left behind, or own blocks sent");

                // A committed word, then stop, ask again, and a refusal.
                host->OnCommit(client.get(), "zaijian");
                Check(shown().blocks.at(0).text == "zaijian" && host->model().staged_text() == "旧块", "committed word went to the wrong place");
                auto last = asked.size() - 1;
                command(R"({"v":1,"op":"cancel_generation"})");
                Check(asked[last].cancelled->load() && shown().phase == DerivedPhase::Failed && shown().blocks.at(0).text == "zaijian", "stop lost the line");
                command(R"({"v":1,"op":"generate"})");
                Check(asked.size() == last + 2 && shown().phase == DerivedPhase::Running, "not asked again");
                asked.back().answer({{}, true, false, "ChatGPT 未登录"}); drain();
                Check(shown().phase == DerivedPhase::Failed && shown().message == "ChatGPT 未登录" && shown().blocks.at(0).text == "zaijian", "reason of the failure lost");
                command(R"({"v":1,"op":"select_all"})"); command(R"({"v":1,"op":"paste","text":"xiexie"})");
                Check(shown().blocks.at(0).text == "xiexie", "paste did not replace the line");

                // Whatever makes the window doubt its place takes the line away.
                for (int scenario = 0; scenario < 5; ++scenario) {
                    if (!host->model().captures(host->model().capture_token()) || !host->model().visible()) host->ShowAndCapture(client.get());
                    host->SelectPlugin(id);
                    host->OnCommit(client.get(), "mima");
                    const auto question = asked.size() - 1;
                    Check(!asked[question].cancelled->load(), "nothing running");
                    if (scenario == 0) host->OnPasswordField(client.get(), true);
                    if (scenario == 1) host->OnSessionProtection(true);
                    if (scenario == 2) host->CloseAndPause();
                    if (scenario == 3) host->SelectPlugin("");
                    if (scenario == 4) { registry.ApplyState(id, true, false); host->Publish(); }
                    Check(asked[question].cancelled->load(), "question outlived its line");
                    asked[question].answer({readings({"密码"}), true, true, ""}); drain();
                    std::ifstream file(root / "buffer.json");
                    const std::string raw((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
                    Check(raw.find("mima") == std::string::npos && raw.find("密码") == std::string::npos, "line outlived its window");
                    if (scenario == 3) Check(shown().blocks.size() == 1 && shown().blocks[0].text == "旧块", "own blocks did not come back");
                    host->OnPasswordField(client.get(), false); host->OnSessionProtection(false);
                    registry.ApplyState(id, true, true);
                }
                std::cout << "Stream input host: line, pause, readings, choice, delivery, stop, privacy passed\n";
                instance.exit();
            }); return true; });
        }); });
        const auto result = instance.exec();
        if (result) status = 1;
        later.reset(); host.reset(); client.reset();
    } catch (const std::exception& error) { std::cerr << "FAILED: " << error.what() << '\n'; status = 1; }
    std::filesystem::remove_all(root);
    return status;
}
