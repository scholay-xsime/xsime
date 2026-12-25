// Copyright 2026 scholay
// SPDX-License-Identifier: Apache-2.0
//
// Usage: capsule_sync_core_tests <fixtures folder> [dump folder]
// fixtures/*.json hold the answers of the Mac's own Swift code; see README.md.
#include "../codec.hpp"
#include "../posix_files.hpp"
#include "../text.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <sys/stat.h>
#include <unistd.h>

using namespace rimes::capsule_sync;
using Json = nlohmann::json;

namespace {
int failures = 0, checks = 0;
void Check(bool ok, const std::string& what) {
    ++checks;
    if (ok) return;
    ++failures;
    if (failures < 40) std::cerr << "FAILED: " << what << '\n';
}
template <typename Body> std::string Kind(Body body) {
    static const char* const names[] = {"InvalidRoot", "NotCloudManaged", "Unavailable", "MediaUnavailable",
                                        "UnsafeItem", "MalformedDocument", "Conflict", "FileOperation"};
    try {
        body();
    } catch (const Failure& failure) {
        return names[static_cast<int>(failure.code)];
    }
    return "ok";
}

std::string Slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
// Like an editor or a sync program: a new file takes the old one's place.
void Put(const fs::path& path, const std::string& bytes) {
    fs::create_directories(path.parent_path());
    const auto staged = path.parent_path() / ".test-staged";
    { std::ofstream(staged, std::ios::binary) << bytes; }
    chmod(staged.c_str(), 0600);
    fs::rename(staged, path);
}
std::vector<fs::path> Tree(const fs::path& root) {
    std::vector<fs::path> result;
    if (fs::exists(root))
        for (const auto& item : fs::recursive_directory_iterator(root))
            if (item.is_symlink() || !item.is_directory()) result.push_back(item.path());
    std::sort(result.begin(), result.end());
    return result;
}
void Replace(std::string* value, const std::string& from, const std::string& to) {
    for (std::size_t at = 0; (at = value->find(from, at)) != std::string::npos; at += to.size()) value->replace(at, from.size(), to);
}
bool Has(const std::string& value, const std::string& part) { return value.find(part) != std::string::npos; }
fs::path Temporary() {
    static const fs::path root = [] {
        std::string pattern = (fs::canonical(fs::temp_directory_path()) / "capsule-sync-XXXXXX").string();
        if (!mkdtemp(&pattern[0])) std::abort();
        return fs::path(pattern);
    }();
    return root;
}

Hooks Defaults() {
    Hooks hooks;
    hooks.sha256 = text::Sha256;
    hooks.characters = text::Characters;
    return hooks;
}
Json Optional(const std::optional<std::string>& value) { return value ? Json(*value) : Json(); }

// ---- The Mac's answers for the document format ----
void ReplayVectors(const Json& vectors) {
    const auto hooks = Defaults();
    for (const auto& item : vectors.at("encode")) {
        const auto in = item.at("in").get<std::string>();
        Check(Json(text::EncodeJson(in)) == item.at("out"), "encode " + item.dump());
        Check(text::DecodeJson(item.at("out").get<std::string>()) == std::optional<std::string>(in), "decode " + item.dump());
    }
    for (const auto& item : vectors.at("dates"))
        Check(Json(text::IsDate(item.at("in").get<std::string>())) == item.at("ok"), "date " + item.dump());
    for (const auto& item : vectors.at("counts"))
        Check(Json(text::Characters(item.at("in").get<std::string>())) == item.at("count"), "count " + item.dump());
    for (const auto& item : vectors.at("names")) {
        const auto name = ClassifyCloudName(item.at("in"), item.at("ext").get<std::string>());
        const auto copy = name.kind == CloudName::Kind::ToolCopy ? Json(name.id) : Json();
        Check(copy == item.at("copy_of"), "name " + item.dump());
    }
    for (const auto& item : vectors.at("headers")) {
        Json entries;
        if (const auto header = ParseHeader(item.at("lines").get<std::vector<std::string>>())) {
            entries = Json::array();
            for (const auto& entry : header->entries)
                entries.push_back({{"key", entry.key}, {"lines", entry.lines.size()}, {"scalar", Optional(entry.scalar)}});
        }
        Check(entries == item.at("entries"), "header " + item.dump() + " got " + entries.dump());
    }
    for (const auto& item : vectors.at("documents")) {
        const auto data = item.at("data").get<std::string>(), stem = item.at("stem").get<std::string>();
        const auto label = item.dump(-1, ' ', false, Json::error_handler_t::replace);
        Json cloud, local, stamped, comparable;
        try {
            const auto parsed = ParseCloudDocument(data, "/x/" + stem + ".md", hooks);
            cloud = {{"type", TypeName(parsed.type)}, {"title", parsed.title}, {"content", text::Sha256(parsed.content)},
                     {"asset", parsed.asset}, {"project", parsed.project}, {"revision", parsed.revision},
                     {"lineage", parsed.lineage ? Json(*parsed.lineage) : Json()},
                     {"local", text::Sha256(LocalData(parsed, "/a/b.png"))}};
        } catch (const Failure&) {}
        LocalDocument document;
        if (ParseLocalDocument(data, "/tmp/none/entries/" + stem + ".md", hooks, &document) == LocalStatus::Ok) {
            const std::string hash = "0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a";
            const auto asset = hash + (document.type == Type::Pdf ? ".pdf" : ".png");
            local = {{"title", document.title}, {"type", TypeName(document.type)},
                     {"plain", text::Sha256(CloudData(document, asset, ""))},
                     {"project", text::Sha256(CloudData(document, asset, hash + ".rimesproject"))}};
        }
        try { stamped = text::Sha256(WithLineage(data, {"00112233445566aa", "ffeeddccbbaa9988"})); } catch (const Failure&) {}
        if (const auto kept = Comparable(data)) comparable = text::Sha256(*kept);
        Check(cloud == item.at("cloud"), "cloud document " + label + " got " + cloud.dump());
        Check(local == item.at("local"), "local document " + label + " got " + local.dump());
        Check(stamped == item.at("stamped"), "stamped " + label);
        Check(comparable == item.at("comparable"), "comparable " + label);
    }
}

// ---- Several devices around one cloud folder ----
class World {
public:
    fs::path root;
    PosixFiles posix;
    Files* files = &posix;
    std::vector<std::int64_t> clocks;
    std::string library = "0a0a0a0a-0000-4000-8000-00000000000a";

    World(const std::string& name, std::size_t devices, bool seeded = true)
        : root(Temporary() / name), clocks(devices, 1788200000000) {
        fs::create_directories(root / "cloud");
        Engine::PrepareLibrary(root / "cloud", posix, {}, library);
        for (std::size_t d = 0; d < devices; ++d)
            if (seeded) Put(Local(d) / "content-seed-v1", "seeded\n");
    }
    ~World() { std::error_code error; fs::remove_all(root, error); }
    World(const World&) = delete;
    World& operator=(const World&) = delete;

