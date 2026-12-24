// Secrets on Linux, in the Secret Service.
#include "../crypto.hpp"
#include "platform.hpp"
#include <algorithm>
#include <fstream>
#include <libsecret/secret.h>

namespace xsime::service::platform {
namespace {

const SecretSchema* Schema() {
    static const SecretSchema schema = {
        "org.scholay.rimes.service", SECRET_SCHEMA_NONE, {{"item", SECRET_SCHEMA_ATTRIBUTE_STRING}, {nullptr, SECRET_SCHEMA_ATTRIBUTE_STRING}},
        0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
    return &schema;
}

/// No service, a locked one the user did not open: that is not the same as no such item.
void Check(GError* error) {
    if (!error) return;
    const int code = error->code;
    const std::string where = std::string("Secret Service: ") + (error->message ? error->message : "");
    g_error_free(error);
    throw SystemError(where, code);
}

class LibsecretStore final : public ServiceSecretStore {
  public:
    std::optional<Bytes> Read(const std::string& key) override {
        GError* error = nullptr;
        gchar* value = secret_password_lookup_sync(Schema(), nullptr, &error, "item", key.c_str(), nullptr);
        Check(error);
        if (!value) return std::nullopt;
        Bytes out(value);
        secret_password_free(value);
        return out;
    }
    void Write(const std::string& key, const Bytes& data) override {
        // Everything that is kept here is JSON.
        if (data.find('\0') != Bytes::npos || !g_utf8_validate(data.data(), static_cast<gssize>(data.size()), nullptr)) throw SystemError("Secret Service: not a text", 0);
        GError* error = nullptr;
        secret_password_store_sync(Schema(), SECRET_COLLECTION_DEFAULT, "犀术IME 账号", data.c_str(), nullptr, &error, "item", key.c_str(), nullptr);
        Check(error);
    }
    void Delete(const std::string& key) override {
        GError* error = nullptr;
        secret_password_clear_sync(Schema(), nullptr, &error, "item", key.c_str(), nullptr);
        Check(error);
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
