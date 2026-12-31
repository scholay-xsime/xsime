#include "account_server.hpp"
#include "adapters/platform.hpp"
#include "machine_store.hpp"
#include "private_file.hpp"
#include "private_files.hpp"
#include <csignal>
#include <cstdlib>
#include <gio/gio.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
using namespace rimes;
namespace service = xsime::service;

// The keyring is one for all of the user's programs. A second data folder, and a practice
// service, keep apart what is theirs.
class NamedStore final : public service::ServiceSecretStore {
public:
    NamedStore(std::shared_ptr<ServiceSecretStore> base, std::string name) : base_(std::move(base)), name_(std::move(name)) {}
    std::optional<service::Bytes> Read(const std::string& key) override { return base_->Read(name_ + key); }
    void Write(const std::string& key, const service::Bytes& data) override { base_->Write(name_ + key, data); }
    void Delete(const std::string& key) override { base_->Delete(name_ + key); }
    void AskAgain() override { base_->AskAgain(); }
private:
    const std::shared_ptr<ServiceSecretStore> base_;
    const std::string name_;
};

// Whether a program that keeps secrets runs, or would be started for the question.
bool HasKeyring() {
    auto* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    if (!bus) return false;
    bool has = false;
    for (const char* list : {"ListNames", "ListActivatableNames"}) {
        auto* reply = g_dbus_connection_call_sync(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", list, nullptr,
                                                  G_VARIANT_TYPE("(as)"), G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr);
        if (!reply) continue;
        auto* names = g_variant_get_child_value(reply, 0);
        auto** each = g_variant_get_strv(names, nullptr);
        has = has || g_strv_contains(each, "org.freedesktop.secrets");
        g_free(each);
        g_variant_unref(names);
        g_variant_unref(reply);
    }
    g_object_unref(bus);
    return has;
}

// Whether reading a secret would make the system ask for the keyring's password.
bool IsKeyringLocked() {
    auto* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    if (!bus) return false;
    const auto call = [&](const char* path, const char* interface, const char* method, GVariant* arguments, const char* type) {
        return g_dbus_connection_call_sync(bus, "org.freedesktop.secrets", path, interface, method, arguments, G_VARIANT_TYPE(type), G_DBUS_CALL_FLAGS_NONE, 5000, nullptr, nullptr);
    };
    bool is_locked = false;
    if (auto* alias = call("/org/freedesktop/secrets", "org.freedesktop.Secret.Service", "ReadAlias", g_variant_new("(s)", "default"), "(o)")) {
        const char* path = nullptr;
        g_variant_get(alias, "(&o)", &path);
        if (std::string_view(path) != "/")
            if (auto* reply = call(path, "org.freedesktop.DBus.Properties", "Get", g_variant_new("(ss)", "org.freedesktop.Secret.Collection", "Locked"), "(v)")) {
                GVariant* value = nullptr;
                g_variant_get(reply, "(v)", &value);
                is_locked = g_variant_is_of_type(value, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean(value);
                g_variant_unref(value);
                g_variant_unref(reply);
            }
        g_variant_unref(alias);
    }
    g_object_unref(bus);
    return is_locked;
}

// Mailbox tells the user what came, as it does for everything that comes to it.
mode_t usual_mask = 022;
void Tell(const std::string& thread) {
    if (!g_getenv("DISPLAY") && !g_getenv("WAYLAND_DISPLAY")) return;
    const char* chosen = g_getenv("RIMES_MAILBOX");
    const char* program = chosen && *chosen ? chosen : access(RIMES_INSTALLED_MAILBOX, X_OK) == 0 ? RIMES_INSTALLED_MAILBOX : RIMES_BUILD_MAILBOX;
    gchar* arguments[] = {const_cast<gchar*>(program), const_cast<gchar*>("--notify-thread"), const_cast<gchar*>(thread.c_str()), nullptr};
    // Mailbox may stay, and its terminal makes files with this mask.
    g_spawn_async(nullptr, arguments, nullptr, G_SPAWN_DEFAULT, +[](gpointer) { umask(usual_mask); }, nullptr, nullptr, nullptr);
}

// The name other devices will show for this one.
std::string ComputerName() {
    std::string name;
    if (gchar* text = nullptr; g_file_get_contents("/etc/machine-info", &text, nullptr, nullptr)) {
        auto* file = g_key_file_new();
        const auto whole = std::string("[machine]\n") + text;
        if (g_key_file_load_from_data(file, whole.data(), whole.size(), G_KEY_FILE_NONE, nullptr))
            if (auto* pretty = g_key_file_get_string(file, "machine", "PRETTY_HOSTNAME", nullptr)) {
                if (auto* bare = g_shell_unquote(pretty, nullptr)) {
                    if (g_utf8_validate(bare, -1, nullptr)) name = bare;
                    g_free(bare);
                }
                g_free(pretty);
            }
        g_key_file_free(file);
        g_free(text);
    }
    if (name.empty()) name = g_get_host_name();
    return name.empty() || name == "localhost" ? "Linux" : name;
}

// Tests sign in at a practice service on this very computer, and nowhere else.
std::string PracticeAddress() {
    const char* text = std::getenv("RIMES_ACCOUNT_ADDRESS");
    const std::string address = text ? text : "";
    constexpr std::string_view kHere = "http://127.0.0.1:";
    const bool is_here = address.size() > kHere.size() && address.size() <= kHere.size() + 5 && address.compare(0, kHere.size(), kHere) == 0 &&
                         address.find_first_not_of("0123456789", kHere.size()) == std::string::npos;
    if (!address.empty() && !is_here) throw std::runtime_error("The practice service has to be on this computer");
    return address;
}
} // namespace

