#include "mail_store.hpp"
#include "text_util.hpp"
#include <algorithm>
#include <fstream>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>

namespace rimes::mail {
namespace {
using Json = nlohmann::json;
namespace fs = std::filesystem;

template <typename T>
T Get(const Json& object, const char* key, T fallback) {
    const auto found = object.find(key);
    if (found == object.end() || found->is_null()) return fallback;
    try {
        return found->get<T>();
    } catch (const Json::exception&) {
        return fallback;
    }
}

std::int64_t GetSeconds(const Json& object, const char* key) {
    const auto found = object.find(key);
    if (found == object.end() || !found->is_number()) return 0;
    return static_cast<std::int64_t>(found->get<double>());
}

Json AccountJson(const Account& account) {
    Json value = {{"id", account.id},           {"address", account.address},   {"imapHost", account.imap_host},
                  {"imapPort", account.imap_port}, {"smtpHost", account.smtp_host}, {"smtpPort", account.smtp_port}};
    if (!account.provider_id.empty()) value["providerID"] = account.provider_id;
    return value;
}

Account AccountFrom(const Json& value) {
    Account account;
    account.id = Get<std::string>(value, "id", "");
    account.address = Get<std::string>(value, "address", "");
    account.provider_id = Get<std::string>(value, "providerID", "");
    account.imap_host = Get<std::string>(value, "imapHost", "");
    account.imap_port = Get<std::uint16_t>(value, "imapPort", 993);
    account.smtp_host = Get<std::string>(value, "smtpHost", "");
    account.smtp_port = Get<std::uint16_t>(value, "smtpPort", 465);
    return account;
}

Json SummaryJson(const MessageSummary& message) {
    return {{"accountID", message.account_id}, {"uid", message.uid},         {"fromName", message.from_name},
            {"fromAddress", message.from_address}, {"to", message.to},         {"subject", message.subject},
            {"date", message.date},              {"size", message.size},       {"seen", message.seen},
            {"hasAttachments", message.has_attachments}};
}

MessageSummary SummaryFrom(const Json& value) {
    MessageSummary message;
    message.account_id = Get<std::string>(value, "accountID", "");
    message.uid = Get<std::uint32_t>(value, "uid", 0);
    message.from_name = Get<std::string>(value, "fromName", "");
    message.from_address = Get<std::string>(value, "fromAddress", "");
    message.to = Get<std::string>(value, "to", "");
    message.subject = Get<std::string>(value, "subject", "");
    message.date = GetSeconds(value, "date");
    message.size = Get<std::int64_t>(value, "size", 0);
    message.seen = Get<bool>(value, "seen", false);
    message.has_attachments = Get<bool>(value, "hasAttachments", false);
    return message;
}

Json BodyJson(const MessageBody& body) {
    Json value = {{"text", body.text}, {"attachments", body.attachments}, {"truncated", body.truncated}, {"wasHTML", body.was_html}};
    if (!body.header.empty()) value["header"] = body.header;
    return value;
}

MessageBody BodyFrom(const Json& value) {
    MessageBody body;
    body.text = Get<std::string>(value, "text", "");
    body.attachments = Get<std::vector<std::string>>(value, "attachments", {});
    body.truncated = Get<bool>(value, "truncated", false);
    body.was_html = Get<bool>(value, "wasHTML", false);
    body.header = Get<std::string>(value, "header", "");
    return body;
}

bool NewerFirst(const MessageSummary& a, const MessageSummary& b) {
    return a.date > b.date || (a.date == b.date && a.uid > b.uid);
}

std::optional<std::string> ReadFile(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return std::nullopt;
    std::ostringstream contents;
    contents << stream.rdbuf();
    return contents.str();
}

bool IsSafeId(const std::string& id) {
    return !id.empty() && id.size() <= 64 &&
           std::all_of(id.begin(), id.end(), [](char c) { return IsAlpha(c) || IsDigit(c) || c == '-'; });
}

} // namespace

void WritePrivateFile(const fs::path& path, const std::string& contents) {
    std::error_code ignored;
    fs::create_directories(path.parent_path());
    fs::permissions(path.parent_path(), fs::perms::owner_all, fs::perm_options::replace, ignored);
    fs::path temporary = path;
    temporary += ".edit";
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        if (!stream) throw MailError(ErrorKind::Input, "无法写入邮箱数据：" + path.filename().string());
        stream << contents;
        stream.flush();
        if (!stream) throw MailError(ErrorKind::Input, "无法写入邮箱数据：" + path.filename().string());
    }
    fs::permissions(temporary, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ignored);
    fs::rename(temporary, path);
}

