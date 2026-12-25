// Copyright 2026 scholay
// SPDX-License-Identifier: Apache-2.0
#include "posix_files.hpp"
#include "text.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace rimes::capsule_sync {
namespace {
struct Descriptor {
    int value;
    explicit Descriptor(int fd) : value(fd) {}
    ~Descriptor() { if (value >= 0) close(value); }
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
};
[[noreturn]] void Fail(const std::string& what, const fs::path& path, int code) {
    throw Failure(Error::FileOperation, what + " " + path.filename().string() + "（" + std::strerror(code) + "）");
}
// FUSE drives such as rclone do not support every call.
bool Unsupported(int code) { return code == EINVAL || code == ENOSYS || code == ENOTSUP || code == EOPNOTSUPP; }
void Flush(int fd, const fs::path& path) {
    while (fsync(fd)) {
        if (errno == EINTR) continue;
        if (Unsupported(errno)) return;
        Fail("无法写入磁盘", path, errno);
    }
}
void FlushDirectory(const fs::path& directory) {
    const Descriptor fd(open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (fd.value >= 0) Flush(fd.value, directory);
}
#ifdef __APPLE__
timespec Modified(const struct stat& info) { return info.st_mtimespec; }
#else
timespec Modified(const struct stat& info) { return info.st_mtim; }
#endif
// No device number: Linux renumbers network and btrfs mounts at every boot.
std::string Fingerprint(const struct stat& info) {
    const auto modified = Modified(info);
    return std::to_string(info.st_ino) + ":" + std::to_string(info.st_size) + ":" +
        std::to_string(modified.tv_sec) + ":" + std::to_string(modified.tv_nsec);
}
// 0, or errno. EEXIST when something is already there.
int RenameNew(const fs::path& from, const fs::path& to) {
#if defined(__linux__) && defined(RENAME_NOREPLACE)
    if (!renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE)) return 0;
    if (!Unsupported(errno)) return errno;
#elif defined(__APPLE__)
    if (!renamex_np(from.c_str(), to.c_str(), RENAME_EXCL)) return 0;
    if (!Unsupported(errno)) return errno;
#endif
    struct stat info {};
    if (!lstat(to.c_str(), &info)) return EEXIST;
    if (errno != ENOENT) return errno;
    return rename(from.c_str(), to.c_str()) ? errno : 0;
}
// Another system's file name. It cannot be opened under the name given here,
// and the engine leaves it alone.
std::string Readable(const std::string& name) {
    if (text::ValidUtf8(name)) return name;
    std::string result;
    for (std::size_t at = 0; at < name.size();) {
        std::size_t length = 1;
        while (length <= 4 && !text::ValidUtf8(std::string_view(name).substr(at, length))) ++length;
        result += length <= 4 ? name.substr(at, length) : "\xEF\xBF\xBD";
        at += length <= 4 ? length : 1;
    }
    return result;
}
class FileGuard : public Files::Guard {
public:
    explicit FileGuard(int fd) : fd_(fd) {}
    ~FileGuard() override { flock(fd_, LOCK_UN); close(fd_); }
    FileGuard(const FileGuard&) = delete;
    FileGuard& operator=(const FileGuard&) = delete;
private:
    int fd_;
};
} // namespace

Item PosixFiles::Inspect(const fs::path& path) {
    Item result;
    struct stat info {};
    if (lstat(path.c_str(), &info)) {
        if (errno != ENOENT && errno != ENOTDIR) Fail("无法查看", path, errno);
        return result;
    }
    result.kind = S_ISREG(info.st_mode) ? ItemKind::File : S_ISDIR(info.st_mode) ? ItemKind::Directory
        : S_ISLNK(info.st_mode) ? ItemKind::Link : ItemKind::Other;
    result.size = info.st_size > 0 ? static_cast<std::uint64_t>(info.st_size) : 0;
    result.fingerprint = Fingerprint(info);
    return result;
}

std::vector<std::string> PosixFiles::List(const fs::path& directory) {
    const auto closer = [](DIR* handle) { closedir(handle); };
    const int fd = open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) throw Failure(Error::UnsafeItem, directory.string());
    const std::unique_ptr<DIR, decltype(closer)> handle(fdopendir(fd), closer);
    if (!handle) { const int code = errno; close(fd); Fail("无法列出", directory, code); }
    std::vector<std::string> names;
    // A half-read listing would look like missing entries, so errors count.
    for (;;) {
        errno = 0;
        const auto* entry = readdir(handle.get());
        if (!entry) {
            if (errno) Fail("无法列出", directory, errno);
            return names;
        }
        const std::string name = entry->d_name;
        if (name == "." || name == "..") continue;
        names.push_back(Readable(name));
    }
}

