#include "buffer/buffer_service.hpp"
#include <fcitx-utils/eventdispatcher.h>
#include <fcitx/addonmanager.h>
#include <fcitx/inputcontextmanager.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <unistd.h>

using namespace rimes::buffer;
void Check(bool value, const char* detail) { if (!value) throw std::runtime_error(detail); }

class Client final : public fcitx::InputContext {
public:
    explicit Client(fcitx::InputContextManager& manager) : InputContext(manager, "morse-fixture") { created(); }
    ~Client() override { destroy(); }
    const char* frontend() const override { return "morse-fixture"; }
    std::string text;
private:
    void commitStringImpl(const std::string& value) override { text += value; }
    void deleteSurroundingTextImpl(int, unsigned int) override {}
    void forwardKeyImpl(const fcitx::ForwardKeyEvent&) override {}
    void updatePreeditImpl() override {}
};

// The production Buffer service on its own event loop. The keys have a clock of
// their own, so a busy machine cannot turn a dot into a dash.
int main() {
    char pattern[] = "/tmp/xsime-morse-host-XXXXXX";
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
        char name[] = "xsime-morse-fixture", disabled[] = "--disable=all";
        char* args[] = {name, disabled};
        fcitx::Instance instance(2, args);
        instance.addonManager().registerDefaultLoader(nullptr);
        fcitx::EventDispatcher startup;
        startup.attach(&instance.eventLoop());
        std::unique_ptr<Client> client, other;
        std::unique_ptr<fcitx::BufferService> host;
        rimes::plugins::Registry registry;
        constexpr auto id = "builtin.morse";
        registry.Register({id, "摩斯电码", "1", rimes::plugins::Kind::Buffer, {"buffer.write", "audio.play"}});
        registry.ApplyState(id, true, true);
        rimes::runtime::ConfigurationStore config(root / "config");
        auto shown = [&] {
            std::ifstream file(root / "buffer.json");
            Snapshot snapshot;
            Check(ParseSnapshot(std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>()), &snapshot), "snapshot unreadable");
            return snapshot;
        };
        auto key = [&](const char* symbol, bool release, fcitx::InputContext* where = nullptr) {
            fcitx::KeyEvent event(where ? where : client.get(), fcitx::Key(symbol), release);
            return host->HandleEarlyKey(event, false);
        };
        double clock = 1000;
        struct Step { int wait; std::function<void()> action; std::function<bool()> until = {}; };
        int polls = 0;
        std::vector<Step> steps;
        auto at = [&](int wait, std::function<void()> action) { steps.push_back({wait, std::move(action), {}}); };
        auto dot = [&](int gap = 60) { at(gap, [&] { Check(key("space", false), "Space escaped"); }); at(60, [&] { Check(key("space", true), "Space up escaped"); }); };
        auto dash = [&] { at(60, [&] { key("space", false); }); at(220, [&] { key("space", true); }); };
        at(0, [&] {
            client = std::make_unique<Client>(instance.inputContextManager());
            other = std::make_unique<Client>(instance.inputContextManager());
            client->focusIn(); client->setCapabilityFlags(fcitx::CapabilityFlag::Preedit);
            host = std::make_unique<fcitx::BufferService>(&instance, [](auto) {});
            host->BindPlugins(registry, [&](const auto& lease) { return registry.Accepts(lease); }, [&](auto which) { return config.Freeze(which); });
            host->BindMorse([&] { return clock; });
            auto next = config.Load();
            next["plugins"][id] = {{"timing", "fast"}};
            config.Save(next, next.at("revision"));
            next = config.Load();
            host->ConfigurePluginOptions(next);
            host->Configure(false, false, 760, next.at("revision"), "night");
            host->ShowAndCapture(client.get());
            host->model().append("旧块", Origin::Rime);
            Check(host->SelectPlugin(id), "selection");
            Check(shown().morse.shown && shown().blocks.empty() && !shown().ai_text && shown().plugin_options.size() == 1 &&
                  shown().plugin_options[0].value == "fast" && shown().morse.dash_threshold == 0.15, "bar or its speed missing");
            Check(key("BackSpace", false) && host->model().staged_text() == "旧块", "Backspace reached the person's own blocks");
            Check(host->MorseTakesKeys(client.get(), false) && !host->MorseTakesKeys(client.get(), true) && !host->MorseTakesKeys(other.get(), false), "并击 may take the key");
            Check(key("a", false) && key("a", true) && host->model().staged_text() == "旧块", "a letter escaped while keying");
        });
        dot(); dash(); // A
        at(20, [&] { Check(shown().morse.tape.candidate == 'A' && shown().morse.tape.pending.size() == 2 && shown().can_deliver, "letter not forming"); });
        at(450, [&] { Check(shown().results.size() == 1 && shown().results[0].text == "A" && !shown().results[0].ready, "pause did not make a letter"); });
        // A held key which the toolkit reports as many short presses is one dash: T.
        at(20, [&] { key("space", false); });
        for (int turn = 0; turn < 5; ++turn) at(45, [&] { key("space", true); key("space", false); });
        at(10, [&] { key("space", true); });
        at(40, [&] { Check(shown().morse.tape.pending == rimes::morse::Symbols{rimes::morse::Symbol::Dash}, "held key became several presses"); });
        at(1000, [&] {
            Check(shown().phase == DerivedPhase::Ready && shown().results[0].text == "AT" && shown().results[0].ready, "longer pause did not end the word");
            Check(host->SendNext() && client->text == "AT" && host->model().staged_text() == "旧块" && shown().results.empty(), "word not sent");
        });
        dot(); // E, sent before the pause
        at(30, [&] { Check(host->SendAll() && client->text == "AT E", "Return did not finish the letter"); });
        // The key goes down here and comes up in another field: the tone must end.
        at(30, [&] { key("space", false); Check(shown().morse.tape.pressed, "press not shown"); client->focusOut(); other->focusIn(); host->OnDeactivate(client.get(), false); });
        at(30, [&] { key("space", true, other.get()); host->Publish(); Check(!shown().morse.tape.pressed, "key stayed down after the field changed"); });
        at(10, [&] { other->focusOut(); client->focusIn(); host->OnActivate(client.get()); host->ShowAndCapture(client.get()); });
        dot();
        steps.push_back({0, {}, [&, moved = false]() mutable {
            if (!moved) { moved = true; clock += 0.5; }
            return !shown().results.empty();
        }});
        at(0, [&] {
            Check(!shown().results.empty(), "keying did not go on");
            host->OnPasswordField(client.get(), true);
            std::ifstream file(root / "buffer.json");
            const std::string raw((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            Check(raw.find("morse-words") == std::string::npos && raw.find("\"marks\"") == std::string::npos, "protected window tells what was keyed");
            host->OnPasswordField(client.get(), false); host->ShowAndCapture(client.get());
            Check(shown().results.empty() && shown().morse.shown, "keyed text outlived a password field");
            Check(host->SelectPlugin("") && !shown().morse.shown && shown().blocks.size() == 1 && shown().blocks[0].text == "旧块", "own blocks did not come back");
            std::cout << "Morse host: letters, words, held key, delivery, lost key-up, privacy passed\n";
            instance.exit();
        });
        std::size_t next = 0;
        std::unique_ptr<fcitx::EventSourceTime> timer;
        startup.schedule([&] {
            timer = instance.eventLoop().addTimeEvent(CLOCK_MONOTONIC, fcitx::now(CLOCK_MONOTONIC), 1, [&](fcitx::EventSourceTime* source, std::uint64_t) {
                try {
                    if (steps[next].until) {
                        // The service's own timer has to notice this pause.
                        if (!steps[next].until()) {
                            Check(++polls < 200, "own timer did not end the letter");
                            source->setTime(fcitx::now(CLOCK_MONOTONIC) + 50000); source->setOneShot();
                            return true;
                        }
                    } else if (next) { clock += steps[next].wait / 1000.0; host->MorseTick(); }
                    if (steps[next].action) steps[next].action();
                    if (++next < steps.size()) { source->setTime(fcitx::now(CLOCK_MONOTONIC)); source->setOneShot(); }
                    else source->setEnabled(false);
                } catch (const std::exception& error) {
                    std::cerr << "FAILED at step " << next << ": " << error.what() << '\n'; status = 1; source->setEnabled(false); instance.exit();
                }
                return true;
            });
        });
        if (instance.exec()) status = 1;
        timer.reset(); host.reset(); other.reset(); client.reset();
    } catch (const std::exception& error) { std::cerr << "FAILED: " << error.what() << '\n'; status = 1; }
    std::filesystem::remove_all(root);
    return status;
}