MailStore::MailStore(fs::path root) : root_(std::move(root)) {}

fs::path MailStore::CachePath(const std::string& id) const { return root_ / "cache" / (id + ".json"); }

void MailStore::Load() {
    accounts_.clear();
    caches_.clear();
    if (const auto text = ReadFile(root_ / "accounts.json")) {
        const Json document = Json::parse(*text, nullptr, false);
        if (document.is_array())
            for (const auto& value : document) {
                Account account = AccountFrom(value);
                if (IsSafeId(account.id) && !account.address.empty()) accounts_.push_back(std::move(account));
            }
    }
    for (const auto& account : accounts_) {
        const auto text = ReadFile(CachePath(account.id));
        if (!text) continue;
        const Json document = Json::parse(*text, nullptr, false);
        if (!document.is_object()) continue;
        AccountCache cache;
        cache.uid_validity = Get<std::uint32_t>(document, "uidValidity", 0);
        if (const auto messages = document.find("messages"); messages != document.end() && messages->is_array())
            for (const auto& value : *messages) {
                MessageSummary message = SummaryFrom(value);
                message.account_id = account.id;
                if (message.uid != 0) cache.messages.push_back(std::move(message));
            }
        if (const auto bodies = document.find("bodies"); bodies != document.end() && bodies->is_object())
            for (const auto& [uid, value] : bodies->items()) cache.bodies[uid] = BodyFrom(value);
        if (document.contains("lastSync") && document["lastSync"].is_number()) cache.last_sync = GetSeconds(document, "lastSync");
        cache.last_error = Get<std::string>(document, "lastError", "");
        caches_[account.id] = std::move(cache);
    }
}

const Account* MailStore::FindAccount(const std::string& id) const {
    for (const auto& account : accounts_)
        if (account.id == id) return &account;
    return nullptr;
}

std::optional<std::string> MailStore::AccountIdForAddress(const std::string& address) const {
    for (const auto& account : accounts_)
        if (EqualsIgnoreCase(account.address, Trim(address))) return account.id;
    return std::nullopt;
}

const AccountCache* MailStore::Cache(const std::string& id) const {
    const auto found = caches_.find(id);
    return found == caches_.end() ? nullptr : &found->second;
}

void MailStore::SaveAccounts() const {
    Json document = Json::array();
    for (const auto& account : accounts_) document.push_back(AccountJson(account));
    WritePrivateFile(root_ / "accounts.json", document.dump(2));
}

void MailStore::SaveCache(const std::string& id) const {
    const auto found = caches_.find(id);
    if (found == caches_.end() || !IsSafeId(id)) return;
    const AccountCache& cache = found->second;
    Json document = {{"uidValidity", cache.uid_validity}};
    Json messages = Json::array();
    for (const auto& message : cache.messages) messages.push_back(SummaryJson(message));
    document["messages"] = std::move(messages);
    Json bodies = Json::object();
    for (const auto& [uid, body] : cache.bodies) bodies[uid] = BodyJson(body);
    document["bodies"] = std::move(bodies);
    if (cache.last_sync) document["lastSync"] = *cache.last_sync;
    if (!cache.last_error.empty()) document["lastError"] = cache.last_error;
    try {
        WritePrivateFile(CachePath(id), document.dump());
    } catch (const MailError&) {
        // The cache is a convenience; the next sync rebuilds it.
    }
}

