// 词库学习 inside the real Fcitx5 addon with the real librime: the pause, what
// a person was typing, keys during a record, the lock screen and the consent.
#include "configuration.hpp"
#include "lexicon_host.hpp"
#include "official_catalog.hpp"
#include "session_fixture.hpp"
#include <fcitx-utils/eventdispatcher.h>
#include <fcitx-utils/testing.h>
#include <fcitx/addonmanager.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/inputmethodengine.h>
#include <fcitx/inputmethodgroup.h>
#include <fcitx/inputmethodmanager.h>
#include <fcitx/inputpanel.h>
#include <fcitx/instance.h>
#include <future>
#include <iostream>
#include <algorithm>
#include <testfrontend_public.h>
#include <thread>
#include <unistd.h>

namespace rt = rimes::runtime;
namespace lx = rimes::lexicon;
using lx::Json;
using namespace std::chrono_literals;
void Check(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}
Json Call(const Json& command) { return rimes::desktop::LexiconCall(command.dump()); }
void Ready(const char* what, const std::function<bool()>& ready) {
    const auto until = std::chrono::steady_clock::now() + 240s;
    while (std::chrono::steady_clock::now() < until) {
        if (ready()) return;
        std::this_thread::sleep_for(20ms);
    }
    throw std::runtime_error(std::string("deadline: ") + what);
}
int main(int argc, char** argv) {
    if (argc != 4) return 2;
    char temporary[] = "/tmp/xsime-lexicon-fcitx-XXXXXX";
    if (!mkdtemp(temporary)) return 1;
    const std::filesystem::path root(temporary);
    int result = 0;
    try {
        for (const auto* name : {"RIMES_USER_DIR", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR"})
            setenv(name, temporary, 1);
        setenv("RIMES_LOG_DIR", (root / "log").c_str(), 1);
        setenv("RIMES_BUFFER_HEADLESS", "1", 1);
        setenv("RIMES_CAPSULE_HEADLESS", "1", 1);
        setenv("RIMES_BUFFER_AUTO_CAPTURE", "0", 1);
        setenv("RIMES_PRIVATE_SESSION_TEST", "1", 1);
        rt::ConfigurationStore configuration(root / "configuration");
        const auto configure = [&](bool daily) {
            auto config = configuration.Load();
            config["gatewayEnabled"] = false;
            auto fields = rt::ConfigurationStore::NormalizePlugin(lx::kPluginID, Json::object());
            fields["recordsDaily"] = daily;
            config["plugins"][lx::kPluginID] = fields;
            configuration.Save(config, config.at("revision"));
        };
        configure(false);
        const auto bundled = rimes::plugins::BundledPackages();
        rimes::plugins::PackageStore packages(root / "plugins", rimes::plugins::OfficialCatalog(), bundled,
                                              rimes::plugins::CompiledAdapters(), RIMES_PRODUCT_VERSION);
        const auto enable = [&](bool enabled) {
            const auto installed = packages.Inspect(lx::kPluginID);
            if (!installed.installed) packages.Install(lx::kPluginID, bundled.at(lx::kPluginID), installed.grant);
            packages.Enable(lx::kPluginID, enabled, packages.Inspect(lx::kPluginID).grant);
        };
        enable(false);
        const lx::Storage storage(root);
        const std::string dictionary = lx::MacLexicons().front().dictionary;
        const auto run = [&](lx::Request::Kind kind, const std::vector<lx::Key>& words = {}, const std::string& source = "", const std::string& destination = "") {
            lx::Request request;
            request.kind = kind;
            request.id = rt::RandomID();
            request.dictionary = dictionary;
            request.words = words;
            const auto answer = rimes::desktop::LexiconRun(storage, request, source, destination,
                [](const std::string& command) { return rimes::desktop::LexiconCall(command); });
            std::cout << "  " << answer.dump() << '\n';
            return answer;
        };
        fcitx::setupTestingEnvironment(argv[1], {argv[2]}, {argv[3]});
        char name[] = "lexicon-fcitx-e2e", disabled[] = "--disable=all", enabled[] = "--enable=testfrontend,testui,rimes";
        char* args[] = {name, disabled, enabled};
        fcitx::Instance instance(3, args);
        SessionFixture session(instance.eventLoop());
        instance.addonManager().registerDefaultLoader(nullptr);
        fcitx::EventDispatcher dispatcher;
        dispatcher.attach(&instance.eventLoop());
        std::thread driver;
        const auto main = [&](std::function<void()> action) {
            auto promise = std::make_shared<std::promise<void>>();
            auto done = promise->get_future();
            dispatcher.schedule([action, promise] {
                try { action(); promise->set_value(); } catch (...) { promise->set_exception(std::current_exception()); }
            });
            Check(done.wait_for(2s) == std::future_status::ready, "the input loop was blocked");
            done.get();
        };
        dispatcher.schedule([&] {
            auto& manager = instance.inputMethodManager();
            Check(manager.entry("rimes"), "addon missing");
            if (!manager.groupCount()) {
                manager.addEmptyGroup("Default");
                manager.setGroupOrder({"Default"});
            }
            fcitx::InputMethodGroup group("Default");
            group.setDefaultLayout("us");
            group.inputMethodList().emplace_back(fcitx::InputMethodGroupItem("rimes"));
            group.setDefaultInputMethod("rimes");
            manager.setGroup(group);
            manager.setCurrentGroup("Default");
            auto* frontend = instance.addonManager().addon("testfrontend", true);
            Check(frontend, "frontend missing");
            const auto id = frontend->call<fcitx::ITestFrontend::createInputContext>("external-editor");
            auto* ic = instance.inputContextManager().findByUUID(id);
            instance.setCurrentInputMethod(ic, "rimes", true);
            ic->setCapabilityFlags(fcitx::CapabilityFlag::Preedit);
            ic->focusIn();
            driver = std::thread([&, frontend, ic] {
                const auto key = [&](const std::string& value, bool release = false) {
                    fcitx::KeyEvent event(ic, fcitx::Key(value), release, 0);
                    ic->keyEvent(event);
                    return event.accepted();
                };
                const auto mode = [&] {
                    const auto* entry = instance.inputMethodManager().entry("rimes");
                    return dynamic_cast<fcitx::InputMethodEngineV2*>(instance.addonManager().addon("rimes"))->subMode(*entry, *ic);
                };
                const auto type = [&](const std::string& keys) {
                    main([&] { for (const char c : keys) Check(key(std::string(1, c)), "key not taken"); });
                };
                const auto commit = [&](const std::string& expected) {
                    main([&] {
                        frontend->call<fcitx::ITestFrontend::pushCommitExpectation>(expected);
                        Check(key("space"), "space not taken");
                    });
                };
                try {
                    Ready("deployment", [&] { std::string now; main([&] { now = mode(); }); return now != "Deploying"; });
                    type("pingguo"); commit("苹果");
                    Check(!run(lx::Request::Kind::Capture).at("ok").get<bool>(), "a disabled plug-in recorded words");
                    enable(true);
                    Ready("plug-in", [&] { return Call({{"op", "check"}}).at("ok").get<bool>(); });
                    Check(Call({{"op", "check"}}).value("idle", false), "recorded without the person's consent");
                    Check(!std::filesystem::exists(root / lx::kDirectoryName), "records exist before the first request");

                    std::cout << "waits for unfinished input\n";
                    type("ni");
                    auto waiting = std::async(std::launch::async, [&] { return run(lx::Request::Kind::Capture); });
                    Check(waiting.wait_for(2s) == std::future_status::timeout, "did not wait for the composition");
                    std::string preedit;
                    main([&] { preedit = ic->inputPanel().preedit().toString() + ic->inputPanel().clientPreedit().toString(); });
                    Check(!preedit.empty(), "the composition was lost");
                    commit("你");
                    Check(waiting.get().at("ok").get<bool>(), "record failed after the commit");
                    std::cout << "and says so when it takes too long\n";
                    type("ni");
                    Check(!run(lx::Request::Kind::Capture).at("ok").get<bool>(), "took the dictionaries from a composition");
                    commit("你");

                    std::cout << "a key during the record\n";
                    std::this_thread::sleep_for(600ms);
                    bool hit = false;
                    for (int attempt = 0; attempt < 5 && !hit; ++attempt) {
                        waiting = std::async(std::launch::async, [&] { return run(lx::Request::Kind::Capture); });
                        while (!hit && waiting.wait_for(1ms) != std::future_status::ready) main([&] {
                            if (mode() != "Deploying") return;
                            hit = true;
                            Check(key("n") && key("i"), "a key was lost during the record");
                        });
                        if (hit) { std::this_thread::sleep_for(300ms); commit("你"); }
                        Check(waiting.get().at("ok").get<bool>(), "the interrupted record did not come back");
                    }
                    Check(hit, "no attempt met the pause");

                    std::cout << "中/英 and the scheme stay\n";
                    std::string scheme;
                    bool taken = true;
                    main([&] { scheme = mode(); key("Shift_L"); key("Shift+Shift_L", true); taken = key("a"); });
                    Check(!taken && !scheme.empty(), "Shift did not switch to English");
                    std::this_thread::sleep_for(600ms);
                    const auto entries = lx::ReadLibrary(dictionary, storage.Reader()).entries;
                    const auto target = std::find_if(entries.begin(), entries.end(), [](const auto& entry) { return entry.first.word == "苹果"; });
                    Check(target != entries.end(), "the typed word was not learned");
                    Check(run(lx::Request::Kind::Delete, {target->first}).at("count") == 1, "delete");
                    main([&] { taken = key("a"); Check(mode() == scheme, "the scheme changed"); });
                    Check(!taken, "English mode was lost");
                    main([&] { key("Shift_L"); key("Shift+Shift_L", true); });
                    type("ni"); commit("你");

                    std::cout << "export and import\n";
                    const auto file = (root / "learned.tsv").string();
                    Check(run(lx::Request::Kind::Export, {}, "", file).at("ok") == true && std::filesystem::file_size(file) > 0, "export");
                    Check(run(lx::Request::Kind::Import, {}, file).at("ok") == true, "import");
                    Check(std::filesystem::is_empty(storage.TransferRoot()), "a request left files behind");

                    std::cout << "locked\n";
                    main([&] { session.Saver(true); });
                    std::this_thread::sleep_for(500ms);
                    Check(!run(lx::Request::Kind::Capture).at("ok").get<bool>(), "worked behind the lock screen");
                    main([&] { session.Saver(false); });
                    std::this_thread::sleep_for(500ms);

                    std::cout << "daily record\n";
                    const auto state = root / lx::kDirectoryName / dictionary / "state.tsv";
                    std::filesystem::remove(state);
                    configure(true);
                    Json daily;
                    Ready("daily record", [&] { daily = Call({{"op", "check"}}); return !daily.value("idle", false); });
                    Check(daily.at("captured") == 1 && std::filesystem::exists(state), "daily record");
                    Check(Call({{"op", "check"}}).value("idle", false), "recorded twice on one day");
                    Check(!Call({{"op", "run"}, {"request", "../state"}}).at("ok").get<bool>() && !Call({{"op", "x"}}).at("ok").get<bool>(), "bad request");
                    enable(false);
                    Ready("revocation", [&] { return !Call({{"op", "check"}}).at("ok").get<bool>(); });
                    type("ni"); commit("你");
                    std::cout << "PASS: 词库学习 in the real addon\n";
                } catch (const std::exception& error) {
                    std::cerr << "FAIL: " << error.what() << " (artifacts " << root << ")\n";
                    result = 1;
                }
                dispatcher.schedule([&] { instance.exit(); });
            });
        });
        try { instance.exec(); } catch (const fcitx::InstanceQuietQuit&) {}
        if (driver.joinable()) driver.join();
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        result = 1;
    }
    if (!result) std::filesystem::remove_all(root);
    return result;
}
