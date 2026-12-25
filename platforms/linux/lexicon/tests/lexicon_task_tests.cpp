#include "lexicon_channel.hpp"
#include "lexicon_task.hpp"
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <sstream>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace rimes::lexicon;
namespace fs = std::filesystem;
namespace {
#define CHECK(value) do { if (!(value)) { std::cerr << "FAIL " << __LINE__ << ": " #value "\n"; std::exit(1); } } while (false)

constexpr double kNow = 1798000000; // invented; the day follows the local zone
void Put(const fs::path& path, const std::string& text, mode_t mode = 0600) {
    std::ofstream(path, std::ios::binary) << text;
    chmod(path.c_str(), mode);
}
std::string Get(const fs::path& path) {
    std::ostringstream text;
    text << std::ifstream(path, std::ios::binary).rdbuf();
    return text.str();
}
// Counts as librime merges them: the larger one wins, a negative one removes.
struct FakeRime : Dictionaries {
    std::map<std::string, Entries> dictionaries;
    int fail_export_after = -1, exports = 0;
    bool refuse_import = false, ignore_import = false;
    int Export(const std::string& dictionary, const fs::path& file) override {
        if (fail_export_after >= 0 && exports++ >= fail_export_after) return -1;
        std::string text = "# Rime user dictionary export\n";
        for (const auto& [key, count] : dictionaries.at(dictionary)) text += key.word + "\t" + key.code + "\t" + std::to_string(count) + "\n";
        Put(file, text);
        return static_cast<int>(dictionaries.at(dictionary).size());
    }
    int Import(const std::string& dictionary, const fs::path& file) override {
        if (refuse_import) return -1;
        int rows = 0;
        std::istringstream lines(Get(file));
        for (std::string line; std::getline(lines, line);) {
            if (line.empty() || line[0] == '#') continue;
            const auto a = line.find('\t'), b = line.find('\t', a + 1);
            const Key key{line.substr(0, a), line.substr(a + 1, b - a - 1)};
            const auto count = std::stoll(line.substr(b + 1));
            ++rows;
            if (ignore_import) continue;
            auto& entries = dictionaries[dictionary];
            if (count < 0) entries.erase(key);
            else entries[key] = std::max(entries[key], static_cast<std::int64_t>(count));
        }
        return rows;
    }
    bool Restore(const fs::path& file) override { restored = Get(file); return file.string().size() > 11 && file.string().rfind(".userdb.txt") == file.string().size() - 11; }
    std::string restored;
};
struct Fixture {
    fs::path root;
    std::optional<Storage> storage;
    FakeRime rime;
    Fixture() {
        char name[] = "/tmp/rimes-lexicon-XXXXXX";
        root = mkdtemp(name);
        storage.emplace(root);
        for (const auto& lexicon : MacLexicons()) {
            fs::create_directory(root / (std::string(lexicon.dictionary) + ".userdb"));
            rime.dictionaries[lexicon.dictionary] = {{{"苹果", "ping guo"}, 3}, {{"香蕉", "xiang jiao"}, 1}};
        }
    }
    ~Fixture() { fs::remove_all(root); }
    std::string Dictionary() const { return MacLexicons().front().dictionary; }
    Json Do(Request request, double now = kNow) {
        Task task(*storage, std::move(request), now);
        if (!task.Prepare()) return {{"idle", true}};
        task.Run(rime);
        return task.Finish();
    }
    std::string Refused(Request request, double now = kNow) {
        try { (void)Do(std::move(request), now); } catch (const std::exception& error) { return FailureResult(error).at("message"); }
        return "";
    }
    Request Ask(Request::Kind kind) const {
        Request request;
        request.kind = kind;
        request.id = rimes::runtime::RandomID();
        request.dictionary = Dictionary();
        return request;
    }
    Library Read() const { return ReadLibrary(Dictionary(), storage->Reader()); }
    // The words of every backup.
    std::multiset<std::set<Key>> Backups() const {
        std::multiset<std::set<Key>> result;
        const Files files(Dictionary());
        for (const auto& name : storage->List(files.Backups())) {
            std::set<Key> words;
            for (const auto& [key, count] : ParseExport(*storage->Read(files.Backups() + "/" + name, kStateLimit))) words.insert(key);
            result.insert(words);
        }
        return result;
    }
    bool TransfersEmpty() const { return !fs::exists(storage->TransferRoot()) || fs::is_empty(storage->TransferRoot()); }
};

void DailyRecord() {
    Fixture f;
    auto result = f.Do({});
    CHECK(result.at("captured") == MacLexicons().size() && result.at("failed") == 0 && result.at("added") == 0);
    CHECK(f.Do({}).value("idle", false)); // once a day
    f.rime.dictionaries[f.Dictionary()][{"葡萄", "pu tao"}] = 1;
    f.rime.dictionaries[f.Dictionary()][{"苹果", "ping guo"}] = 5;
    result = f.Do({}, kNow + 86400);
    CHECK(result.at("added") == 1 && result.at("reused") == 1);
    const auto library = f.Read();
    CHECK(!library.days.empty() && library.days.front().added.front().key.word == "葡萄");
    CHECK(result.dump().find("葡萄") == std::string::npos);
    struct stat entry{};
    CHECK(stat((f.root / kDirectoryName / f.Dictionary() / "state.tsv").c_str(), &entry) == 0 && (entry.st_mode & 0777) == 0600);
    CHECK(stat((f.root / kDirectoryName / f.Dictionary()).c_str(), &entry) == 0 && (entry.st_mode & 0777) == 0700);
    CHECK(f.TransfersEmpty());
}
void OneDamagedRecordLeavesTheOthers() {
    Fixture f;
    (void)f.Do({});
    const auto state = f.root / kDirectoryName / f.Dictionary() / "state.tsv";
    const auto before = Get(state);
    chmod(state.c_str(), 0644); // not private any more: refused, and kept
    const auto result = f.Do({}, kNow + 86400);
    CHECK(result.at("ok") == false && result.at("failed") == 1 && result.at("captured") == MacLexicons().size() - 1);
    CHECK(Get(state) == before);
    fs::remove(state);
    const auto elsewhere = f.root / "elsewhere";
    Put(elsewhere, "untouched");
    fs::create_symlink(elsewhere, state);
    CHECK(!f.Refused(f.Ask(Request::Kind::Capture), kNow + 86400).empty() && Get(elsewhere) == "untouched");
}
void NoDictionaryYet() {
    Fixture f;
    for (const auto& lexicon : MacLexicons()) fs::remove(f.root / (std::string(lexicon.dictionary) + ".userdb"));
    CHECK(f.Do({}).value("idle", false));
    CHECK(f.Refused(f.Ask(Request::Kind::Capture)) == Message(Error::ExportFailed));
    CHECK(f.Refused(f.Ask(Request::Kind::Export)) == Message(Error::TransferExportFailed));
}
void DeleteAndUndo() {
    Fixture f;
    (void)f.Do({});
    auto request = f.Ask(Request::Kind::Delete);
    request.words = {{"苹果", "ping guo"}};
    const auto result = f.Do(request);
    CHECK(result.at("ok") == true && result.at("count") == 1 && result.dump().find("苹果") == std::string::npos);
    CHECK(f.rime.dictionaries[f.Dictionary()].count({"苹果", "ping guo"}) == 0);
    CHECK(f.storage->List(Files(f.Dictionary()).Backups()).size() == 1);
    CHECK(f.Read().deleted.count({"苹果", "ping guo"}) == 1);
    auto undo = f.Ask(Request::Kind::Undo);
    undo.round = result.at("round");
    CHECK(f.Do(undo).at("ok") == true);
    CHECK((f.rime.dictionaries[f.Dictionary()].at({"苹果", "ping guo"}) == 3));
    CHECK(f.Backups().size() == 2 && f.Backups().count({{"香蕉", "xiang jiao"}}) == 1); // as it was before the undo
    CHECK(f.Refused(undo) == Message(Error::AlreadyUndone));
    undo.round = "20260101-000000-abcd";
    CHECK(f.Refused(undo) == Message(Error::RoundNotFound));
    CHECK(f.TransfersEmpty());
}
void DeletionFailures() {
    Fixture f;
    (void)f.Do({});
    auto request = f.Ask(Request::Kind::Delete);
    CHECK(f.Refused(request) == Message(Error::NothingToDelete));
    request.words = {{"苹果", "ping guo"}};
    // Rime took no change: nothing may claim that a word was deleted.
    f.rime.ignore_import = true;
    CHECK(f.Refused(request) == Message(Error::DeleteRejected) && f.Read().rounds.empty());
    f.rime.ignore_import = false;
    // No backup, no deletion.
    const auto backups = f.root / kDirectoryName / Files(f.Dictionary()).Backups();
    fs::remove_all(backups);
    Put(backups, "in the way");
    CHECK(!f.Refused(request).empty() && f.rime.dictionaries[f.Dictionary()].size() == 2);
    fs::remove(backups);
    // The words are gone but could not be read again: the round stays, so that
    // the person can take it back.
    f.rime.exports = 0;
    f.rime.fail_export_after = 1;
    CHECK(f.Refused(request) == Message(Error::ExportFailed));
    CHECK(f.rime.dictionaries[f.Dictionary()].size() == 1 && f.Read().rounds.size() == 1);
    f.rime.fail_export_after = -1;
    auto undo = f.Ask(Request::Kind::Undo);
    undo.round = f.Read().rounds.front().id;
    CHECK(f.Do(undo).at("ok") == true && f.rime.dictionaries[f.Dictionary()].size() == 2);
}
void TenBackupsStay() {
    Fixture f;
    (void)f.Do({});
    for (int i = 0; i < 12; ++i) {
        f.rime.dictionaries[f.Dictionary()][{"词" + std::to_string(i), "ci"}] = 1;
        auto request = f.Ask(Request::Kind::Delete);
        request.words = {{"词" + std::to_string(i), "ci"}};
        CHECK(f.Do(request, kNow + i).at("ok") == true);
    }
    CHECK(f.storage->List(Files(f.Dictionary()).Backups()).size() == kKeptBackups && f.Read().rounds.size() == 12);
}
void Transfers() {
    Fixture f;
    auto request = f.Ask(Request::Kind::Import);
    CHECK(!f.Refused(request).empty()); // no file
    f.storage->Transfers().Write(request.id + kImportName, "樱桃\tying tao\t2\n");
    const auto result = f.Do(request);
    CHECK(result.at("count") == 1 && result.at("message").get<std::string>().rfind("已向", 0) == 0);
    CHECK((f.rime.dictionaries[f.Dictionary()].at({"樱桃", "ying tao"}) == 2));
    f.storage->Transfers().Write(request.id + kImportName, std::string("樱桃\0", 7));
    CHECK(f.Refused(request) == Message(Error::TransferHasNul));
    f.storage->Transfers().Write(request.id + kImportName, "樱桃\tying tao\t2\n");
    f.rime.refuse_import = true;
    CHECK(f.Refused(request) == Message(Error::TransferImportFailed));
    f.storage->RemoveTransfers(request.id);
    const auto snapshot = "# Rime user dictionary\n#@/db_name\t" + f.Dictionary() + "\n#@/db_type\tuserdb\nying tao \t樱桃\tc=2 d=1 t=1\n";
    f.storage->Transfers().Write(request.id + kImportName, snapshot);
    CHECK(f.Do(request).at("ok") == true && f.rime.restored.find("樱桃") != std::string::npos);
    f.storage->RemoveTransfers(request.id);
    request = f.Ask(Request::Kind::Export);
    CHECK(f.Do(request).at("count") == 3);
    CHECK(f.storage->Transfers().Read(request.id + kExportName, kTransferLimit)->find("樱桃") != std::string::npos);
    f.storage->RemoveTransfers(request.id);
    CHECK(f.TransfersEmpty());
}
void ImportsAreBackedUp() {
    const std::set<Key> before = {{"苹果", "ping guo"}, {"香蕉", "xiang jiao"}};
    for (const bool snapshot : {false, true}) {
        Fixture f;
        (void)f.Do({}); // makes the folder
        auto request = f.Ask(Request::Kind::Import);
        const auto give = [&] {
            f.storage->Transfers().Write(request.id + kImportName, snapshot
                ? "# Rime user dictionary\n#@/db_name\t" + f.Dictionary() + "\n#@/db_type\tuserdb\nying tao \t樱桃\tc=2 d=1 t=1\n"
                : std::string("樱桃\tying tao\t2\n"));
        };
        const auto untouched = [&] { return f.rime.restored.empty() && f.rime.dictionaries[f.Dictionary()].size() == 2; };
        // No backup, no import.
        give();
        f.rime.fail_export_after = 0;
        CHECK(f.Refused(request) == Message(Error::ExportFailed) && untouched());
        f.rime.fail_export_after = -1;
        const auto folder = f.root / kDirectoryName / Files(f.Dictionary()).Backups();
        Put(folder, "in the way");
        give();
        CHECK(!f.Refused(request).empty() && untouched());
        fs::remove(folder);
        give();
        CHECK(f.Do(request).at("ok") == true && f.Backups() == std::multiset<std::set<Key>>({before}));
        for (int i = 0; i < 12; ++i) { give(); (void)f.Do(request, kNow + i); }
        CHECK(f.Backups().size() == kKeptBackups);
        // Nothing learned yet: nothing to keep.
        Fixture fresh;
        fs::remove(fresh.root / (fresh.Dictionary() + ".userdb"));
        fresh.storage->Transfers().Write(request.id + kImportName, "樱桃\tying tao\t2\n");
        CHECK(fresh.Do(request).at("ok") == true && fresh.Backups().empty());
    }
}
void Requests() {
    Fixture f;
    auto request = f.Ask(Request::Kind::Delete);
    request.words = {{"苹果", "ping guo"}};
    request.Save(*f.storage);
    const auto copy = Request::Read(*f.storage, request.id);
    CHECK(copy.kind == request.kind && copy.words == request.words && copy.dictionary == request.dictionary && copy.Writes());
    const auto refused = [&](const std::string& id) { try { (void)Request::Read(*f.storage, id); return false; } catch (const std::exception&) { return true; } };
    CHECK(refused("../../etc/passwd") && refused(rimes::runtime::RandomID()));
    request.dictionary = "luna_pinyin"; // another input method's name for a dictionary
    request.Save(*f.storage);
    CHECK(refused(request.id));
    f.storage->Transfers().Write(request.id + ".json", "{\"kind\":");
    CHECK(refused(request.id));
}
void Channel() {
    int pair[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    int passed = open("/dev/null", O_RDONLY), received = -1;
    CHECK(channel::Send(pair[0], channel::kGo, passed) && channel::Send(pair[0], "second"));
    channel::Reader reader;
    std::vector<std::string> lines;
    while (lines.size() < 2) CHECK(reader.Read(pair[1], [&](const std::string& line) { lines.push_back(line); }, &received) == channel::Input::More);
    CHECK(lines[0] == channel::kGo && lines[1] == "second" && received >= 0 && fcntl(received, F_GETFD) == FD_CLOEXEC);
    close(pair[0]);
    CHECK(reader.Read(pair[1], [](const std::string&) {}) == channel::Input::Closed);
    CHECK(!channel::Send(pair[1], "nobody"));
}
} // namespace
int main() {
    DailyRecord();
    OneDamagedRecordLeavesTheOthers();
    NoDictionaryYet();
    DeleteAndUndo();
    DeletionFailures();
    TenBackupsStay();
    ImportsAreBackedUp();
    Transfers();
    Requests();
    Channel();
    std::cout << "lexicon task tests passed\n";
}
