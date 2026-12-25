#include "capsule_files.hpp"

#include <Windows.h>
#include <winioctl.h>

#include <algorithm>

#include "store.hpp"

namespace rimes::windows::peripherals {
using capsule_sync::Error;
using capsule_sync::Failure;
using capsule_sync::Item;
using capsule_sync::ItemKind;
using capsule_sync::Place;
using workbench::Utf8;
using workbench::Wide;
namespace {
namespace fs = std::filesystem;
// Newer than some SDK and MinGW headers.
constexpr DWORD kRecallOnOpen = 0x00040000, kRecallOnData = 0x00400000, kPinned = 0x00080000, kUnpinned = 0x00100000;
struct Handle {
  HANDLE value = INVALID_HANDLE_VALUE;
  explicit Handle(HANDLE handle) : value(handle) {}
  ~Handle() { if (*this) CloseHandle(value); }
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
  explicit operator bool() const { return value != INVALID_HANDLE_VALUE && value != nullptr; }
};
std::string Name(const fs::path& path) {
  try { return Utf8(path.filename().wstring()); } catch (...) { return "?"; }
}
bool Gone(DWORD code) {
  return code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND || code == ERROR_NOT_READY || code == ERROR_BAD_NETPATH ||
      code == ERROR_BAD_NET_NAME || code == ERROR_INVALID_DRIVE;
}
// Another program, most often the cloud program itself, has the file open.
bool Busy(DWORD code) {
  return code == ERROR_SHARING_VIOLATION || code == ERROR_LOCK_VIOLATION || code == ERROR_USER_MAPPED_FILE;
}
[[noreturn]] void Fail(const char* what, const fs::path& path, DWORD code) {
  if (Busy(code)) throw Failure(Error::Conflict, Name(path));
  if (code >= 350 && code <= 404)  // ERROR_CLOUD_FILE_*
    throw Failure(Error::Unavailable, Name(path) + " 还没有从云盘下载完");
  throw Failure(Error::FileOperation, std::string(what) + " " + Name(path) + "（" + std::to_string(code) + "）");
}
std::wstring Long(const fs::path& path) {
  auto text = path.lexically_normal().make_preferred().wstring();
  if (text.starts_with(L"\\\\?\\") || !path.is_absolute()) return text;
  if (text.starts_with(L"\\\\")) return L"\\\\?\\UNC\\" + text.substr(2);
  return L"\\\\?\\" + text;
}
template <class Action>
bool Patiently(Action action) {
  for (int attempt = 0;; ++attempt) {
    if (action()) return true;
    const auto code = GetLastError();
    if (attempt == 5 || (!Busy(code) && code != ERROR_ACCESS_DENIED)) { SetLastError(code); return false; }
    Sleep(40);
  }
}
std::string Fingerprint(const BY_HANDLE_FILE_INFORMATION& info) {
  return std::to_string(info.nFileIndexHigh) + "." + std::to_string(info.nFileIndexLow) + ":" + std::to_string(info.nFileSizeHigh) + "." +
      std::to_string(info.nFileSizeLow) + ":" + std::to_string(info.ftLastWriteTime.dwHighDateTime) + "." +
      std::to_string(info.ftLastWriteTime.dwLowDateTime);
}
// Attributes that say: only a stand-in is here, reading asks the network.
bool StandIn(DWORD attributes) { return attributes & (kRecallOnData | kRecallOnOpen | FILE_ATTRIBUTE_OFFLINE); }

class LockGuard : public capsule_sync::Files::Guard {
 public:
  explicit LockGuard(HANDLE file) : file_(file) {}
  ~LockGuard() override {
    OVERLAPPED at{};
    UnlockFileEx(file_.value, 0, 1, 0, &at);
  }