int main(int argc, char** arguments) {
    if (argc != 1) {
        g_printerr("rimes-account is started by XSIME.\n");
        return 2;
    }
    std::signal(SIGPIPE, SIG_IGN);
    usual_mask = umask(077);
    try {
        auto listener = account::Listener::Open();
        if (!listener) return 0; // another one is there already
        account::ServerParts parts;
        parts.root = runtime::UserRoot().lexically_normal();
        parts.has_keyring = HasKeyring;
        parts.is_keyring_locked = IsKeyringLocked;
        parts.received = Tell;
        if (const char* quiet = std::getenv("RIMES_ACCOUNT_QUIET_MS")) parts.quiet = std::chrono::milliseconds(std::max(100, std::atoi(quiet)));
        const auto practice = PracticeAddress();
        const auto usual = std::filesystem::path(g_get_home_dir()) / ".local/share/rimes";
        std::shared_ptr<service::ServiceSecretStore> secrets = service::platform::MakeSecretStore({});
        if (parts.root != usual || !practice.empty()) secrets = std::make_shared<NamedStore>(secrets, runtime::Sha256(parts.root.string() + "\n" + practice).substr(0, 16) + ".");
        const auto machine = service::platform::MachineId();
        secrets = std::make_shared<service::MachineBoundStore>(secrets, machine);
        auto& mine = parts.service;
        mine.transport = service::platform::MakeTransport();
        mine.secrets = secrets;
        mine.device_secrets = service::platform::MakeDeviceSecretStore(secrets);
        mine.folder = parts.root / "service";
        mine.machine = machine;
        mine.platform = service::Platform::Linux;
        mine.device_name = ComputerName();
        // A practice service plays the official one.
        if (!practice.empty()) mine.official = *(mine.address = practice);
        service::MakePrivateFolder(mine.folder);
        // It ends with the session, when its bus goes away.
        auto* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
        const auto ended = account::Serve(*listener, std::move(parts));
        if (bus) g_object_unref(bus);
        listener.reset();
        if (ended == account::Ended::Replaced) {
            std::error_code ignored;
            auto program = std::filesystem::read_symlink("/proc/self/exe", ignored).string();
            program = program.substr(0, program.rfind(" (deleted)"));
            umask(usual_mask);
            execv(program.c_str(), arguments); // not there any more: XSIME was removed
        }
        return 0;
    } catch (const std::exception&) {
        g_printerr("rimes-account could not start.\n");
        return 1;
    }
}
