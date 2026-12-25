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
    const std::string where = std::string("Secret Service: ") + (error->message ? error->message : "");
    g_error_free(error);
    throw SystemError(where, code);
}
/// The user closed the question for the password. libsecret does not call that an error.
[[noreturn]] void Locked() { throw SystemError("Secret Service: locked", SECRET_ERROR_IS_LOCKED); }

struct Unref {
    void operator()(gpointer object) const { g_object_unref(object); }
};
using Item = std::unique_ptr<SecretItem, Unref>;

/// libsecret's own ways to look up and to clear a password pass over one that stays locked, as if
/// there were none. Taken for that, a closed question would cost the sign-in and the keys of this
/// device. So the items are searched for, opened and used one step at a time.
class LibsecretStore final : public ServiceSecretStore {
  public:
    std::optional<Bytes> Read(const std::string& key) override {
        const auto items = Find(key, false);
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
        GError* error = nullptr;
        const bool is_stored = secret_password_store_sync(Schema(), SECRET_COLLECTION_DEFAULT, "犀术IME 账号", data.c_str(), nullptr, &error, "item", key.c_str(), nullptr);
        Check(error);
        if (!is_stored) Locked();
    }
    void Delete(const std::string& key) override {
        for (const auto& item : Find(key, true)) {
            GError* error = nullptr;
            const bool is_deleted = secret_item_delete_sync(item.get(), nullptr, &error);
            // Another process was quicker.
            const bool is_gone = error && g_error_matches(error, SECRET_ERROR, SECRET_ERROR_NO_SUCH_OBJECT);
            if (is_gone) g_clear_error(&error);
            Check(error);
            if (!is_deleted && !is_gone) Locked();
        }
    }

  private:
    using Time = std::chrono::steady_clock;

    /// Every item with this name, open. Throws while one of them stays locked. `must_ask`: shows
    /// the question for the password even if the user has just closed it. Reading does not: much
    /// is read without the user having done anything, and each time would bring it back.
    std::vector<Item> Find(const std::string& key, bool must_ask) {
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
        if (must_ask || MayAsk()) opened = secret_service_unlock_sync(service.get(), locked, nullptr, nullptr, &error);
        g_list_free(locked);
        if (opened >= count && !error) return items;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            closed_at_ = Time::now();
        }
        Check(error);
        Locked();
    }
    bool MayAsk() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return !closed_at_ || Time::now() - *closed_at_ > std::chrono::minutes(30);
    }

    std::mutex mutex_;
    /// When the question for the password was last closed without one.
    std::optional<Time::time_point> closed_at_;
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
