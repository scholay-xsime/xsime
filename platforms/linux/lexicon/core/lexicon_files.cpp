#include "lexicon_files.hpp"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <ctime>
#include <sys/stat.h>

namespace rimes::lexicon {
namespace {
constexpr std::int64_t kTransferLifetime = 24 * 60 * 60;
std::filesystem::path Folder(const std::filesystem::path& root, const std::string& path) {
    return root / kDirectoryName / path;
}
bool Missing(const std::filesystem::path& path) {
    struct stat entry{};
    return lstat(path.c_str(), &entry) != 0 && errno == ENOENT;
}
} // namespace
std::optional<std::string> Storage::Read(const std::string& path, std::size_t limit) const {
    const auto full = Folder(root_, path);
    if (Missing(full)) return {};
    try {
        const runtime::PrivateDirectory folder(full.parent_path());
        return folder.Read(full.filename().string(), limit);
    } catch (const std::exception&) {
        struct stat entry{};
        if (lstat(full.c_str(), &entry) == 0 && S_ISREG(entry.st_mode) && static_cast<std::uint64_t>(entry.st_size) > limit)
            throw Failure(Error::FileTooLarge, path);
        throw Failure(Error::UnsafePath, path);
    }
}
std::vector<std::string> Storage::List(const std::string& directory) const {
    const auto full = Folder(root_, directory);
    if (Missing(full)) return {};
    try {
        const runtime::PrivateDirectory folder(full);
        std::vector<std::string> names;
        for (const auto& entry : std::filesystem::directory_iterator(full))
            if (entry.symlink_status().type() == std::filesystem::file_type::regular) names.push_back(entry.path().filename().string());
        return names;
    } catch (const std::exception&) { throw Failure(Error::UnsafePath, directory); }
}
void Storage::Write(const FileWrite& file) const {
    const auto full = Folder(root_, file.path);
    try {
        // Every folder below lexicon-review belongs to this user alone.
        const runtime::PrivateDirectory records(root_ / kDirectoryName);
        const runtime::PrivateDirectory dictionary(root_ / kDirectoryName / *std::filesystem::path(file.path).begin());
        const runtime::PrivateDirectory folder(full.parent_path());
        folder.Write(full.filename().string(), file.bytes);
    } catch (const std::exception&) { throw Failure(Error::WriteFailed, file.path); }
}
void Storage::Remove(const std::string& path) const {
    const auto full = Folder(root_, path);
    if (Missing(full)) return;
    try {
        const runtime::PrivateDirectory folder(full.parent_path());
        folder.Remove(full.filename().string());
    } catch (const std::exception&) { throw Failure(Error::WriteFailed, path); }
}
std::optional<StateHeader> Storage::Header(const std::string& dictionary) const {
    const auto text = Read(Files(dictionary).State(), kStateLimit);
    return text ? ParseStateHeader(std::string_view(*text).substr(0, 512)) : std::nullopt;
}
FileReader Storage::Reader() const {
    return {[storage = *this](const std::string& path, std::size_t limit) -> std::optional<std::string> {
                try { return storage.Read(path, limit); } catch (const Failure&) { return {}; }
            },
            [storage = *this](const std::string& directory) -> std::vector<std::string> {
                try { return storage.List(directory); } catch (const Failure&) { return {}; }
            }};
}
bool Storage::HasDictionary(const std::string& dictionary) const {
    struct stat entry{};
    return lstat((root_ / (Files(dictionary).dictionary + ".userdb")).c_str(), &entry) == 0 && S_ISDIR(entry.st_mode);
}
void Storage::RemoveTransfers(const std::string& id) const noexcept {
    try {
        if (!RequestID(id) || Missing(TransferRoot())) return;
        const auto folder = Transfers();
        for (const auto& entry : std::filesystem::directory_iterator(TransferRoot()))
            if (const auto name = entry.path().filename().string(); name.compare(0, id.size(), id) == 0) folder.Remove(name);
    } catch (...) {}
}
void Storage::RemoveOldTransfers() const noexcept {
    try {
        if (Missing(TransferRoot())) return;
        const auto folder = Transfers();
        for (const auto& entry : std::filesystem::directory_iterator(TransferRoot())) {
            struct stat file{};
            if (lstat(entry.path().c_str(), &file) == 0 && file.st_mtime + kTransferLifetime < std::time(nullptr))
                try { folder.Remove(entry.path().filename().string()); } catch (...) {}
        }
    } catch (...) {}
}
const Lexicon* FindLexicon(const std::string& dictionary) {
    const auto& list = MacLexicons();
    const auto found = std::find_if(list.begin(), list.end(), [&](const Lexicon& item) { return item.dictionary == dictionary; });
    return found == list.end() ? nullptr : &*found;
}
bool RequestID(const std::string& id) {
    return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == id.npos;
}
LocalTime LocalTimeOf(double seconds) {
    const auto whole = static_cast<std::time_t>(seconds);
    std::tm local{};
    if (!localtime_r(&whole, &local)) return {};
    return {local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec};
}
std::string DayOf(double seconds) {
    const auto local = LocalTimeOf(seconds);
    return DayString(local.year, local.month, local.day);
}
double Now() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}
} // namespace rimes::lexicon
