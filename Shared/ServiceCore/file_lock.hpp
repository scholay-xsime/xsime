#pragma once
// A lock that several processes, and several objects of one process, take turns with.
#include <filesystem>
#include <optional>

namespace xsime::service {

class FileLock {
  public:
    /// An open file nobody holds yet. Throws `SystemError` when it cannot be opened.
    explicit FileLock(const std::filesystem::path& file);
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
    /// Lets go of it.
    ~FileLock();

    /// Takes it if nobody else has it now. Throws `SystemError` when the file cannot be locked.
    bool TryLock();
    /// Lets go of it. The file stays.
    void Unlock();

  private:
#ifdef _WIN32
    void* handle_;
#else
    int file_;
#endif
    bool is_held_ = false;
};

} // namespace xsime::service
