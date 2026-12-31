#include "cloud_status.hpp"
#include "private_files.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <ctime>
#include <stdexcept>
#include <sys/stat.h>
#include <tuple>

namespace rimes::capsule::cloud {
namespace {
constexpr auto kChoiceFile = "config-v1.json";
constexpr std::array<const char*, 6> kPhases{"unconfigured", "unavailable", "idle", "syncing", "synced", "failed"};

std::string Join(const std::vector<std::string>& parts) {
    std::string result;
    for (const auto& part : parts) {
        if (part.empty()) continue;
        if (!result.empty()) result += " · ";
        result += part;
    }
    return result;
}
bool Uuid(const std::string& value) {
    if (value.size() != 36) return false;
    for (std::size_t i = 0; i < value.size(); ++i) {
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? value[i] != '-' : !std::isxdigit(static_cast<unsigned char>(value[i]))) return false;
    }
    return true;
}
} // namespace

bool SyncStatus::operator==(const SyncStatus& other) const {
    const auto fields = [](const SyncStatus& s) {
        return std::tie(s.phase, s.configured, s.folder, s.message, s.synced_at, s.conflicts, s.deferred,
                        s.request, s.error, s.choosing);
    };
    return fields(*this) == fields(other);
}
Json Encode(const SyncStatus& s) {
    return {{"phase", kPhases[static_cast<std::size_t>(s.phase)]}, {"configured", s.configured},
            {"folder", s.folder}, {"message", s.message}, {"syncedAt", s.synced_at},
            {"conflicts", s.conflicts}, {"deferred", s.deferred}, {"request", s.request},
            {"error", s.error}, {"choosing", s.choosing}};
}
std::optional<SyncStatus> DecodeStatus(const Json& value) {
    try {
        SyncStatus s;
        const auto phase = std::find(kPhases.begin(), kPhases.end(), value.at("phase").get<std::string>());
        if (phase == kPhases.end()) return std::nullopt;
        s.phase = static_cast<Phase>(phase - kPhases.begin());
        s.configured = value.at("configured");
        s.folder = value.at("folder");
        s.message = value.at("message");
        s.synced_at = value.at("syncedAt");
        s.conflicts = value.at("conflicts");
        s.deferred = value.at("deferred");
        s.request = value.at("request");
        s.error = value.at("error");
        s.choosing = value.at("choosing");
        if (s.folder.size() > 1024 || s.message.size() > 4096 || s.error.size() > 4096 || s.conflicts < 0 ||
            s.deferred < 0 || s.synced_at < 0)
            return std::nullopt;
        return s;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

std::string ToolbarText(const SyncStatus& s) {
    switch (s.phase) {
    case Phase::Unconfigured: return "云端同步未设置";
    case Phase::Unavailable: return "云端文件夹不可用";
    case Phase::Idle: return "云端等待同步";
    case Phase::Syncing: return "云端正在同步";
    case Phase::Failed: return "云端同步失败";
    case Phase::Synced: break;
    }
    if (s.deferred) return "云端 · " + std::to_string(s.deferred) + " 个媒体待本机文件";
    if (s.conflicts) return "云端 · " + std::to_string(s.conflicts) + " 个冲突";
    const std::time_t when = s.synced_at;
    std::tm local{};
    char text[8] = "";
    if (s.synced_at && localtime_r(&when, &local) && std::strftime(text, sizeof(text), "%H:%M", &local))
        return std::string("云端已同步 ") + text;
    return "云端已同步";
}
std::string ToolbarTip(const SyncStatus& s) { return Join({ToolbarText(s), s.folder, s.message}); }
std::string BadgeText(const SyncStatus& s) {
    switch (s.phase) {
    case Phase::Unconfigured: return "未设置";
    case Phase::Unavailable: return "不可用";
    case Phase::Idle: return "等待同步";
    case Phase::Syncing: return "同步中";
    case Phase::Synced: return "已同步";
    case Phase::Failed: return "同步失败";
    }
    return {};
}
std::string DetailText(const SyncStatus& s) {
    if (!s.configured && s.phase == Phase::Unconfigured) return ToolbarText(s);
    return Join({s.folder.empty() ? "" : "文件夹：" + s.folder, s.message,
                 s.conflicts ? std::to_string(s.conflicts) + " 个冲突" : "",
                 s.deferred ? std::to_string(s.deferred) + " 个媒体待下载" : ""});
}
std::string Providers() {
    return "商用云盘：Dropbox、坚果云\n"
           "自建服务：Nextcloud、Synology Drive、Seafile（SeaDrive）\n"
           "同步文件夹：Syncthing、Resilio Sync、rclone 挂载等";
}
std::string ChooserMessage() {
    return "支持：" + Providers() + "\n请在云盘中新建或选择一个空文件夹。笔记（含富文本资产）、图片与文献同步；"
           "密码、Skills 路径、项目与其他本机资源不会上传。\n"
           "没有同步程序管理的普通文件夹，只会在这台电脑上多存一份。";
}

ChoiceStore::ChoiceStore(const std::filesystem::path& library)
    : directory_(library.lexically_normal().parent_path() / "capsule-sync") {}
bool ChoiceStore::Exists() const {
    struct stat entry{};
    return lstat((directory_ / kChoiceFile).c_str(), &entry) == 0;
}
std::optional<Choice> ChoiceStore::Load() const {
    if (!Exists()) return std::nullopt;
    const auto bytes = runtime::PrivateDirectory(directory_).Read(kChoiceFile, 16 * 1024);
    if (!bytes) return std::nullopt;
    const auto value = Json::parse(*bytes, nullptr, false);
    if (!value.is_object() || value.value("version", Json()) != 1 || value.value("enabled", Json()) != true ||
        !value.contains("libraryID") || !value["libraryID"].is_string() || !value.contains("folderPath") ||
        !value["folderPath"].is_string())
        throw std::runtime_error("Unreadable Capsule sync choice");
    Choice choice{value["libraryID"], value["folderPath"].get<std::string>()};
    if (!Uuid(choice.library_id) || !choice.folder.is_absolute())
        throw std::runtime_error("Unreadable Capsule sync choice");
    return choice;
}
void ChoiceStore::Save(const Choice& choice) const {
    runtime::PrivateDirectory(directory_).Write(kChoiceFile,
        Json{{"version", 1}, {"enabled", true}, {"libraryID", choice.library_id},
             {"folderPath", choice.folder.string()}}.dump(2) + "\n");
}
void ChoiceStore::Remove() const {
    if (Exists()) runtime::PrivateDirectory(directory_).Remove(kChoiceFile);
}
} // namespace rimes::capsule::cloud
