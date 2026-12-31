#include "file_lock.hpp"
#include "service_error.hpp"
#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace xsime::service {

#ifdef _WIN32

FileLock::FileLock(const std::filesystem::path& file)
    : handle_(CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                          FILE_ATTRIBUTE_NORMAL, nullptr)) {
    if (handle_ == INVALID_HANDLE_VALUE) throw SystemError("CreateFile", GetLastError());
}

FileLock::~FileLock() {
    Unlock();
    CloseHandle(handle_);
}

bool FileLock::TryLock() {
    if (is_held_) return true;
    OVERLAPPED place{};
    is_held_ = LockFileEx(handle_, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &place) != 0;
    if (!is_held_ && GetLastError() != ERROR_LOCK_VIOLATION && GetLastError() != ERROR_IO_PENDING) throw SystemError("LockFileEx", GetLastError());
    return is_held_;
}

void FileLock::Unlock() {
    if (!is_held_) return;
    OVERLAPPED place{};
    UnlockFileEx(handle_, 0, 1, 0, &place);
    is_held_ = false;
}

#else

FileLock::FileLock(const std::filesystem::path& file) : file_(open(file.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600)) {
    if (file_ < 0) throw SystemError("open", errno);
}

FileLock::~FileLock() {
    // Said and not left to the closing: a child that was forked meanwhile has the same open file.
    Unlock();
    close(file_);
}

bool FileLock::TryLock() {
    if (is_held_) return true;
    int result = 0;
    do {
        result = flock(file_, LOCK_EX | LOCK_NB);
    } while (result != 0 && errno == EINTR);
    if (result != 0 && errno != EWOULDBLOCK) throw SystemError("flock", errno);
    is_held_ = result == 0;
    return is_held_;
}

void FileLock::Unlock() {
    if (!is_held_) return;
    flock(file_, LOCK_UN);
    is_held_ = false;
}

#endif

} // namespace xsime::service
