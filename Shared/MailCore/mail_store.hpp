#pragma once
#include "mail_service.hpp"
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace rimes::mail {

struct AccountCache {
    std::uint32_t uid_validity = 0;
    std::vector<MessageSummary> messages;
    std::map<std::string, MessageBody> bodies;  // keyed by uid
    std::optional<std::int64_t> last_sync;
    std::string last_error;
};

/// Accounts and a bounded local cache of recent INBOX headers and opened bodies,
/// in the same layout and field names as the macOS MailStore:
/// `<root>/accounts.json` and `<root>/cache/<UUID>.json`. Passwords never touch
/// these files; they live in the platform SecretStore. Not thread-safe: use it
/// from the UI thread and run network operations elsewhere.
class MailStore {
  public:
    static constexpr std::size_t kRetainedMessages = 200;

    explicit MailStore(std::filesystem::path root);
    void Load();
    const std::filesystem::path& Root() const { return root_; }

    const std::vector<Account>& Accounts() const { return accounts_; }
    const Account* FindAccount(const std::string& id) const;
    std::optional<std::string> AccountIdForAddress(const std::string& address) const;
    const AccountCache* Cache(const std::string& id) const;

    void UpsertAccount(const Account& account);
    void RemoveAccount(const std::string& id);
    void ApplyInbox(const std::string& account_id, const InboxResult& result, std::int64_t now);
    void RecordError(const std::string& account_id, const std::string& message);
    void StoreBody(const MessageSummary& message, const MessageBody& body);

    /// Newest first across every account.
    std::vector<MessageSummary> AllMessages() const;
    int UnreadCount() const;
    std::optional<MessageBody> Body(const MessageSummary& message) const;
    std::optional<MessageSummary> Message(const std::string& id) const;

  private:
    void SaveAccounts() const;
    void SaveCache(const std::string& id) const;
    std::filesystem::path CachePath(const std::string& id) const;

    std::filesystem::path root_;
    std::vector<Account> accounts_;
    std::map<std::string, AccountCache> caches_;
};

/// Atomic, owner-only write (0600 file in a 0700 directory where supported).
void WritePrivateFile(const std::filesystem::path& path, const std::string& contents);

} // namespace rimes::mail