std::string PosixFiles::Read(const fs::path& path, std::uint64_t maximum, Place place) {
    const Descriptor fd(open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
    struct stat before {}, after {};
    if (fd.value < 0 || fstat(fd.value, &before) || !S_ISREG(before.st_mode) || before.st_size <= 0 ||
        static_cast<std::uint64_t>(before.st_size) > maximum || (place != Place::Media && before.st_nlink > 1))
        throw Failure(Error::UnsafeItem, path.string());
    std::string bytes(static_cast<std::size_t>(before.st_size), '\0');
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto count = read(fd.value, &bytes[offset], bytes.size() - offset);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) Fail("无法读取", path, errno);
        if (!count) throw Failure(Error::Conflict, path.filename().string());
        offset += static_cast<std::size_t>(count);
    }
    if (fstat(fd.value, &after) || Fingerprint(before) != Fingerprint(after))
        throw Failure(Error::Conflict, path.filename().string());
    return bytes;
}

void PosixFiles::EnsureDirectory(const fs::path& path, Place place) {
    struct stat info {};
    if (lstat(path.c_str(), &info)) {
        if (errno != ENOENT) throw Failure(Error::UnsafeItem, path.string());
        if (path.has_relative_path() && path.parent_path() != path) {
            struct stat parent {};
            if (stat(path.parent_path().c_str(), &parent)) EnsureDirectory(path.parent_path(), place);
        }
        if (mkdir(path.c_str(), 0700) && errno != EEXIST) Fail("无法创建文件夹", path, errno);
        if (lstat(path.c_str(), &info)) Fail("无法创建文件夹", path, errno);
    }
    if (!S_ISDIR(info.st_mode) || info.st_uid != geteuid()) throw Failure(Error::UnsafeItem, path.string());
    // Only when needed: a mode change wakes the cloud program's file watcher.
    // Cloud drives without permissions keep what they have.
    if ((info.st_mode & 0777) != 0700 && chmod(path.c_str(), 0700) && place != Place::Cloud)
        Fail("无法收紧同步目录权限", path, errno);
}

void PosixFiles::Write(const fs::path& path, std::string_view bytes, bool create_only) {
    const auto existing = Inspect(path).kind;
    if (existing != ItemKind::Missing) {
        if (create_only) throw Failure(Error::Conflict, path.filename().string());
        if (existing != ItemKind::File) throw Failure(Error::UnsafeItem, path.string());
    }
    const auto staged = path.parent_path() / ("." + path.filename().string() + "." + text::Upper(text::RandomUuid()) + ".tmp");
    int failed = 0;
    {
        const Descriptor fd(open(staged.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC | O_NOFOLLOW, 0600));
        if (fd.value < 0) Fail("无法创建同步临时文件", path, errno);
        try {
            std::size_t offset = 0;
            while (offset < bytes.size()) {
                const auto count = write(fd.value, bytes.data() + offset, bytes.size() - offset);
                if (count < 0 && errno == EINTR) continue;
                if (count <= 0) Fail("无法写入", path, errno);
                offset += static_cast<std::size_t>(count);
            }
            if (fchmod(fd.value, 0600) && !Unsupported(errno) && errno != EPERM) Fail("无法收紧文件权限", path, errno);
            Flush(fd.value, path);
        } catch (...) {
            unlink(staged.c_str());
            throw;
        }
    }
    failed = create_only ? RenameNew(staged, path) : rename(staged.c_str(), path.c_str()) ? errno : 0;
    if (failed) {
        unlink(staged.c_str());
        if (failed == EEXIST) throw Failure(Error::Conflict, path.filename().string());
        Fail("无法写入", path, failed);
    }
    FlushDirectory(path.parent_path());
}

void PosixFiles::Remove(const fs::path& file) {
    if (Inspect(file).kind != ItemKind::File) throw Failure(Error::UnsafeItem, file.string());
    if (unlink(file.c_str())) Fail("无法删除", file, errno);
    FlushDirectory(file.parent_path());
}

std::unique_ptr<Files::Guard> PosixFiles::Lock(const fs::path& path) {
    const int fd = open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (fd < 0) Fail("无法打开存储锁", path, errno);
    auto guard = std::make_unique<FileGuard>(fd);
    if (fchmod(fd, 0600)) Fail("无法打开存储锁", path, errno);
    while (flock(fd, LOCK_EX))
        if (errno != EINTR) Fail("无法取得存储锁", path, errno);
    return guard;
}

fs::path PosixFiles::Resolve(const fs::path& path) { return fs::canonical(path); }
bool PosixFiles::Writable(const fs::path& directory) { return !access(directory.c_str(), W_OK | X_OK); }
} // namespace rimes::capsule_sync