void MailStore::UpsertAccount(const Account& account) {
    if (!IsSafeId(account.id)) throw MailError(ErrorKind::Input, "账户标识无效");
    accounts_.erase(std::remove_if(accounts_.begin(), accounts_.end(), [&](const Account& a) { return a.id == account.id; }),
                    accounts_.end());
    accounts_.push_back(account);
    SaveAccounts();
}

void MailStore::RemoveAccount(const std::string& id) {
    accounts_.erase(std::remove_if(accounts_.begin(), accounts_.end(), [&](const Account& a) { return a.id == id; }),
                    accounts_.end());
    caches_.erase(id);
    std::error_code ignored;
    if (IsSafeId(id)) fs::remove(CachePath(id), ignored);
    SaveAccounts();
}

void MailStore::ApplyInbox(const std::string& account_id, const InboxResult& result, std::int64_t now) {
    AccountCache& cache = caches_[account_id];
    if (cache.uid_validity != result.status.uid_validity) {
        // UIDs from an older UIDVALIDITY no longer identify the same messages.
        cache.messages.clear();
        cache.bodies.clear();
        cache.uid_validity = result.status.uid_validity;
    }
    std::map<std::uint32_t, MessageSummary> by_uid;
    for (const auto& message : cache.messages) by_uid[message.uid] = message;
    for (const auto& message : result.messages) by_uid[message.uid] = message;
    cache.messages.clear();
    for (auto& [uid, message] : by_uid) cache.messages.push_back(std::move(message));
    std::sort(cache.messages.begin(), cache.messages.end(), NewerFirst);
    if (cache.messages.size() > kRetainedMessages) cache.messages.resize(kRetainedMessages);
    std::set<std::string> kept;
    for (const auto& message : cache.messages) kept.insert(std::to_string(message.uid));
    for (auto it = cache.bodies.begin(); it != cache.bodies.end();)
        it = kept.count(it->first) ? std::next(it) : cache.bodies.erase(it);
    cache.last_sync = now;
    cache.last_error.clear();
    SaveCache(account_id);
}

void MailStore::RecordError(const std::string& account_id, const std::string& message) {
    caches_[account_id].last_error = message;
    SaveCache(account_id);
}

void MailStore::StoreBody(const MessageSummary& message, const MessageBody& body) {
    const auto found = caches_.find(message.account_id);
    if (found == caches_.end()) return;
    found->second.bodies[std::to_string(message.uid)] = body;
    for (auto& summary : found->second.messages)
        if (summary.uid == message.uid) summary.seen = true;
    SaveCache(message.account_id);
}

std::vector<MessageSummary> MailStore::AllMessages() const {
    std::vector<MessageSummary> all;
    for (const auto& account : accounts_)
        if (const auto* cache = Cache(account.id)) all.insert(all.end(), cache->messages.begin(), cache->messages.end());
    std::sort(all.begin(), all.end(), NewerFirst);
    return all;
}

int MailStore::UnreadCount() const {
    int count = 0;
    for (const auto& account : accounts_)
        if (const auto* cache = Cache(account.id))
            for (const auto& message : cache->messages) count += message.seen ? 0 : 1;
    return count;
}

std::optional<MessageBody> MailStore::Body(const MessageSummary& message) const {
    const auto* cache = Cache(message.account_id);
    if (!cache) return std::nullopt;
    const auto found = cache->bodies.find(std::to_string(message.uid));
    if (found == cache->bodies.end()) return std::nullopt;
    return found->second;
}

std::optional<MessageSummary> MailStore::Message(const std::string& id) const {
    for (const auto& account : accounts_)
        if (const auto* cache = Cache(account.id))
            for (const auto& message : cache->messages)
                if (message.Id() == id) return message;
    return std::nullopt;
}

} // namespace rimes::mail