 private:
  Handle file_;
};
}  // namespace

Item CapsuleFiles::Inspect(const fs::path& path) {
  Item result;
  // Without data access, a stand-in is not downloaded by looking at it.
  const Handle file(CreateFileW(Long(path).c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
  BY_HANDLE_FILE_INFORMATION info{};
  if (!file || !GetFileInformationByHandle(file.value, &info)) {
    const auto code = GetLastError();
    if (!Gone(code)) Fail("无法查看", path, code);
    return result;
  }
  result.kind = info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? ItemKind::Directory
      : info.dwFileAttributes & FILE_ATTRIBUTE_DEVICE ? ItemKind::Other : ItemKind::File;
  if (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
    FILE_ATTRIBUTE_TAG_INFO tag{};
    if (!GetFileInformationByHandleEx(file.value, FileAttributeTagInfo, &tag, sizeof(tag)) || IsReparseTagNameSurrogate(tag.ReparseTag))
      result.kind = ItemKind::Link;
  }
  result.size = static_cast<std::uint64_t>(info.nFileSizeHigh) << 32 | info.nFileSizeLow;
  result.fingerprint = Fingerprint(info);
  return result;
}
// A name that is not valid text gets U+FFFD in it. The engine reports such a
// file and never opens it.
static std::string ListedName(const std::wstring& name) {
  const auto length = static_cast<int>(name.size());
  std::string text(static_cast<std::size_t>(WideCharToMultiByte(CP_UTF8, 0, name.data(), length, nullptr, 0, nullptr, nullptr)), '\0');
  WideCharToMultiByte(CP_UTF8, 0, name.data(), length, text.data(), static_cast<int>(text.size()), nullptr, nullptr);
  return text;
}
std::vector<std::string> CapsuleFiles::List(const fs::path& directory) {
  if (Inspect(directory).kind != ItemKind::Directory) throw Failure(Error::UnsafeItem, Name(directory));
  WIN32_FIND_DATAW entry{};
  const auto find = FindFirstFileExW(Long(directory / L"*").c_str(), FindExInfoBasic, &entry, FindExSearchNameMatch, nullptr, 0);
  std::vector<std::string> names;
  if (find == INVALID_HANDLE_VALUE) {
    const auto code = GetLastError();
    if (code == ERROR_FILE_NOT_FOUND) return names;
    Fail("无法列出", directory, code);
  }
  struct Close { HANDLE find; ~Close() { FindClose(find); } } close{find};
  // A half-read listing would look like missing entries, so errors count.
  for (;;) {
    const std::wstring name = entry.cFileName;
    if (name != L"." && name != L".." && !(entry.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)) {
      names.push_back(ListedName(name));
    }
    if (FindNextFileW(find, &entry)) continue;
    const auto code = GetLastError();
    if (code == ERROR_NO_MORE_FILES) return names;
    Fail("无法列出", directory, code);
  }
}
std::string CapsuleFiles::Read(const fs::path& path, std::uint64_t maximum, Place place) {
  const auto seen = Inspect(path);
  if (seen.kind != ItemKind::File) throw Failure(Error::UnsafeItem, Name(path));
  HANDLE opened = INVALID_HANDLE_VALUE;
  if (!Patiently([&] {
        opened = CreateFileW(Long(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        return opened != INVALID_HANDLE_VALUE;
      })) Fail("无法读取", path, GetLastError());
  const Handle file(opened);
  BY_HANDLE_FILE_INFORMATION before{}, after{};
  if (!GetFileInformationByHandle(file.value, &before)) Fail("无法读取", path, GetLastError());
  const auto size = static_cast<std::uint64_t>(before.nFileSizeHigh) << 32 | before.nFileSizeLow;
  if (!size || size > maximum || (place != Place::Media && before.nNumberOfLinks > 1)) throw Failure(Error::UnsafeItem, Name(path));
  if (Fingerprint(before) != seen.fingerprint) throw Failure(Error::Conflict, Name(path));
  std::string bytes(static_cast<std::size_t>(size), '\0');
  for (std::size_t offset = 0; offset < bytes.size();) {
    DWORD count = 0;
    const auto part = static_cast<DWORD>((std::min)(bytes.size() - offset, std::size_t{1} << 20));
    if (!::ReadFile(file.value, bytes.data() + offset, part, &count, nullptr)) Fail("无法读取", path, GetLastError());
    if (!count) throw Failure(Error::Conflict, Name(path));
    offset += count;
  }
  if (!GetFileInformationByHandle(file.value, &after) || Fingerprint(before) != Fingerprint(after)) throw Failure(Error::Conflict, Name(path));
  return bytes;
}
void CapsuleFiles::EnsureDirectory(const fs::path& path, Place place) {
  const auto kind = Inspect(path).kind;
  if (kind == ItemKind::Directory) return;  // Private ones inherit the rights of the Capsule folder.
  if (kind != ItemKind::Missing) throw Failure(Error::UnsafeItem, Name(path));
  const auto parent = path.parent_path();
  if (!parent.empty() && parent != path && Inspect(parent).kind == ItemKind::Missing) EnsureDirectory(parent, place);
  if (!CreateDirectoryW(Long(path).c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
    Fail("无法创建文件夹", path, GetLastError());
  if (Inspect(path).kind != ItemKind::Directory) throw Failure(Error::UnsafeItem, Name(path));
}
void CapsuleFiles::Write(const fs::path& path, std::string_view bytes, bool create_only) {
  const auto existing = Inspect(path).kind;
  if (existing != ItemKind::Missing) {
    if (create_only) throw Failure(Error::Conflict, Name(path));
    if (existing != ItemKind::File) throw Failure(Error::UnsafeItem, Name(path));
  }
  const auto staged = path.parent_path() / (L"." + Wide(NewId()).substr(0, 18) + L".tmp");
  const auto drop = [&] { DeleteFileW(Long(staged).c_str()); };
  DWORD failed = 0;
  {
    const Handle file(CreateFileW(Long(staged).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file) Fail("无法写入", path, GetLastError());
    for (std::size_t offset = 0; offset < bytes.size() && !failed;) {
      DWORD count = 0;
      const auto part = static_cast<DWORD>((std::min)(bytes.size() - offset, std::size_t{1} << 20));
      if (!WriteFile(file.value, bytes.data() + offset, part, &count, nullptr) || !count) failed = GetLastError() ? GetLastError() : ERROR_WRITE_FAULT;
      offset += count;
    }
    // Virtual drives of some cloud programs have nothing to flush.
    if (!failed && !FlushFileBuffers(file.value) && GetLastError() != ERROR_INVALID_FUNCTION && GetLastError() != ERROR_NOT_SUPPORTED)
      failed = GetLastError();
  }
  if (failed) { drop(); Fail("无法写入", path, failed); }
  if (!Patiently([&] {
        return MoveFileExW(Long(staged).c_str(), Long(path).c_str(), MOVEFILE_WRITE_THROUGH | (create_only ? 0U : MOVEFILE_REPLACE_EXISTING)) != FALSE;
      })) {
    const auto code = GetLastError();
    drop();
    if (code == ERROR_ALREADY_EXISTS || code == ERROR_FILE_EXISTS) throw Failure(Error::Conflict, Name(path));
    Fail("无法写入", path, code);
  }
}
void CapsuleFiles::Remove(const fs::path& path) {
  if (Inspect(path).kind != ItemKind::File) throw Failure(Error::UnsafeItem, Name(path));
  if (!Patiently([&] { return DeleteFileW(Long(path).c_str()) != FALSE; })) Fail("无法删除", path, GetLastError());
}
std::unique_ptr<CapsuleFiles::Guard> CapsuleFiles::Lock(const fs::path& path) {
  const auto file = CreateFileW(Long(path).c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
      FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) Fail("无法打开存储锁", path, GetLastError());
  OVERLAPPED at{};
  if (!LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &at)) {
    const auto code = GetLastError();
    CloseHandle(file);
    Fail("无法取得存储锁", path, code);
  }
  return std::make_unique<LockGuard>(file);
}
fs::path CapsuleFiles::Resolve(const fs::path& path) {
  const Handle file(CreateFileW(Long(path).c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
  if (!file) Fail("无法打开", path, GetLastError());
  std::wstring name(32768, L'\0');
  const auto length = GetFinalPathNameByHandleW(file.value, name.data(), static_cast<DWORD>(name.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
  if (!length || length >= name.size()) return path.lexically_normal();  // Virtual drives cannot always tell.
  name.resize(length);
  if (name.starts_with(L"\\\\?\\UNC\\")) return L"\\\\" + name.substr(8);
  if (name.starts_with(L"\\\\?\\")) return name.substr(4);
  return name;
}
bool CapsuleFiles::Writable(const fs::path& directory) {
  const Handle file(CreateFileW(Long(directory / (L"." + Wide(NewId()).substr(0, 18) + L".tmp")).c_str(), GENERIC_WRITE | DELETE, 0, nullptr,
      CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr));
  return static_cast<bool>(file);
}
bool CapsuleFiles::IsPlaceholder(const fs::path& path) {
  const auto name = Long(path);
  const auto attributes = GetFileAttributesW(name.c_str());
  std::lock_guard lock(mutex_);
  if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) || !StandIn(attributes)) {
    requested_.erase(path);
    return false;
  }
  const auto now = GetTickCount64();
  const auto [asked, first] = requested_.emplace(path, now);
  // "Always keep on this device": the cloud program fetches it by itself. If
  // it does not react within half a minute, reading the file asks again.
  if (first) SetFileAttributesW(name.c_str(), (attributes & ~kUnpinned & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED)) | kPinned);
  return first || now - asked->second < 30000;
}
bool CapsuleFiles::IsCloudFolder(const fs::path& path) {
  // OneDrive, iCloud, Dropbox, Nextcloud and others register with Windows.
  using SyncRoot = HRESULT(WINAPI*)(LPCWSTR, int, void*, DWORD, DWORD*);
  if (const auto api = LoadLibraryExW(L"cldapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
    bool found = false;
    if (const auto query = reinterpret_cast<SyncRoot>(reinterpret_cast<void*>(GetProcAddress(api, "CfGetSyncRootInfoByPath")))) {
      alignas(8) std::byte info[2048]{};
      DWORD size = 0;
      found = SUCCEEDED(query(path.c_str(), 0 /* CF_SYNC_ROOT_INFO_BASIC */, info, sizeof(info), &size));
    }
    FreeLibrary(api);
    if (found) return true;
  }
  // Google Drive is a drive of its own.
  wchar_t volume[MAX_PATH + 1]{}, label[MAX_PATH + 1]{};
  return GetVolumePathNameW(path.c_str(), volume, MAX_PATH) && GetVolumeInformationW(volume, label, MAX_PATH, nullptr, nullptr, nullptr, nullptr, 0) &&
      std::wstring(label).starts_with(L"Google Drive");
}
}  // namespace rimes::windows::peripherals
