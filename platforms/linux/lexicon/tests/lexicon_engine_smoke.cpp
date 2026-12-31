// 词库学习 with the real librime: learns words by typing, then lets the worker
// record, delete, restore, export and import them while the engine lets go.
#include "engine/rime_engine.hpp"
#include "lexicon/lexicon_process.hpp"
#include "lexicon_task.hpp"
#include "rime_dictionaries.hpp"
#include <algorithm>
#include <chrono>
#include <csignal>
#include <iostream>
#include <poll.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

using namespace rimes::linuxime;
namespace lx = rimes::lexicon;
namespace fs = std::filesystem;
namespace {
using Clock = std::chrono::steady_clock;
#define CHECK(value) do { if (!(value)) { std::cerr << "FAIL " << __LINE__ << ": " #value "\n"; std::exit(1); } } while (false)

struct Host {
    RimeEngine engine;
    RimeEngineOptions options;
    std::string error;
    long pause = 0;

    void Start() {
        if (!engine.Start(options, &error)) { std::cerr << error << '\n'; std::exit(1); }
        const auto deadline = Clock::now() + std::chrono::seconds(180);
        while (!engine.PollMaintenance(&error)) {
            CHECK(Clock::now() < deadline);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
    std::string Type(const std::string& keys, int choice = 0) {
        const auto session = engine.CreateSession(&error);
        CHECK(session != 0 && engine.SelectSchema(session, "rime_ice", &error));
        EngineSnapshot state;
        for (const char key : keys) CHECK(engine.ProcessKey(session, key, 0, &state, &error) && state.handled);
        for (int i = 0; i < choice; ++i) CHECK(engine.ProcessKey(session, 0xff54, 0, &state, &error));
        CHECK(engine.ProcessKey(session, ' ', 0, &state, &error));
        const auto text = state.commit_text;
        engine.DestroySession(session);
        return text;
    }
    lx::Json Run(const std::string& order, bool expect_ready = true) {
        LexiconProcess process;
        CHECK(process.Start(options.shared_data_dir, options.user_data_dir, options.log_dir, order));
        lx::Json result;
        bool ready = false;
        Clock::time_point since;
        for (bool open = true; open;) {
            pollfd source{process.Socket(), POLLIN, 0};
            CHECK(poll(&source, 1, 60000) == 1);
            open = process.Read([&](const std::string& line) {
                if (line == lx::channel::kReady || line == lx::channel::kReadyToWrite) {
                    ready = true;
                    since = Clock::now();
                    CHECK(engine.BeginDictionaryWork(&error) && !engine.PollMaintenance(&error) && engine.CreateSession(&error) == 0);
                    CHECK(process.Go(engine.UserLockDescriptor()));
                } else if (line == lx::channel::kReleased) {
                    if (!engine.EndDictionaryWork(&error)) { std::cerr << error << '\n'; std::exit(1); }
                    pause = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - since).count();
                } else result = lx::Json::parse(line);
            }) != lx::channel::Input::Closed;
        }
        CHECK(ready == expect_ready && !result.is_null());
        std::cout << "  " << result.dump() << (ready ? "  pause " + std::to_string(pause) + " ms" : "") << '\n';
        CHECK(engine.IsHealthy());
        return result;
    }
};
} // namespace

int main(int argc, char** argv) {
    if (argc != 3) { std::cerr << "Usage: rimes-lexicon-engine-smoke <shared-data-dir> <empty-user-dir>\n"; return 2; }
    umask(0077);
    Host host;
    host.options.shared_data_dir = argv[1];
    host.options.user_data_dir = argv[2];
    host.options.log_dir = host.options.user_data_dir / "log";
    host.options.full_maintenance_check = true;
    host.options.wait_for_maintenance = false;
    fs::create_directories(host.options.log_dir);
    host.Start();
    const lx::Storage storage(host.options.user_data_dir);
    const std::string dictionary = lx::MacLexicons().front().dictionary;
    const auto library = [&] { return lx::ReadLibrary(dictionary, storage.Reader()); };
    const auto ask = [&](lx::Request::Kind kind) {
        lx::Request request;
        request.kind = kind;
        request.id = rimes::runtime::RandomID();
        request.dictionary = dictionary;
        return request;
    };
    const auto run = [&](const lx::Request& request, bool expect_ready = true) {
        request.Save(storage);
        return host.Run(lx::Json{{"request", request.id}}.dump(), expect_ready);
    };

    std::cout << "learn by typing\n";
    const auto first = host.Type("pingguo"), other = host.Type("xiangjiao");
    std::cout << "  " << first << ' ' << other << '\n';
    CHECK(!first.empty() && !other.empty() && storage.HasDictionary(dictionary));
    CHECK(host.Run("{}").at("ok") == true); // the daily record
    CHECK(library().entries.size() >= 2);
    CHECK(host.Run("{}", false).value("idle", false)); // and only one a day

    const auto learned = host.Type("putao");
    CHECK(run(ask(lx::Request::Kind::Capture)).at("added") == 1);
    const auto days = library().days;
    CHECK(!days.empty() && days.front().added.size() == 1 && days.front().added.front().key.word == learned);
    const auto key = days.front().added.front().key;

    std::cout << "delete and undo\n";
    auto request = ask(lx::Request::Kind::Delete);
    request.words = {key};
    const auto deleted = run(request);
    CHECK(deleted.at("ok") == true && deleted.at("count") == 1 && library().entries.count(key) == 0);
    auto undo = ask(lx::Request::Kind::Undo);
    undo.round = deleted.at("round");
    CHECK(run(undo).at("ok") == true && library().entries.count(key) == 1);
    CHECK(run(undo, false).at("message") == lx::Message(lx::Error::AlreadyUndone));

    std::cout << "export, import\n";
    auto exported = ask(lx::Request::Kind::Export);
    CHECK(run(exported).at("ok") == true);
    const auto text = storage.Transfers().Read(exported.id + lx::kExportName, lx::kTransferLimit);
    CHECK(text && text->find(learned) != std::string::npos);
    auto import = ask(lx::Request::Kind::Import);
    storage.Transfers().Write(import.id + lx::kImportName, "犀术试词\txi shu shi ci \t4\n");
    CHECK(run(import).at("count") == 1);
    CHECK(run(ask(lx::Request::Kind::Capture)).at("ok") == true);
    CHECK((library().entries.at({"犀术试词", "xi shu shi ci"}) == 4));
    auto snapshot = ask(lx::Request::Kind::Import);
    storage.Transfers().Write(snapshot.id + lx::kImportName, "# Rime user dictionary\n#@/db_name\t" + dictionary +
        "\n#@/db_type\tuserdb\n#@/rime_version\t1.17.0\n#@/tick\t9\n#@/user_id\ttest\nxi shu kuai zhao \t犀术快照\tc=6 d=1 t=9\n");
    CHECK(run(snapshot).at("ok") == true);
    CHECK(run(ask(lx::Request::Kind::Capture)).at("ok") == true);
    bool restored = false;
    for (const auto& [entry, count] : library().entries) restored = restored || (entry.word == "犀术快照" && count == 6);
    CHECK(restored);

    std::cout << "killed between backup and import\n";
    CHECK(host.engine.BeginDictionaryWork(&host.error));
    const int lock = host.engine.UserLockDescriptor();
    const auto child = fork();
    if (child == 0) {
        struct Dying : lx::RimeDictionaries {
            using RimeDictionaries::RimeDictionaries;
            int Import(const std::string&, const fs::path&) override { raise(SIGKILL); return -1; }
        };
        lx::Request dying;
        dying.kind = lx::Request::Kind::Delete;
        dying.dictionary = dictionary;
        dying.words = {key};
        lx::Task task(storage, dying);
        (void)task.Prepare();
        Dying rime(argv[1], argv[2], host.options.log_dir.string());
        task.Run(rime);
        _exit(1);
    }
    int status = 0;
    CHECK(lock >= 0 && waitpid(child, &status, 0) == child && WIFSIGNALED(status));
    CHECK(host.engine.EndDictionaryWork(&host.error));
    // Two rounds of the same second stand in no particular order.
    const auto rounds = library().rounds;
    const auto open = std::find_if(rounds.begin(), rounds.end(), [](const auto& round) { return !round.undone_at; });
    CHECK(rounds.size() == 2 && open != rounds.end() && storage.List(lx::Files(dictionary).Backups()).size() == 5);
    undo.round = open->id;
    CHECK(run(undo).at("ok") == true && library().entries.count(key) == 1);
    CHECK(host.Type("putao") == learned);

    std::cout << "a worker without the lock opens nothing\n";
    {
        LexiconProcess process;
        CHECK(process.Start(argv[1], argv[2], host.options.log_dir, "{\"request\":\"" + [&] { auto r = ask(lx::Request::Kind::Capture); r.Save(storage); return r.id; }() + "\"}"));
        bool ready = false, answered = false;
        for (bool open = true; open;) {
            pollfd source{process.Socket(), POLLIN, 0};
            CHECK(poll(&source, 1, 60000) == 1);
            open = process.Read([&](const std::string& line) {
                if (line == lx::channel::kReady) { ready = true; CHECK(process.Go(STDERR_FILENO)); }
                else answered = true;
            }) != lx::channel::Input::Closed;
        }
        CHECK(ready && !answered);
    }
    std::cout << "an engine that was shut down behind our back opens again\n";
    CHECK(host.engine.BeginDictionaryWork(&host.error));
    rime_get_api()->finalize();
    CHECK(host.engine.EndDictionaryWork(&host.error) && host.engine.IsHealthy());
    CHECK(host.Type("putao") == learned);
    std::cout << "dictionary work given up for a redeployment\n";
    CHECK(host.engine.BeginDictionaryWork(&host.error) && host.engine.StartBackgroundMaintenance(true, &host.error));
    while (!host.engine.PollMaintenance(&host.error)) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(host.Type("putao") == learned);

    std::cout << "restart\n";
    host.engine.Stop();
    CHECK(!host.engine.EndDictionaryWork(&host.error) && host.engine.UserLockDescriptor() < 0);
    host.Start();
    CHECK(run(ask(lx::Request::Kind::Capture)).at("ok") == true && library().entries.count(key) == 1);
    host.engine.Stop();
    std::cout << "lexicon engine smoke passed\n";
}