    fs::path Local(std::size_t d) const { return root / ("d" + std::to_string(d)) / "capsule"; }
    fs::path StateFile(std::size_t d) const { return root / ("d" + std::to_string(d)) / "sync" / "state.json"; }
    fs::path Entry(std::size_t d, const std::string& id) const { return Local(d) / "entries" / (id + ".md"); }
    fs::path Cloud(const std::string& path) const { return root / "cloud" / "v1" / path; }
    fs::path CloudEntry(const std::string& id) const { return Cloud("entries/" + id + ".md"); }
    Result Sync(std::size_t d) {
        Hooks hooks;
        hooks.now_ms = [this, d] { return clocks[d]; };
        return Engine({Local(d), root / "cloud", StateFile(d), library}, *files, hooks).Synchronize();
    }
    std::vector<std::string> Conflicts(const std::string& id) const {
        std::vector<std::string> names;
        for (const auto& path : Tree(Cloud("conflicts/" + id))) names.push_back(path.filename().string());
        return names;
    }
    std::string ConflictText(const std::string& id) const {
        std::string all;
        for (const auto& path : Tree(Cloud("conflicts/" + id))) all += Slurp(path);
        return all;
    }

    // The same text the Swift driver builds, without random parts.
    std::string Snapshot() {
        Learn();
        std::vector<std::string> out;
        std::vector<std::string> tops = {"cloud"};
        for (std::size_t d = 0; d < clocks.size(); ++d) tops.push_back("d" + std::to_string(d) + "/capsule");
        for (const auto& top : tops)
            for (const auto& path : Tree(root / top)) {
                auto name = path.lexically_relative(root / top).generic_string();
                if (Ends(name, ".lock") || Ends(name, "library-v1.json")) continue;
                if (fs::is_symlink(path)) { out.push_back("## " + top + "/" + name + " link\n"); continue; }
                const auto data = Slurp(path);
                const bool readable = Ends(name, ".md") || Ends(name, ".json");
                const auto dot = name.rfind('.');
                if (dot != std::string::npos && dot > 37 && name[dot - 37] == '-' &&
                    text::ParseUuid(name.substr(dot - 36, 36)) && Has(name, "conflicts/"))
                    name.replace(dot - 36, 36, "*");
                out.push_back("## " + top + "/" + name + "\n" + (readable ? Normal(data) : text::Sha256(data)) + "\n");
            }
        std::sort(out.begin(), out.end());
        for (std::size_t d = 0; d < clocks.size(); ++d) {
            const auto state = State(d);
            if (state.is_null()) { out.push_back("## state " + std::to_string(d) + " none\n"); continue; }
            for (const auto& [id, value] : state.at("entries").items()) {
                const auto relation = [&, &entry = value](const char* key, const fs::path& path) -> std::string {
                    if (!entry.contains(key)) return "-";
                    return fs::exists(path) && Json(text::Sha256(Slurp(path))) == entry.at(key) ? "same" : "other";
                };
                const auto flag = [&, &entry = value](const char* key) { return entry.contains(key) ? "true" : "false"; };
                out.push_back("## state " + std::to_string(d) + " " + id + " local=" + relation("localRevision", Entry(d, id)) +
                    " cloud=" + relation("cloudRevision", CloudEntry(id)) + " tomb=" +
                    (value.contains("tombstoneRevision") ? Normal(value.at("tombstoneRevision")) : "-") + " print=" +
                    flag("localAssetFingerprint") + " path=" + flag("localAssetPathHash") + " stamp=" +
                    (value.contains("cloudStamp") ? Stamp(value.at("cloudStamp")) : "-") + "\n");
            }
        }
        std::string all;
        for (const auto& part : out) all += part;
        return all;
    }
    static bool Ends(const std::string& value, const std::string& end) {
        return value.size() >= end.size() && value.compare(value.size() - end.size(), end.size(), end) == 0;
    }

private:
    Json State(std::size_t d) const { return fs::exists(StateFile(d)) ? Json::parse(Slurp(StateFile(d))) : Json(); }
    std::string Stamp(const std::string& stamp) const {
        const auto found = stamps_.find(stamp);
        return found == stamps_.end() ? "?" : std::to_string(found->second);
    }
    template <typename Each> static std::string Lineages(const std::string& value, Each each) {
        const std::string key = "sync_lineage: \"";
        std::string out;
        std::size_t at = 0;
        for (;;) {
            const auto start = value.find(key, at);
            if (start == std::string::npos) return out + value.substr(at);
            const auto from = start + key.size(), end = std::min(value.find('"', from), value.size());
            out += value.substr(at, from - at);
            std::string list;
            for (auto part = from; part < end;) {
                const auto comma = std::min(value.find(',', part), end);
                if (comma > part) list += (list.empty() ? "" : ",") + each(value.substr(part, comma - part));
                part = comma + 1;
            }
            out += list;
            at = end;
        }
    }
    void Learn() {
        for (const auto& path : Tree(Cloud("entries")))
            Lineages(Slurp(path), [&](const std::string& stamp) {
                stamps_.emplace(stamp, stamps_.size() + 1);
                return std::string();
            });
    }
    std::string Normal(std::string value) const {
        Replace(&value, root.string(), "{ROOT}");
        value = Lineages(value, [&](const std::string& stamp) { return Stamp(stamp); });
        for (std::size_t d = 0; d < clocks.size(); ++d) {
            const auto state = State(d);
            if (state.is_null()) continue;
            const auto id = state.at("deviceID").get<std::string>();
            Replace(&value, id, "DEV" + std::to_string(d));
            Replace(&value, text::Lower(id), "dev" + std::to_string(d));
        }
        for (const auto* key : {"\"localRevision\" : \"", "\"localAssetPathHash\" : \"", "\"observedCloudRevision\" : \""}) {
            const auto at = value.find(key);
            if (at != std::string::npos) value.replace(at + std::string(key).size(), 64, "*");
        }
        return value;
    }
    std::map<std::string, std::size_t> stamps_;
};

void Edit(const fs::path& path, const std::optional<std::string>& title, const std::optional<std::string>& body, bool keep) {
    if (!fs::exists(path)) return;
    auto lines = text::Lines(Slurp(path));
    const auto end = std::find(lines.begin() + 1, lines.end(), "---");
    const auto old = text::Join({end + 2, lines.end()}, "\n");
    lines.erase(end, lines.end());
    if (!keep)
        lines.erase(std::remove_if(lines.begin(), lines.end(), [](const std::string& line) {
            return !line.rfind("sync_asset:", 0) || !line.rfind("sync_project:", 0) || !line.rfind("sync_lineage:", 0);
        }), lines.end());
    if (title) for (auto& line : lines) if (!line.rfind("title:", 0)) line = "title: \"" + *title + "\"";
    Put(path, text::Join(lines, "\n") + "\n---\n\n" + body.value_or(old));
}

// Where this library goes on past a bad file and the Mac's stopped the pass
// when the fixtures were written. Files are checked in BadFiles().
const std::map<std::string, std::vector<Json>> kGoesOn = {
    {"entry is a link", {{1, 0, 0, 0, 0}, {0, 0, 0, 0, 0}, {0, 0, 0, 0, 0}}},
    {"corrupt asset", {{1, 0, 0, 0, 0}, {0, 0, 0, 0, 0}, {0, 0, 0, 0, 0}, {0, 0, 0, 0, 0}}},
    {"empty entry", {{1, 0, 0, 0, 0}, {0, 0, 0, 0, 0}, {0, 0, 0, 0, 0}}},
    {"malformed entry", {{1, 0, 0, 0, 0}, {0, 0, 0, 0, 0}, {0, 0, 0, 0, 0}}},
    {"unknown file", {{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 0, 0, 0}}},
    {"malformed tombstone", {{1, 0, 0, 0, 0}, {0, 0, 0, 0, 0}, {0, 0, 0, 0, 0}}},
    {"tombstone for another id", {{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 0, 0, 0}}},
    {"conflicts folder is a file", {{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 0, 0, 0}}},
    {"stray file among conflicts", {{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 0, 0, 0}}},
    {"conflict folder is a link", {{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 0, 0, 0}}},
};
// The Mac stopped only after its work was done: the files are the same.
const std::set<std::string> kSameFiles = {"conflicts folder is a file", "stray file among conflicts", "conflict folder is a link"};
void ReplayScenario(const Json& scenario, std::size_t index, const char* dump) {
    World world("scenario", scenario.at("devices").get<std::size_t>());
    std::size_t syncs = 0;
    for (const auto& step : scenario.at("steps")) {
        const auto op = step.at("op").get<std::string>();
        const auto d = step.value("d", std::size_t{0});
        const auto at = [&](const char* key) { return world.root / step.at(key).get<std::string>(); };
        const auto filled = [&](const char* key) {
            auto value = step.at(key).get<std::string>();
            Replace(&value, "{ROOT}", world.root.string());
            return value;
        };
        std::error_code ignored;
        if (op == "write") Put(at("path"), filled("text"));
        else if (op == "remove") fs::remove_all(at("path"), ignored);
        else if (op == "copy" || op == "move") {
            if (!fs::exists(at("from"))) continue;
            Put(at("to"), Slurp(at("from")));
            if (op == "move") fs::remove(at("from"));
        } else if (op == "link") {
            fs::remove_all(at("path"), ignored);
            fs::create_symlink(step.at("to").get<std::string>(), at("path"));
        } else if (op == "clock") world.clocks[d] = step.at("ms").get<std::int64_t>();
        else if (op == "edit") {
            Edit(at("path"), step.contains("title") ? std::optional<std::string>(step.at("title")) : std::nullopt,
                 step.contains("body") ? std::optional<std::string>(filled("body")) : std::nullopt, step.contains("keep"));
        } else {
            Json result;
            const auto kind = Kind([&] {
                const auto counts = world.Sync(d);
                result = {counts.uploaded, counts.downloaded, counts.deleted, counts.conflicts, counts.deferred};
            });
            if (kind != "ok") result = kind;
            const auto snapshot = world.Snapshot();
            if (dump) Put(fs::path(dump) / (std::to_string(index) + "-" + std::to_string(syncs) + ".txt"), snapshot);
            const auto label = scenario.at("name").get<std::string>() + " sync " + std::to_string(syncs++);
            if (const auto ours = kGoesOn.find(scenario.at("name")); ours != kGoesOn.end()) {
                Check(result == ours->second.at(syncs - 1), label + ": " + result.dump());
                if (kSameFiles.count(ours->first))
                    Check(Json(text::Sha256(snapshot).substr(0, 16)) == step.at("snapshot"), label + ": files differ");
                continue;
            }
            Check(result == step.at("result"), label + ": " + result.dump() + ", Mac " + step.at("result").dump());
            const bool same = Json(text::Sha256(snapshot).substr(0, 16)) == step.at("snapshot");
            Check(same, label + ": files differ");
            if (!same || result != step.at("result")) return;
        }
    }
}

// ---- Cases with their own reasons ----
const std::string kNote = "0a000005-1111-4111-8111-111111111110", kOther = "0a001ef4-1111-4111-8111-111111111111",
                  kPicture = "0a003de3-1111-4111-8111-111111111112";

std::string Document(const std::string& id, const std::string& kind, const std::string& title, const std::string& body,
                     const std::string& extra = {}) {
    return "---\ncapsule: " + kind + "\nversion: 1\nid: \"" + id + "\"\ntitle: \"" + title +
        "\"\nupdated_at: \"2026-09-01T00:00:00.000Z\"\n" + extra + "---\n\n" + body;
}
void Expect(const Result& got, int up, int down, int deleted, int conflicts, int deferred, const std::string& what) {
    const Json have = {got.uploaded, got.downloaded, got.deleted, got.conflicts, got.deferred};
    const Json want = {up, down, deleted, conflicts, deferred};
    Check(have == want, what + ": " + have.dump() + " instead of " + want.dump());
}

// A folder and a library written by the Mac app's own store and engine.
void MacLibrary(const fs::path& fixtures) {
    World world("mac-library", 0);
    const auto files = Json::parse(Slurp(fixtures / "mac-library.json"));
    for (const auto& [path, value] : files.items()) {
        std::string bytes;
        if (value.is_string()) { bytes = value.get<std::string>(); Replace(&bytes, "{ROOT}", world.root.string()); }
        else bytes = text::Base64Decode(value.at("base64").get<std::string>()).value_or("");
        Put(world.root / path, bytes);
        // What this library would write for the same values is the same text.
        if (World::Ends(path, ".json") && value.is_string())
            Check(text::PrettyJson(Json::parse(bytes)) == bytes, "JSON text of " + path);
    }
    world.clocks.assign(3, 1788200100000);
    Put(world.Local(2) / "content-seed-v1", "seeded\n");
    const auto cloud_before = Tree(world.root / "cloud");
    std::map<fs::path, std::string> before;
    for (const auto& path : cloud_before) before[path] = Slurp(path);

    const auto same = world.Sync(0);
    Check(!same.uploaded && !same.downloaded && !same.deleted && !same.deferred && !same.skipped, "the Mac's own state is understood");
    Check(Tree(world.root / "cloud") == cloud_before, "nothing added beside the Mac's files");
    for (const auto& [path, bytes] : before) Check(Slurp(path) == bytes, "untouched " + path.filename().string());

    std::vector<fs::path> entries = Tree(world.Cloud("entries"));
    const auto joined = world.Sync(2);
    Check(joined.downloaded == static_cast<int>(entries.size()) && !joined.uploaded && !joined.deleted && !joined.skipped,
          "a new device takes over the Mac's library");
    for (const auto& path : entries) {
        const auto mac = Slurp(path), mine = Slurp(world.Local(2) / "entries" / path.filename());
        if (Has(mac, "capsule: note")) Check(mac == mine, "note bytes " + path.filename().string());
    }
    Expect(world.Sync(2), 0, 0, 0, joined.conflicts, 0, "then nothing to do");
    std::string note;
    for (const auto& path : entries) if (Has(Slurp(path), "普通笔记")) note = path.stem().string();
    Edit(world.Entry(2, note), std::nullopt, "在 Linux 上改过", false);
    Check(world.Sync(2).uploaded == 1 && world.Sync(0).downloaded == 1, "an edit travels to the Mac library");
    Check(Has(Slurp(world.Entry(0, note)), "在 Linux 上改过") && Has(Slurp(world.Entry(0, note)), "tags:"), "with its other header lines");
}

void Privacy() {
    World world("privacy", 2);
    const auto secret = (world.root / "d0/私人文件夹/照片.png").string();
    Put(secret, "picture");
    Put(world.Entry(0, kPicture), Document(kPicture, "image", "照片", secret));
    Put(world.Entry(0, kNote), Document(kNote, "skill", "本机技能", (world.root / "d0/私人文件夹").string()));
    Put(world.Entry(0, kOther), Document(kOther, "password", "密码", "cipher"));
    Put(world.Local(0) / "passwords" / "x.md", "encrypted");
    Put(world.Local(0) / "master-key", "key");
    Expect(world.Sync(0), 1, 0, 0, 0, 0, "only the picture leaves the device");
    Expect(world.Sync(1), 0, 1, 0, 0, 0, "picture arrives");
    Check(Slurp(world.Local(1) / "assets" / (text::Sha256("picture") + ".png")) == "picture", "picture bytes");
    // The local loser is offline: its path stays on the device that knows it.
    const auto offline = "/media/离线盘/秘密.png";
    Edit(world.Entry(1, kPicture), "离线改名", offline, true);
    const auto loser = Slurp(world.Entry(1, kPicture));
    Edit(world.Entry(0, kPicture), "先到的标题", std::nullopt, false);
    Expect(world.Sync(0), 1, 0, 0, 0, 0, "winner");
    fs::create_directories(world.root / "trap");
    fs::create_directories(world.Local(1) / "conflicts");
    fs::create_directory_symlink(world.root / "trap", world.Local(1) / "conflicts" / kPicture);
    const auto stuck = world.Sync(1);
    Check(stuck.skipped == 1 && !stuck.downloaded && !stuck.conflicts && Slurp(world.Entry(1, kPicture)) == loser,
          "no overwrite when the loser cannot be kept");
    fs::remove(world.Local(1) / "conflicts" / kPicture);
    Check(world.Sync(1).downloaded == 1, "winner downloads");
    const auto kept = Tree(world.Local(1) / "conflicts" / kPicture);
    Check(kept.size() == 1 && Slurp(kept[0]) == loser, "the loser is kept locally, byte for byte");
    struct stat info {};
    Check(!kept.empty() && !stat(kept[0].c_str(), &info) && (info.st_mode & 0777) == 0600, "private file");
    Check(!stat((world.Local(1) / "conflicts" / kPicture).c_str(), &info) && (info.st_mode & 0777) == 0700, "private folder");
    auto surfaces = Tree(world.root / "cloud");
    surfaces.push_back(world.StateFile(0));
    surfaces.push_back(world.StateFile(1));
    for (const auto& path : surfaces) {
        const auto bytes = Slurp(path);
        Check(!Has(bytes, "私人文件夹") && !Has(bytes, "离线盘") && !Has(bytes, "本机技能") && !Has(bytes, "cipher"),
              "no local path or secret in " + path.filename().string());
    }
}

// What the Linux store writes differently from the Mac's.
void LinuxLibrary() {
    World world("linux", 2);
    const auto hash = text::Sha256("saved picture");
    Put(world.Local(0) / "assets" / (hash + ".asset"), "saved picture");
    const auto original = (world.root / "d0/gone/原图.PNG").string();
    Put(world.Entry(0, kPicture), Document(kPicture, "image", "附件", original, "capsule_linux_asset: \"" + hash + "\"\n"));
    Expect(world.Sync(0), 1, 0, 0, 0, 0, "a saved attachment is the source, not the vanished original");
    const auto cloud = Slurp(world.CloudEntry(kPicture));
    Check(!Has(cloud, "capsule_linux_asset") && Has(cloud, "sync_original_name: \"原图.PNG\"") &&
              Has(cloud, "![[../assets/" + hash + ".png]]"), "the Mac sees an ordinary picture");
    Expect(world.Sync(1), 0, 1, 0, 0, 0, "and it downloads");
    Expect(world.Sync(0), 0, 0, 0, 0, 0, "without a second upload");
    fs::remove(world.Local(0) / "assets" / (hash + ".asset"));
    Expect(world.Sync(0), 0, 1, 0, 0, 0, "a lost attachment comes back from the cloud");
    Check(Has(Slurp(world.Entry(0, kPicture)), "/assets/" + hash + ".png"), "as a managed file");
    Put(world.Entry(0, kOther), Document(kOther, "image", "不支持", "/tmp/a.svg"));
    const auto skipped = world.Sync(0);
    Check(skipped.skipped == 1 && !skipped.uploaded, "a picture type the Mac refuses stays here");

    // The untouched preset of a new device never becomes a conflict.
    World preset("preset", 3, false);
    const auto linux_seed = Document(kDefaultEntryId, "note", kDefaultEntryTitle, kDefaultEntryContent, "capsule_note_format: \"other\"\n");
    preset.Sync(0);
    Check(fs::exists(preset.Entry(0, kDefaultEntryId)) && Slurp(preset.Local(0) / "content-seed-v1") == "seeded\n", "preset is written once");
    Edit(preset.Entry(0, kDefaultEntryId), "我的词条", "自己的内容", false);
    Expect(preset.Sync(0), 1, 0, 0, 0, 0, "changed preset uploads");
    Put(preset.Local(1) / "content-seed-v1", "seeded\n");
    Put(preset.Entry(1, kDefaultEntryId), linux_seed);
    Expect(preset.Sync(1), 0, 1, 0, 0, 0, "Linux preset gives way");
    Put(preset.Local(2) / "content-seed-v1", "seeded\n");
    Put(preset.Entry(2, kDefaultEntryId), Document(kDefaultEntryId, "note", kDefaultEntryTitle, kDefaultEntryContent, "tags: [mine]\n"));
    Expect(preset.Sync(2), 0, 1, 0, 1, 0, "a preset with a tag is somebody's");
    Check(Has(preset.ConflictText(kDefaultEntryId), "tags: [mine]"), "and is kept");
    fs::remove(preset.Entry(0, kDefaultEntryId));
    preset.Sync(0);
    fs::remove_all(preset.Local(1));
    preset.Sync(1);
    Check(!fs::exists(preset.Entry(1, kDefaultEntryId)), "a deleted preset is not planted again");
}

void NeverADeletion() {
    World world("held", 2);
    Put(world.Entry(0, kNote), Document(kNote, "note", "标题", "第一版"));
    world.Sync(0);
    world.Sync(1);
    // Damaged by an editor: the Mac's store would drop it from the listing.
    const std::string damaged = "---\ntitle: \"标题\"\n没有结尾";
    Put(world.Entry(0, kNote), damaged);
    auto result = world.Sync(0);
    Check(result.skipped == 1 && !result.deleted && fs::exists(world.CloudEntry(kNote)), "a damaged note is not a deletion");
    Check(CompletionMessage(result) == "已同步，1 条格式待整理，未同步（entries/" + kNote + ".md）", "and is mentioned");
    Edit(world.Entry(1, kNote), std::nullopt, "第二版", false);
    world.Sync(1);
    world.Sync(0);
    Check(Slurp(world.Entry(0, kNote)) == damaged, "nor overwritten");
    Put(world.Entry(0, kNote), Document(kNote, "note", "标题", "修好了"));
    Expect(world.Sync(0), 0, 1, 0, 1, 0, "after the repair both versions count");
    Check(Has(world.ConflictText(kNote), "修好了") && Has(Slurp(world.Entry(0, kNote)), "第二版"), "both kept");
    Put(world.Entry(0, kNote), Document(kNote, "resource", "标题", "/tmp"));
    Check(!world.Sync(0).deleted && fs::exists(world.CloudEntry(kNote)), "turned into a local kind: no deletion either");
}

// One bad file on either side never stops the others, and is never a deletion.
void BadFiles() {
    const auto third = std::string("0a005ce1-1111-4111-8111-111111111113");
    const auto name = [](const std::string& id) { return "entries/" + id + ".md"; };
    // Local entries.
    for (const std::string kind : {"empty", "linked", "large", "link", "folder", "closed"}) {
        if (kind == "closed" && geteuid() == 0) continue;
        World world("bad-local-" + kind, 2);
        for (const auto& id : {kNote, kOther}) Put(world.Entry(0, id), Document(id, "note", "标题", "第一版"));
        world.Sync(0);
        world.Sync(1);
        const auto path = world.Entry(0, kNote);
        if (kind == "linked") fs::create_hard_link(path, world.root / "second");
        else if (kind == "closed") chmod(path.c_str(), 0000);
        else {
            fs::remove(path);
            if (kind == "empty") Put(path, "");
            else if (kind == "large") { Put(path, "x"); fs::resize_file(path, 8 * 1024 * 1024 + 1); }
            else if (kind == "link") fs::create_symlink(world.root / "nowhere", path);
            else fs::create_directory(path);
        }
        Put(world.Entry(0, third), Document(third, "note", "新的", "也要上传"));
        fs::remove(world.Entry(0, kOther));
        auto result = world.Sync(0);
        Expect(result, 1, 0, 1, 0, 0, kind + " local entry: the others go on");
        Check(result.skipped == 1 && result.skipped_files == std::vector<std::string>{name(kNote)} && !result.damaged, kind + ": named");
        Check(fs::exists(world.CloudEntry(kNote)) && !fs::exists(world.Cloud("tombstones/" + kNote + ".json")), kind + ": no deletion");
        world.Sync(1);
        Check(fs::exists(world.Entry(1, kNote)), kind + ": nor on the other device");
        Edit(world.Entry(1, kNote), std::nullopt, "第二版", false);
        world.Sync(1);
        result = world.Sync(0);
        Check(result.skipped == 1 && !result.downloaded, kind + ": not overwritten");
    }
    // Cloud entries, tombstones and names nobody knows.
    const std::map<std::string, std::string> bad = {
        {"empty entry", name(kNote)}, {"broken entry", name(kNote)}, {"linked entry", name(kNote)}, {"entry link", name(kNote)},
        {"closed entry", name(kNote)}, {"broken tombstone", "tombstones/" + kNote + ".json"}, {"unknown name", "entries/notes.md"},
        {"unknown tombstone", "tombstones/x.txt"}, {"empty copy", "entries/" + kNote + " (conflicted copy).md"}};
    for (const auto& [kind, file] : bad) {
        if (kind == "closed entry" && geteuid() == 0) continue;
        World world("bad-cloud", 2);
        for (const auto& id : {kNote, kOther}) Put(world.Entry(0, id), Document(id, "note", "标题", "第一版"));
        world.Sync(0);
        world.Sync(1);
        const auto good = Slurp(world.CloudEntry(kNote));
        const auto path = world.Cloud(file);
        if (kind == "linked entry") fs::create_hard_link(path, world.root / "second");
        else if (kind == "closed entry") chmod(path.c_str(), 0000);
        else if (kind == "entry link") { fs::remove(path); fs::create_symlink(world.root / "nowhere", path); }
        else Put(path, kind.rfind("empty", 0) == 0 ? "" : "{}");
        Put(world.Entry(0, third), Document(third, "note", "新的", "也要上传"));
        fs::remove(world.Entry(0, kOther));
        const bool held = file == name(kNote) || kind == "broken tombstone";
        if (held) Edit(world.Entry(0, kNote), std::nullopt, "第二版", false);
        for (int turn = 0; turn < 2; ++turn) {
            const auto result = world.Sync(0);
            Expect(result, turn ? 0 : 1, 0, 0, 0, 0, kind + ": the others go on");
            Check(result.damaged == 1 && result.damaged_files == std::vector<std::string>{"v1/" + file} && result.deletions_wait &&
                      CompletionMessage(result) == "已同步，云端 1 个文件无法读取（v1/" + file + "），删除暂缓", kind + ": " + CompletionMessage(result));
        }
        Check(fs::exists(world.CloudEntry(kOther)) && !fs::exists(world.Cloud("tombstones/" + kOther + ".json")), kind + ": the deletion waits");
        Check(!fs::exists(world.Entry(0, kOther)), kind + ": and does not come back");
        // The other device must not take the bad file for a deletion either.
        const auto other = world.Sync(1);
        Check(!other.deleted && other.downloaded == 1 && fs::exists(world.Entry(1, kNote)) && fs::exists(world.Entry(1, kOther)), kind + ": other device");
        fs::remove(path);
        fs::remove(world.root / "second");
        if (file == name(kNote)) Put(world.CloudEntry(kNote), good);
        Expect(world.Sync(0), held ? 1 : 0, 0, 1, 0, 0, kind + ": repaired");
        Expect(world.Sync(1), 0, held ? 1 : 0, 1, 0, 0, kind + ": then the deletion spreads");
    }
    // An entry that is missing from an incomplete listing was not deleted; a
    // deletion somebody already made is still followed.
    {
        World world("incomplete", 2);
        for (const auto& id : {kNote, kOther}) Put(world.Entry(0, id), Document(id, "note", "标题", "正文"));
        world.Sync(0);
        world.Sync(1);
        fs::remove(world.Entry(0, kOther));
        world.Sync(0);
        fs::rename(world.CloudEntry(kNote), world.Cloud("entries/renamed.md"));
        fs::remove(world.Entry(1, kNote));
        const auto result = world.Sync(1);
        Expect(result, 0, 0, 1, 0, 0, "only the known deletion");
        Check(result.deletions_wait && !fs::exists(world.Entry(1, kOther)) && !fs::exists(world.Cloud("tombstones/" + kNote + ".json")), "missing is not deleted");
        fs::remove(world.Cloud("tombstones/" + kOther + ".json"));
        world.Sync(1);
        Check(!fs::exists(world.Cloud("tombstones/" + kOther + ".json")), "a lost tombstone waits as well");
        fs::rename(world.Cloud("entries/renamed.md"), world.CloudEntry(kNote));
        world.Sync(1);
        Check(fs::exists(world.Cloud("tombstones/" + kOther + ".json")) && fs::exists(world.Cloud("tombstones/" + kNote + ".json")), "until the listing is complete");
    }
    // Strays among the conflicts are neither counted nor a failure.
    {
        World world("strays", 2);
        Put(world.Entry(0, kNote), Document(kNote, "note", "标题", "正文"));
        world.Sync(0);
        world.Sync(1);
        Edit(world.Entry(0, kNote), std::nullopt, "零", false);
        Edit(world.Entry(1, kNote), std::nullopt, "一", false);
        world.Sync(0);
        const auto folder = world.Cloud("conflicts/" + kNote);
        Expect(world.Sync(1), 0, 1, 0, 1, 0, "one kept version");
        Put(world.Cloud("conflicts/x"), "x");
        Put(folder / "x.txt", "x");
        fs::create_directory(folder / "x.md");
        fs::create_directory_symlink(world.root, world.Cloud("conflicts/link"));
        Edit(world.Entry(1, kNote), std::nullopt, "二", false);
        const auto result = world.Sync(1);
        Expect(result, 1, 0, 0, 1, 0, "strays among the conflicts");
        Check(!result.damaged && fs::exists(folder / "x.txt"), "are left alone");
    }
    // A name of another system, on both sides.
    {
        World world("names", 2);
        for (const auto& id : {kNote, kOther}) Put(world.Entry(0, id), Document(id, "note", "标题", "正文"));
        world.Sync(0);
        const auto strange = [](const std::string& start) { return start + "\xb1\xca.md"; };
        std::error_code refused; // by the file system of a Mac
        for (const auto& path : {world.Local(0) / "entries" / strange(third), world.Cloud("entries") / strange(third),
                                 world.Cloud("tombstones") / strange(""), world.Cloud("conflicts") / strange("")})
            std::ofstream(path) << "x";
        if (fs::exists(world.Cloud("entries") / strange(third), refused)) {
            const auto result = world.Sync(1);
            Expect(result, 0, 2, 0, 0, 0, "a name that is not UTF-8");
            Check(result.damaged == 2 && result.damaged_files.front() == "v1/entries/" + third + "\uFFFD\uFFFD.md" &&
                      text::ValidUtf8(CompletionMessage(result)), "is named: " + CompletionMessage(result));
            fs::remove(world.Entry(0, kOther));
            Check(world.Sync(0).deletions_wait && fs::exists(world.CloudEntry(kOther)), "and may be the missing one");
            fs::remove(world.Cloud("entries") / strange(third));
            fs::remove(world.Cloud("tombstones") / strange(""));
            Expect(world.Sync(0), 0, 0, 1, 0, 0, "without it the deletion goes on");
        }
    }
    // Media.
    {
        World world("bad-media", 2);
        Put(world.root / "p/a.png", "picture");
        Put(world.Entry(0, kPicture), Document(kPicture, "image", "图", (world.root / "p/a.png").string()));
        Put(world.Entry(0, kNote), Document(kNote, "note", "标题", "正文"));
        if (geteuid() != 0) {
            chmod((world.root / "p").c_str(), 0000);
            Expect(world.Sync(0), 1, 0, 0, 0, 1, "a folder without permission");
            chmod((world.root / "p").c_str(), 0700);
            chmod((world.root / "p/a.png").c_str(), 0000);
            const auto closed = world.Sync(0);
            Expect(closed, 0, 0, 0, 0, 0, "a picture without permission");
            Check(closed.skipped == 1 && closed.skipped_files == std::vector<std::string>{"a.png"}, "is named");
            chmod((world.root / "p/a.png").c_str(), 0600);
        } else world.Sync(0);
        world.Sync(0);
        const auto asset = "assets/" + text::Sha256("picture") + ".png";
        Check(fs::exists(world.Cloud(asset)), "uploaded once it can be read");
        Put(world.Cloud(asset), "half");
        const auto half = world.Sync(1);
        Expect(half, 0, 1, 0, 0, 0, "a wrong checksum keeps back its own entry");
        Check(half.damaged == 1 && half.damaged_files == std::vector<std::string>{"v1/" + asset} && !fs::exists(world.Entry(1, kPicture)), "and is named");
        Put(world.Cloud(asset), "picture");
        Expect(world.Sync(1), 0, 1, 0, 0, 0, "then it arrives");
    }
}

void CloudPrograms() {
    World world("programs", 2);
    Put(world.Entry(0, kNote), Document(kNote, "note", "标题", "正文"));
    Put(world.root / "a.png", "picture");
    Put(world.Entry(0, kPicture), Document(kPicture, "image", "图", (world.root / "a.png").string()));
    world.Sync(0);
    const auto asset = world.Cloud("assets/" + text::Sha256("picture") + ".png");
    const auto stand_in = [](fs::path path, const char* suffix) { path += suffix; return path; };
    // Nextcloud virtual files, rclone partials.
    const auto entry = Slurp(world.CloudEntry(kNote));
    fs::remove(world.CloudEntry(kNote));
    Put(stand_in(world.CloudEntry(kNote), ".nextcloud"), " ");
    fs::rename(asset, stand_in(asset, ".nextcloud"));
    Expect(world.Sync(1), 0, 0, 0, 0, 2, "stand-ins wait");
    Expect(world.Sync(0), 0, 0, 0, 0, 1, "and are not uploaded again");
    Check(!fs::exists(world.CloudEntry(kNote)) && !fs::exists(asset), "no second file beside a stand-in");
    fs::remove(world.Entry(0, kNote));
    Expect(world.Sync(0), 0, 0, 0, 0, 1, "a deletion waits for the entry too");
    Put(world.Entry(0, kNote), Document(kNote, "note", "标题", "正文"));
    fs::remove(stand_in(world.CloudEntry(kNote), ".nextcloud"));
    fs::rename(stand_in(asset, ".nextcloud"), asset);
    Put(world.CloudEntry(kNote), entry);
    Put(stand_in(world.CloudEntry(kNote), ".x7k2.partial"), "---\n");
    Expect(world.Sync(1), 0, 2, 0, 0, 0, "a leftover partial does not block a complete file");
    fs::remove(world.Entry(1, kNote));
    fs::rename(world.CloudEntry(kNote), world.root / "aside");
    Put(stand_in(world.Cloud("tombstones/" + kNote + ".json"), ".nextcloud"), " ");
    Expect(world.Sync(0), 0, 0, 0, 0, 1, "nothing is uploaded over a deletion that is arriving");
    fs::remove(stand_in(world.Cloud("tombstones/" + kNote + ".json"), ".nextcloud"));
    fs::rename(world.root / "aside", world.CloudEntry(kNote));

    // Renamed copies keep both sides.
    for (const auto* name : {" (conflicted copy 2026-12-04 101010)", ".sync-conflict-20261204-101010-ABCDEFG", "-laptop-safeBackup-0001"})
        Put(world.Cloud("entries/" + kPicture + name + ".md"), std::string("copy") + name);
    const auto kept = world.Sync(0);
    Check(kept.conflicts == 3 && world.Conflicts(kPicture).size() == 3 && Tree(world.Cloud("entries")).size() == 3, "copies move to conflicts");
    for (const auto& name : world.Conflicts(kPicture)) Check(Has(name, "-sync-tool-"), "copy name " + name);

    class Slow : public PosixFiles {
    public:
        std::string waiting;
        bool IsPlaceholder(const fs::path& path) override { return !waiting.empty() && Has(path.string(), waiting); }
        std::string Read(const fs::path& path, std::uint64_t maximum, Place place) override {
            Check(place != Place::Cloud || !IsPlaceholder(path), "placeholders are never read");
            return PosixFiles::Read(path, maximum, place);
        }
    } slow;
    World online("online", 2);
    online.files = &slow;
    Put(online.root / "a.png", "picture");
    Put(online.Entry(0, kPicture), Document(kPicture, "image", "图", (online.root / "a.png").string()));
    online.Sync(0);
    slow.waiting = "/v1/assets/";
    Expect(online.Sync(1), 0, 0, 0, 0, 1, "online-only media");
    Edit(online.Entry(0, kPicture), "改名", std::nullopt, false);
    Expect(online.Sync(0), 1, 0, 0, 0, 0, "a title can change while the media is online only");
    slow.waiting = "/v1/entries/";
    Expect(online.Sync(1), 0, 0, 0, 0, 1, "online-only entry");
    slow.waiting.clear();
    // The program takes the file away again just now: wait, it is not damaged.
    struct Away : PosixFiles {
        std::string Read(const fs::path& path, std::uint64_t maximum, Place place) override {
            if (Has(path.string(), "/v1/entries/")) throw Failure(Error::Unavailable, path.string());
            return PosixFiles::Read(path, maximum, place);
        }
    } away;
    online.files = &away;
    Check(Kind([&] { online.Sync(1); }) == "Unavailable", "not downloaded yet");
    online.files = &slow;
    Expect(online.Sync(1), 0, 1, 0, 0, 0, "then it arrives");
}

void Mounts() {
    World world("mounts", 1);
    Put(world.Entry(0, kNote), Document(kNote, "note", "标题", "正文"));
    world.Sync(0);
    fs::rename(world.root / "cloud", world.root / "drive");
    Check(Kind([&] { world.Sync(0); }) == "Unavailable", "folder away");
    fs::create_directory(world.root / "cloud");
    Check(Kind([&] { world.Sync(0); }) == "Unavailable" && fs::is_empty(world.root / "cloud"), "an empty mount point is not filled");
    Edit(world.Entry(0, kNote), std::nullopt, "离线时写的", false);
    Check(Kind([&] { world.Sync(0); }) == "Unavailable", "still away");
    fs::remove(world.root / "cloud");
    fs::rename(world.root / "drive", world.root / "cloud");
    Expect(world.Sync(0), 1, 0, 0, 0, 0, "mounted again");
    // A damaged record of the last pass does not open the empty folder either.
    const auto state = Slurp(world.StateFile(0));
    auto older = Json::parse(state);
    older["version"] = 1;
    fs::rename(world.root / "cloud", world.root / "drive");
    fs::create_directory(world.root / "cloud");
    for (const auto& damaged : {std::string("{"), std::string(), state.substr(0, state.size() / 2), older.dump()}) {
        Put(world.StateFile(0), damaged);
        Check(Kind([&] { world.Sync(0); }) == "Unavailable" && fs::is_empty(world.root / "cloud"), "damaged state, empty mount point");
    }
    // Nor does a missing one.
    fs::remove(world.StateFile(0));
    Check(Kind([&] { world.Sync(0); }) == "Unavailable" && fs::is_empty(world.root / "cloud"), "no state, empty mount point");
    fs::remove(world.root / "cloud");
    fs::rename(world.root / "drive", world.root / "cloud");
    Expect(world.Sync(0), 0, 0, 0, 0, 0, "no state, mounted again");
    Put(world.StateFile(0), "");
    Expect(world.Sync(0), 0, 0, 0, 0, 0, "damaged state, mounted again");
    // Choosing an emptied folder again is how a person rebuilds it.
    fs::remove_all(world.root / "cloud");
    fs::create_directory(world.root / "cloud");
    Engine::PrepareLibrary(world.root / "cloud", world.posix, {}, world.library);
    Expect(world.Sync(0), 1, 0, 0, 0, 0, "rebuilt from this device");
}

void Unsafe() {
    World world("unsafe", 2);
    Put(world.Entry(0, kNote), Document(kNote, "note", "标题", "正文"));
    world.Sync(0);
    fs::create_hard_link(world.CloudEntry(kNote), world.root / "second");
    Check(world.Sync(1).damaged == 1 && !fs::exists(world.Entry(1, kNote)), "hard-linked entry");
    fs::remove(world.root / "second");
    fs::rename(world.Cloud("assets"), world.root / "assets");
    fs::create_directory_symlink(world.root / "assets", world.Cloud("assets"));
    Check(Kind([&] { world.Sync(1); }) == "UnsafeItem", "linked folder");
    fs::remove(world.Cloud("assets"));
    if (geteuid() != 0) {
        chmod(world.Cloud("entries").c_str(), 0000);
        struct Fixed : PosixFiles {
            void EnsureDirectory(const fs::path& path, Place) override { fs::create_directories(path); }
        } fixed;
        world.files = &fixed;
        Check(Kind([&] { world.Sync(0); }) == "UnsafeItem" && fs::exists(world.Entry(0, kNote)), "an unreadable listing is not an empty one");
        world.files = &world.posix;
    }
    Expect(world.Sync(1), 0, 1, 0, 0, 0, "repaired");
    // Names that would leave the folder on some system.
    const std::string hash(64, 'a');
    for (const auto& name : {hash + ".\\..\\x.png", hash + ".png:x.png", "../" + hash + ".png", hash + "/x.png", hash + ".a\nb.png"})
        Check(!ValidAssetName(name, Type::Image), "asset name " + name);
    Check(!ValidProjectName(hash + ".\\..\\a.rimesproject") && ValidProjectName(hash + ".rimesproject"), "project names");
}

void Roots() {
    PosixFiles files;
    const auto root = Temporary() / "roots";
    const auto make = [&](const char* name) { fs::create_directories(root / name); return root / name; };
    RootRules rules;
    rules.home = make("home");
    rules.local_root = root / "home/.local/share/rimes/capsule"; // not there yet
    make("home/.local/share");
    rules.forbidden = {make("home/桌面")};
    const auto good = make("home/Nextcloud/Capsule");
    const auto kind = [&](const fs::path& path) { return Kind([&] { ValidateRoot(path, rules, files); }); };
    Check(ValidateRoot(good, rules, files) == good && ValidateRoot(good / "", rules, files) == good, "a folder of its own");
    make("home/Documents");
    fs::create_directory_symlink(good, root / "home/link");
    fs::create_directory_symlink(root / "home/Nextcloud", root / "home/Cloud");
    Check(kind(root / "home/link") == "InvalidRoot", "link");
    Check(ValidateRoot(root / "home/Cloud/Capsule", rules, files) == good, "real path behind a linked parent");
    for (const auto& path : {fs::path("/"), fs::path("relative"), rules.home, root / "home/Documents", root / "home/桌面",
                             root / "home/.local/share", root / "home/.local", root / "missing"})
        Check(kind(path) == "InvalidRoot", "refused " + path.string());
    fs::create_directories(rules.local_root / "entries");
    Check(kind(rules.local_root / "entries") == "InvalidRoot" && kind(rules.local_root) == "InvalidRoot", "inside the library");
    struct Knows : PosixFiles {
        bool IsCloudFolder(const fs::path&) override { return false; }
    } knows;
    Check(Kind([&] { ValidateRoot(good, rules, knows); }) == "NotCloudManaged", "asks about an ordinary folder");
    rules.allow_ordinary_folder = true;
    Check(ValidateRoot(good, rules, knows) == good, "and accepts the answer");

    make("home/Nextcloud/Capsule/.stfolder");
    const auto id = Engine::PrepareLibrary(good, files);
    Check(text::ParseUuid(id) == std::optional<std::string>(id) && Engine::PrepareLibrary(good, files) == id, "library ID");
    Check(Kind([&] { Engine::PrepareLibrary(good, files, {}, "0a0a0a0a-0000-4000-8000-00000000000b"); }) == "InvalidRoot", "another library");
    Put(root / "home/Full/letter.txt", "x");
    Check(Kind([&] { Engine::PrepareLibrary(root / "home/Full", files); }) == "InvalidRoot", "somebody's folder");
    Check(StatePath("/x", text::Upper(id)) == fs::path("/x/state-" + id + ".json"), "state path");
}

// The power goes at every single write: nothing may be lost, and the devices
// agree again afterwards.
void Crashes() {
    class Failing : public PosixFiles {
    public:
        int left = -1;
        void Write(const fs::path& path, std::string_view bytes, bool create_only) override {
            Tick();
            PosixFiles::Write(path, bytes, create_only);
        }
        void Remove(const fs::path& file) override { Tick(); PosixFiles::Remove(file); }
    private:
        void Tick() { if (left == 0) throw Failure(Error::FileOperation, "power"); if (left > 0) --left; }
    };
    const std::string picture = "picture bytes";
    int stops = 0;
    for (int stop = 0; stop < 60; ++stop) {
        Failing failing;
        World world("crash", 2);
        world.files = &failing;
        Put(world.root / "a.png", picture);
        Put(world.Entry(0, kNote), Document(kNote, "note", "共同", "base"));
        Put(world.Entry(0, kOther), Document(kOther, "note", "要删的", "delete me"));
        world.Sync(0);
        world.Sync(1);
        Edit(world.Entry(0, kNote), std::nullopt, "from zero", false);
        Edit(world.Entry(1, kNote), std::nullopt, "from one", false);
        fs::remove(world.Entry(0, kOther));
        Edit(world.Entry(1, kOther), std::nullopt, "edited while deleted", false);
        Put(world.Entry(1, kPicture), Document(kPicture, "image", "图", (world.root / "a.png").string()));
        failing.left = stop;
        bool stopped = false;
        for (const std::size_t d : {0U, 1U, 0U}) {
            try { world.Sync(d); } catch (const Failure&) { stopped = true; break; }
        }
        failing.left = -1;
        stops += stopped;
        for (const std::size_t d : {1U, 0U, 1U, 0U}) world.Sync(d);
        std::string everything = world.ConflictText(kNote) + world.ConflictText(kOther);
        for (const std::size_t d : {0U, 1U}) for (const auto& path : Tree(world.Local(d) / "entries")) everything += Slurp(path);
        const auto label = "stopped at write " + std::to_string(stop) + ": ";
        Check(Has(everything, "from zero") && Has(everything, "from one") && Has(everything, "edited while deleted"), label + "text lost");
        const auto comparable = [&](std::size_t d) { return Comparable(Slurp(world.Entry(d, kNote))); };
        Check(comparable(0) == comparable(1), label + "devices disagree");
        // Deleted or restored by the edit, depending on who came first.
        Check(fs::exists(world.Entry(0, kOther)) == fs::exists(world.Entry(1, kOther)), label + "deletion half done");
        Check(fs::exists(world.Entry(0, kPicture)) && fs::exists(world.Entry(1, kPicture)), label + "picture missing");
        const auto quiet = world.Sync(0);
        Check(!quiet.uploaded && !quiet.downloaded && !quiet.deleted && !quiet.deferred, label + "not settled");
        if (!stopped) break;
    }
    Check(stops > 10, "crash points reached: " + std::to_string(stops));
}

void Basics() {
    Check(text::Sha256("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "SHA-256 empty");
    Check(text::Sha256("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 abc");
    Check(text::Sha256(std::string(1000000, 'a')) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", "SHA-256 million");
    for (const auto milliseconds : {0LL, 951782400000LL, 1788200000987LL, 4102444800000LL, -1LL}) {
        static const std::map<long long, std::string> want = {{0, "1970-01-01T00:00:00Z"}, {951782400000, "2000-02-29T00:00:00Z"},
            {1788200000987, "2026-08-31T18:13:20Z"}, {4102444800000, "2100-01-01T00:00:00Z"}, {-1, "1969-12-31T23:59:59Z"}};
        Check(text::IsoSeconds(milliseconds) == want.at(milliseconds), "date " + std::to_string(milliseconds));
    }
    std::set<std::string> ids;
    for (int i = 0; i < 100; ++i) {
        const auto id = text::RandomUuid();
        Check(text::ParseUuid(id) == std::optional<std::string>(id) && id[14] == '4' && Has("89ab", id.substr(19, 1)), "random id");
        ids.insert(id);
    }
    Check(ids.size() == 100, "ids differ");
    for (const auto* bad : {"\xff", "\xc0\xaf", "\xed\xa0\x80", "\xf5\x80\x80\x80", "\xe4\xb8"}) {
        Check(!text::ValidUtf8(bad), "invalid UTF-8");
        LocalDocument document;
        Check(ParseLocalDocument(Document(kNote, "note", "a", bad), kNote + ".md", Defaults(), &document) == LocalStatus::Unreadable, "invalid UTF-8 document");
        Check(Kind([&] { ParseCloudDocument(Document(kNote, "note", "a", bad), kNote + ".md", Defaults()); }) == "MalformedDocument", "invalid UTF-8 cloud document");
        text::Characters(bad);
    }
    for (const auto* bad : {"", "{", "[]", "{\"version\":1}", "[[[[[[", "{\"version\":1,\"document\":null,\"files\":{}}"})
        Check(Kind([&] { ValidateProject(bad, "x"); }) == "UnsafeItem", "capture project");
    const auto big = [](std::size_t count, const char* unit) { std::string value; for (std::size_t i = 0; i < count; ++i) value += unit; return value; };
    LocalDocument document;
    const auto status = [&](const std::string& body) { return ParseLocalDocument(Document(kNote, "note", "a", body), kNote + ".md", Defaults(), &document); };
    Check(status(big(262144, "字")) == LocalStatus::Ok && status(big(262145, "字")) == LocalStatus::Unreadable, "body limit");
    Check(status(big(262144, "e\xCC\x81")) == LocalStatus::Ok, "body limit counts characters");
    Check(status(std::string(8 * 1024 * 1024, 'a')) == LocalStatus::Unreadable, "document limit");
    Check(CompletionMessage({}) == "已同步" && CompletionMessage({0, 0, 0, 2, 1, 0}) == "已同步，保留 2 个冲突，1 个媒体等待本机文件", "messages");
    Check(std::string(Failure(Error::Conflict, "a.md").what()) == "云端同步期间内容又发生变化：a.md", "error text");
}

void DeviceCases(const fs::path& fixtures) {
    Basics();
    MacLibrary(fixtures);
    Privacy();
    LinuxLibrary();
    NeverADeletion();
    BadFiles();
    CloudPrograms();
    Mounts();
    Unsafe();
    Roots();
    Crashes();
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::cerr << "fixtures folder missing\n"; return 2; }
    const fs::path fixtures = argv[1];
    try {
        ReplayVectors(Json::parse(Slurp(fixtures / "documents.json")));
        std::size_t index = 0;
        for (const auto& scenario : Json::parse(Slurp(fixtures / "scenarios.json")))
            ReplayScenario(scenario, index++, argc > 2 ? argv[2] : nullptr);
        DeviceCases(fixtures);
    } catch (const std::exception& error) {
        Check(false, std::string("unexpected: ") + error.what());
    }
    std::error_code ignored;
    fs::remove_all(Temporary(), ignored);
    std::cout << checks - failures << " of " << checks << " checks passed\n";
    return failures ? 1 : 0;
}
