#include "private_file.hpp"
#include "service_error.hpp"
#include <chrono>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace xsime::service {
namespace {

/// Written first and then put in place of the file.
std::filesystem::path Draft(std::filesystem::path file) { return file += ".new"; }

} // namespace

void RemoveFile(const std::filesystem::path& file) {
    for (const auto& one : {file, Draft(file)}) {
        std::error_code error;
        for (int attempts = 20; !std::filesystem::remove(one, error) && error; --attempts) {
#ifdef _WIN32
            // A virus scanner may have it open for a moment.
            const bool is_busy = error.value() == ERROR_ACCESS_DENIED || error.value() == ERROR_SHARING_VIOLATION;
#else
            const bool is_busy = false;
#endif
            if (attempts <= 0 || !is_busy) throw SystemError("remove", error.value());
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
    }
}

#ifdef _WIN32

namespace {
struct Handle {
    HANDLE value;
    explicit Handle(HANDLE value) : value(value) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { Close(); }
    void Close() {
        if (value != INVALID_HANDLE_VALUE) CloseHandle(value);
        value = INVALID_HANDLE_VALUE;
    }
};
} // namespace

void MakePrivateFolder(const std::filesystem::path& folder) {
    // What is in the user's profile is the user's alone by what it inherits.
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    if (error) throw SystemError("CreateDirectory", error.value());
}

std::optional<Bytes> ReadPrivateFile(const std::filesystem::path& file) {
    const Handle handle(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (handle.value == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return std::nullopt;
        throw SystemError("CreateFile", error);
    }
    Bytes data;
    char part[65'536];
    for (DWORD count = 0;;) {
        if (!ReadFile(handle.value, part, sizeof part, &count, nullptr)) throw SystemError("ReadFile", GetLastError());
        if (count == 0) return data;
        data.append(part, count);
    }
}

void WritePrivateFile(const std::filesystem::path& file, std::string_view data) {
    const auto draft = Draft(file);
    Handle handle(CreateFileW(draft.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (handle.value == INVALID_HANDLE_VALUE) throw SystemError("CreateFile", GetLastError());
    while (!data.empty()) {
        DWORD count = 0;
        const auto part = static_cast<DWORD>(data.size() < 1'048'576 ? data.size() : 1'048'576);
        if (!WriteFile(handle.value, data.data(), part, &count, nullptr)) throw SystemError("WriteFile", GetLastError());
        data.remove_prefix(count);
    }
    if (!FlushFileBuffers(handle.value)) throw SystemError("FlushFileBuffers", GetLastError());
    handle.Close();
    // A virus scanner may have the old file open for a moment.
    for (int attempts = 20; !MoveFileExW(draft.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH); --attempts) {
        const DWORD error = GetLastError();
        if (attempts <= 0 || (error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION)) throw SystemError("MoveFileEx", error);
        ::Sleep(25);
    }
}

#else

namespace {
struct File {
    int value;
    explicit File(int value) : value(value) {}
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    ~File() { close(value); }
};
} // namespace

void MakePrivateFolder(const std::filesystem::path& folder) {
    std::error_code error;
    if (folder.has_parent_path()) std::filesystem::create_directories(folder.parent_path(), error);
    if (mkdir(folder.c_str(), 0700) != 0 && errno != EEXIST) throw SystemError("mkdir", errno);
}

std::optional<Bytes> ReadPrivateFile(const std::filesystem::path& path) {
    const File file(open(path.c_str(), O_RDONLY | O_CLOEXEC));
    if (file.value < 0) {
        if (errno == ENOENT) return std::nullopt;
        throw SystemError("open", errno);
    }
    Bytes data;
    char part[65'536];
    for (;;) {
        const auto count = read(file.value, part, sizeof part);
        if (count == 0) return data;
        if (count > 0) data.append(part, static_cast<std::size_t>(count));
        else if (errno != EINTR) throw SystemError("read", errno);
    }
}

void WritePrivateFile(const std::filesystem::path& path, std::string_view data) {
    const auto draft = Draft(path);
    {
        const File file(open(draft.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600));
        if (file.value < 0 || fchmod(file.value, 0600) != 0) throw SystemError("open", errno);
        while (!data.empty()) {
            const auto count = write(file.value, data.data(), data.size());
            if (count >= 0) data.remove_prefix(static_cast<std::size_t>(count));
            else if (errno != EINTR) throw SystemError("write", errno);
        }
        if (fsync(file.value) != 0) throw SystemError("fsync", errno);
    }
    if (rename(draft.c_str(), path.c_str()) != 0) throw SystemError("rename", errno);
    // The new name has to outlast a power cut as well. Some file systems cannot promise that.
    const File folder(open(path.parent_path().c_str(), O_RDONLY | O_CLOEXEC));
    if (folder.value >= 0) (void)!fsync(folder.value);
}

#endif

} // namespace xsime::service
