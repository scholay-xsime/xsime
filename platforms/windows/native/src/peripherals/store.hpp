#pragma once
#include <filesystem>
#include <iterator>
#include <optional>
#include <set>

#include "../workbench/provider.hpp"

namespace rimes::windows::peripherals {
using core::Json;
inline bool ClipboardHasFiles(const Json& value) {
  const auto archive = value.find("clipboard");
  if (archive == value.end() || !archive->is_object()) return false;
  const auto files = archive->find("files");
  return files != archive->end() && files->is_array() && !files->empty();
}
struct ClipboardContent;
struct ClipboardFormat;
enum class Module {
  Temporary,
  Capture,
  Notes,
  Resources,
  Passwords,
  Terminal,
  Chat,
  Inbox,
  // IMAP/SMTP mail (rimes::mail::MailStore), never a Store record module.
  Mail
};
inline constexpr const char* kModuleIds[] = {
    "temporary", "capture",  "notes", "resources",
    "passwords", "terminal", "chat",  "inbox", "mail"};
inline constexpr const wchar_t* kModuleNames[] = {
    L"剪贴板", L"捕获", L"笔记", L"资源", L"密码", L"终端", L"对话", L"收件", L"邮箱"};
inline constexpr unsigned kModuleCount =
    static_cast<unsigned>(std::size(kModuleIds));
inline constexpr unsigned kMailboxFirst = 5;  // terminal, chat, inbox, mail
std::string NewId();
std::filesystem::path DefaultRoot();
std::string ReadFile(const std::filesystem::path&,
                     std::size_t limit = 1024 * 1024);
void AtomicWrite(const std::filesystem::path&, const std::string&);
// Says that a record was deleted, not lost, until the sync has passed it on.
std::filesystem::path DeletedMark(const std::filesystem::path& root, const std::string& id);
// The length of an MP4 file that was written to its end, nothing for any other.
std::optional<double> VideoSeconds(const std::filesystem::path&);
std::string Seal(const std::string&);
std::string Unseal(const std::string&);
void Wipe(std::string&);
struct CleanupPolicy {
  std::size_t recent_items = 200;
  std::uint64_t recent_bytes = 1024ULL * 1024 * 1024;
  std::uint64_t capture_bytes = 10ULL * 1024 * 1024 * 1024;
  std::uint64_t capture_age = 30ULL * 24 * 3600 * 10000000;
  std::uint64_t orphan_grace = 3600ULL * 10000000;
};
struct CleanupResult {
  std::size_t records = 0, assets = 0;
  std::uint64_t bytes = 0;
};

// One independently replaceable record per item. No document, password or
// conversation is part of the IME settings file or installation payload.
class Store {
 public:
  explicit Store(std::filesystem::path root = DefaultRoot());
  Json List(Module, const std::string& search = "",
            const std::string& filter = "all") const;
  Json Get(const std::string& id) const;
  Json Save(Json value, std::uint64_t expected_revision = 0);
  Json PromoteTemporary(const Json&);
  Json RecordClipboardText(const std::string&);
  Json RecordClipboard(const ClipboardContent&, Module = Module::Temporary);
  std::vector<ClipboardFormat> ClipboardFormats(const Json&) const;
  void Erase(const std::string& id, std::uint64_t expected_revision);
  Json Import(Module, const std::filesystem::path&,
              const std::string& terminal = "");
  Json ImportData(Module, const std::string& title,
                  const std::string& extension, const std::string& bytes,
                  const std::string& terminal = "", bool temporary_capture = false);
  // A place inside the private store for a file that is still being written.
  std::filesystem::path Working(const std::string& extension) const;
  // Takes over a finished file by moving it, so its size does not matter.
  Json Adopt(Json record, const std::filesystem::path& file, const std::string& poster_png = "");
  // Recordings that ended with the program, before anyone could take them over.
  // Only at the start, when nothing is being recorded. Returns how many.
  int RecoverRecordings();
  CleanupResult Cleanup(const std::set<std::string>& protected_ids = {},
                        CleanupPolicy policy = {}, std::uint64_t now = 0);
  bool Enabled(Module) const;
  void Enable(Module, bool);
  std::optional<Module> CapsuleSelection() const;
  void RememberCapsuleSelection(Module);
  std::optional<Module> MailboxSelection() const;
  void RememberMailboxSelection(Module);
  bool CollectClipboard() const;
  void SetCollectClipboard(bool);
  // 设置 › 账号 › 我的设备: whether the user's own phones may fetch this computer's clipboard.
  // Off until the user says otherwise, and never synced.
  bool PhonesFetchClipboard() const;
  void SetPhonesFetchClipboard(bool);
  Json Preferences() const;
  void Preferences(Json);
  std::filesystem::path Asset(const Json&) const;
  // The same file under the name a person knows it by, for pasting elsewhere.
  std::filesystem::path NamedAsset(const Json&) const;
  // Every record that can be read, whichever module is switched on. Damaged
  // ones are named in unreadable: they exist, they are not deleted.
  std::vector<Json> Everything(std::set<std::string>* unreadable) const;
  const std::filesystem::path& Root() const { return root_; }
  bool Contains(const std::string& id) const;

 private:
  std::filesystem::path root_;
  std::filesystem::path RecordPath(const std::string&) const;
};

// Physical letter batches, never IME text. The public default is the same four
// chords as macOS; custom credentials persist only salted hashes.
class RevealGate {
 public:
  explicit RevealGate(const std::filesystem::path& root);
  bool Key(unsigned virtual_key, bool down);
  void Reset();
  bool Authorized() const;
  unsigned Progress() const { return static_cast<unsigned>(batches_.size()); }
  bool Held() const { return !held_.empty(); }
  bool Failed() const { return failed_; }
  void Change(const std::vector<std::string>& first,
              const std::vector<std::string>& confirm);

 private:
  std::filesystem::path root_;
  std::set<unsigned> held_, batch_;
  std::vector<std::string> batches_;
  std::uint64_t until_ = 0;
  bool failed_ = false;
};
Json FreezeRoute(const workbench::Settings&);
workbench::Settings ResolveRoute(const Json&, const workbench::Settings&);
std::string ConversationPrompt(const Json&);
}  // namespace rimes::windows::peripherals
