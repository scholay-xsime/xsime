#include "cloud_status.hpp"
#include "private_files.hpp"
#include <fstream>
#include <functional>
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>
using namespace rimes::capsule::cloud;
namespace fs = std::filesystem;

namespace {
int failures = 0;
void Expect(bool value, const std::string& what) {
    if (value) return;
    std::cerr << "FAIL: " << what << '\n';
    ++failures;
}
bool Throws(const std::function<void()>& action) {
    try { action(); } catch (const std::exception&) { return true; }
    return false;
}
void SavedChoice(const fs::path& root) {
    ChoiceStore store(root / "capsule");
    Expect(store.Directory() == root / "capsule-sync", "beside the library, not inside it");
    Expect(!store.Exists() && !store.Load() && !fs::exists(store.Directory()), "off without a file, and none is made");
    store.Remove();
    Expect(!fs::exists(store.Directory()), "turning off twice");
    const Choice choice{"0F3B7A52-3E40-4C11-9B5C-1D2E3F405162", "/media/云盘/Capsule"};
    store.Save(choice);
    const auto loaded = store.Load();
    Expect(loaded && loaded->library_id == choice.library_id && loaded->folder == choice.folder, "saved and read");
    struct stat info{};
    const auto file = store.Directory() / "config-v1.json";
    Expect(!stat(file.c_str(), &info) && (info.st_mode & 0777) == 0600, "private file");
    Expect(!stat(store.Directory().c_str(), &info) && (info.st_mode & 0777) == 0700, "private folder");
    const std::string good = R"({"version":1,"enabled":true,"libraryID":"0F3B7A52-3E40-4C11-9B5C-1D2E3F405162","folderPath":"/a"})";
    for (const std::string damaged : {"", "{", "[]", "{}", R"({"version":2,"enabled":true})",
             R"({"version":1,"enabled":true,"libraryID":"../../etc","folderPath":"/a"})",
             R"({"version":1,"enabled":true,"libraryID":"0F3B7A52-3E40-4C11-9B5C-1D2E3F405162","folderPath":"a"})",
             R"({"version":1,"enabled":true,"libraryID":"0F3B7A52-3E40-4C11-9B5C-1D2E3F405162","folderPath":7})"}) {
        std::ofstream(file, std::ios::trunc) << damaged;
        Expect(store.Exists() && Throws([&] { store.Load(); }), "damaged choice accepted: " + damaged);
    }
    std::ofstream(file, std::ios::trunc) << good;
    Expect(store.Load().has_value(), "good choice");
    store.Remove();
    Expect(!store.Exists(), "removed");
    std::ofstream(root / "elsewhere") << good;
    chmod((root / "elsewhere").c_str(), 0600);
    fs::create_symlink(root / "elsewhere", file);
    Expect(store.Exists() && Throws([&] { store.Load(); }), "a link is not followed");
    fs::remove(file);
    if (geteuid()) {
        chmod(store.Directory().c_str(), 0500);
        Expect(Throws([&] { store.Save(choice); }), "an unwritable folder is an error, not a silent loss");
        chmod(store.Directory().c_str(), 0700);
    }
}
void Words() {
    SyncStatus status;
    Expect(BadgeText(status) == "未设置" && !status.CanSync() && !status.Busy(), "off");
    status.configured = true;
    status.phase = Phase::Synced;
    status.synced_at = 1;
    Expect(ToolbarText(status).rfind("云端已同步 ", 0) == 0 && status.CanSync(), "synced with its time");
    status.conflicts = 3;
    Expect(ToolbarText(status) == "云端 · 3 个冲突", "conflicts");
    status.deferred = 2;
    Expect(ToolbarText(status) == "云端 · 2 个媒体待本机文件", "waiting media first, as on the Mac");
    status.phase = Phase::Unavailable;
    Expect(ToolbarText(status) == "云端文件夹不可用" && status.CanSync(), "unavailable");
    status.phase = Phase::Syncing;
    Expect(status.Busy() && !status.CanSync(), "busy");
    status.request = 7;
    status.error = "e";
    status.folder = "云盘";
    const auto again = DecodeStatus(Encode(status));
    Expect(again && *again == status, "roundtrip");
    auto bad = Encode(status);
    bad["phase"] = "unknown";
    Expect(!DecodeStatus(bad), "unknown phase");
    bad = Encode(status);
    bad["conflicts"] = -1;
    Expect(!DecodeStatus(bad) && !DecodeStatus(Json::array()) && !DecodeStatus(Json::object()), "damaged status");
    Expect(ChooserMessage().find("密码、Skills 路径、项目与其他本机资源不会上传") != std::string::npos, "what stays here");
}
} // namespace

int main() {
    char pattern[] = "/tmp/xsime-cloud-status-XXXXXX";
    if (!mkdtemp(pattern)) return 1;
    SavedChoice(pattern);
    Words();
    fs::remove_all(pattern);
    if (!failures) std::cout << "ok: Capsule sync choice and words\n";
    return failures ? 1 : 0;
}
