// Secrets on Linux, in the Secret Service.
#include "../crypto.hpp"
#include "platform.hpp"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <libsecret/secret.h>
#include <mutex>
#include <vector>

namespace xsime::service::platform {
namespace {

const SecretSchema* Schema() {
    static const SecretSchema schema = {
        "org.scholay.rimes.service", SECRET_SCHEMA_NONE, {{"item", SECRET_SCHEMA_ATTRIBUTE_STRING}, {nullptr, SECRET_SCHEMA_ATTRIBUTE_STRING}},
        0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
    return &schema;
}

/// No service, or one that refuses: that is not the same as no such item.
void Check(GError* error) {
    if (!error) return;
    const int code = error->code;
    const bool is_locked = g_error_matches(error, SECRET_ERROR, SECRET_ERROR_IS_LOCKED);
    const std::string where = std::string("Secret Service: ") + (error->message ? error->message : "");
    g_error_free(error);
    if (is_locked) throw StoreLockedError(where, code);
    throw SystemError(where, code);
}
/// The user closed the question for the password. libsecret does not call that an error.
[[noreturn]] void Locked() { throw StoreLockedError("Secret Service: locked", SECRET_ERROR_IS_LOCKED); }

struct Unref {
    void operator()(gpointer object) const { g_object_unref(object); }
};
using Item = std::unique_ptr<SecretItem, Unref>;

/// The question for the password of the keyring: one for the whole program, whichever store needs
/// it. Much is read without the user having done anything, so a question that was closed does not
/// come back for a while, unless the user does something that needs it.
class Question {
  public:
    /// Held while it is on the screen. Whoever needs the same waits for the answer instead of
    /// asking a second time.
    std::unique_lock<std::mutex> Turn() { return std::unique_lock<std::mutex>(turn_); }
    bool MayAsk() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return !closed_at_ || Time::now() - *closed_at_ > std::chrono::minutes(30);
    }
    void WasClosed() {
        const std::lock_guard<std::mutex> lock(mutex_);
        closed_at_ = Time::now();
    }
    void AskAgain() {
        const std::lock_guard<std::mutex> lock(mutex_);
        closed_at_.reset();
    }

  private:
    using Time = std::chrono::steady_clock;
    std::mutex turn_;
    mutable std::mutex mutex_;
    std::optional<Time::time_point> closed_at_;
};
Question& TheQuestion() {
    static Question question;
    return question;
}

/// libsecret's own ways to look up and to clear a password pass over one that stays locked, as if
/// there were none. Taken for that, a closed question would cost the sign-in and the keys of this
/// device. So the items are searched for, opened and used one step at a time.
class LibsecretStore final : public ServiceSecretStore {
  public:
    std::optional<Bytes> Read(const std::string& key) override {
        const auto items = Find(key);
        // There are two when the user has changed the default keyring since. The later one counts.
        const auto last = std::max_element(items.begin(), items.end(), [](const Item& a, const Item& b) { return secret_item_get_modified(a.get()) < secret_item_get_modified(b.get()); });
        if (last == items.end()) return std::nullopt;
        GError* error = nullptr;
        secret_item_load_secret_sync(last->get(), nullptr, &error);
        Check(error);
        SecretValue* value = secret_item_get_secret(last->get());
        if (!value) Locked();
        gsize length = 0;
        const gchar* text = secret_value_get(value, &length);
        Bytes out(text, length);
        secret_value_unref(value);
        return out;
    }
    void Write(const std::string& key, const Bytes& data) override {
        // Everything that is kept here is JSON.
        if (data.find('\0') != Bytes::npos || !g_utf8_validate(data.data(), static_cast<gssize>(data.size()), nullptr)) throw SystemError("Secret Service: not a text", 0);
        // This asks by itself, for the password or for one for a new keyring.
        const auto turn = TheQuestion().Turn();
        if (!TheQuestion().MayAsk() && !IsDefaultOpen()) Locked();
        GError* error = nullptr;
        const bool is_stored = secret_password_store_sync(Schema(), SECRET_COLLECTION_DEFAULT, "犀术IME 账号", data.c_str(), nullptr, &error, "item", key.c_str(), nullptr);
        // Here libsecret says "locked" when the question was closed.
        if (!is_stored && (!error || g_error_matches(error, SECRET_ERROR, SECRET_ERROR_IS_LOCKED))) TheQuestion().WasClosed();
        Check(error);
        if (!is_stored) Locked();
    }
    void Delete(const std::string& key) override {
        for (const auto& item : Find(key)) {
            GError* error = nullptr;
            const bool is_deleted = secret_item_delete_sync(item.get(), nullptr, &error);
            // Another process was quicker.
            const bool is_gone = error && g_error_matches(error, SECRET_ERROR, SECRET_ERROR_NO_SUCH_OBJECT);
            if (is_gone) g_clear_error(&error);
            Check(error);
            if (!is_deleted && !is_gone) Locked();
        }
    }
    void AskAgain() override { TheQuestion().AskAgain(); }

  private:
    /// Whether something can be stored without a question.
    static bool IsDefaultOpen() {
        GError* error = nullptr;
        const std::unique_ptr<SecretService, Unref> service(secret_service_get_sync(SECRET_SERVICE_NONE, nullptr, &error));
        Check(error);
        const std::unique_ptr<SecretCollection, Unref> collection(secret_collection_for_alias_sync(service.get(), SECRET_COLLECTION_DEFAULT, SECRET_COLLECTION_NONE, nullptr, &error));
        Check(error);
        return collection && !secret_collection_get_locked(collection.get());
    }
    /// Every item with this name, open. Throws while one of them stays locked.
    static std::vector<Item> Find(const std::string& key) {
        GError* error = nullptr;
        const std::unique_ptr<SecretService, Unref> service(secret_service_get_sync(SECRET_SERVICE_NONE, nullptr, &error));
        Check(error);
        GHashTable* attributes = secret_attributes_build(Schema(), "item", key.c_str(), nullptr);
        GList* found = secret_service_search_sync(service.get(), Schema(), attributes, SECRET_SEARCH_ALL, nullptr, &error);
        g_hash_table_unref(attributes);
        std::vector<Item> items;
        for (GList* one = found; one; one = one->next) items.emplace_back(static_cast<SecretItem*>(one->data));
        g_list_free(found);
        Check(error);

        GList* locked = nullptr;
        gint count = 0;
        for (const auto& item : items)
            if (secret_item_get_locked(item.get())) locked = g_list_prepend(locked, item.get()), ++count;
        if (count == 0) return items;
        gint opened = 0;
        const auto turn = TheQuestion().Turn();
        const bool may_ask = TheQuestion().MayAsk();
        if (may_ask) opened = secret_service_unlock_sync(service.get(), locked, nullptr, nullptr, &error);
        g_list_free(locked);
        if (opened >= count && !error) return items;
        // Only then: whoever tries again and again must not put the next question off for ever.
        if (may_ask) TheQuestion().WasClosed();
        Check(error);
        Locked();
    }
};

} // namespace

std::shared_ptr<ServiceSecretStore> MakeSecretStore(const std::filesystem::path&) { return std::make_shared<LibsecretStore>(); }

Bytes MachineId() {
    for (const char* path : {"/etc/machine-id", "/var/lib/dbus/machine-id"}) {
        std::ifstream file(path);
        std::string id;
        // While a system starts for the first time the file may say something else.
        if (std::getline(file, id) && id.size() == 32 && id.find_first_not_of("0123456789abcdef") == std::string::npos)
            return TheCrypto().Sha256("xsime-device-machine-v1:" + id);
    }
    return {};
}

} // namespace xsime::service::platform
