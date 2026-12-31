// One device of an account, on the command line: for trying two of them against a practice
// service on this machine. It keeps its secrets in plain files, so it takes no other service.
//
//   xsime-service-device <http://127.0.0.1:port> <folder> <platform> <name>
//
// Commands come on the standard input, one to a line. Whatever changes is printed as a word and
// JSON. `tools/swift_device.swift` does the same with RimesCore, and `tools/two_devices.py`
// makes two of them work together.
#include "../adapters/platform.hpp"
#include "../device_link_text.hpp"
#include "../private_file.hpp"
#include "../service_text.hpp"
#include "../url.hpp"
#include "../user_service.hpp"
#include <iostream>
#include <nlohmann/json.hpp>

using namespace xsime::service;
using Json = nlohmann::json;

namespace {

constexpr const char* kHelp = R"(signin                 prints the page to open; then: answer <address it came back with>
answer <address>       signout | account | devices | refresh | wake | rest
show | scan <code>     allow | decline | close
send <text>            to every paired device
remove <name>          rename <name>
set <setting> on|off   sync on|off|now|reset|clear
ask <text>             asks 犀术AI
quit)";

std::mutex printing;
/// Each kind of line only when it says something new.
void Print(const std::string& word, const Json& value) {
    static std::map<std::string, std::string> last;
    const std::string text = value.dump();
    const std::lock_guard<std::mutex> lock(printing);
    if (const auto found = last.find(word); found != last.end() && found->second == text) return;
    last[word] = text;
    std::cout << word << ' ' << text << std::endl;
}

/// For practice alone: plain files.
class PracticeSecrets final : public ServiceSecretStore {
  public:
    explicit PracticeSecrets(std::filesystem::path folder) : folder_(std::move(folder)) { MakePrivateFolder(folder_); }
    std::optional<Bytes> Read(const std::string& key) override { return ReadPrivateFile(folder_ / key); }
    void Write(const std::string& key, const Bytes& data) override { WritePrivateFile(folder_ / key, data); }
    void Delete(const std::string& key) override { std::filesystem::remove(folder_ / key); }

  private:
    const std::filesystem::path folder_;
};

/// Received texts and the settings, in one file each.
class Inbox final : public DeviceTextInbox {
  public:
    explicit Inbox(std::filesystem::path file) : file_(std::move(file)), texts_(Json::parse(ReadPrivateFile(file_).value_or("[]"))) { Show(); }
    DeviceInboxAnswer Receive(const ReceivedDeviceText& text) override {
        for (const auto& one : texts_)
            if (one.at("id") == text.id) return DeviceInboxAnswer::Accepted;
        texts_.push_back({{"id", text.id}, {"from", text.device_name}, {"title", text.title}, {"text", text.text}});
        WritePrivateFile(file_, texts_.dump());
        Show();
        return DeviceInboxAnswer::Accepted;
    }

  private:
    void Show() const {
        Json shown = Json::array();
        for (auto one : texts_) {
            one.erase("id");
            shown.push_back(std::move(one));
        }
        Print("texts", shown);
    }
    const std::filesystem::path file_;
    Json texts_;
};

class Settings final : public SyncedSettingsSource {
  public:
    explicit Settings(std::filesystem::path file) : file_(std::move(file)), flags_(Json::parse(ReadPrivateFile(file_).value_or("{}"))) { Show(); }
    SettingValues Values() override {
        const std::lock_guard<std::mutex> lock(mutex_);
        SettingValues values;
        for (const auto& name : synced_settings::Names()) values[name] = SettingValue::Standard();
        for (const auto& [name, value] : flags_.items()) values[name] = SettingValue::Flag(value.get<bool>());
        return values;
    }
    void Apply(const SettingValues& values) override {
        const std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& [name, value] : values) {
            if (value == SettingValue::Flag(true)) flags_[name] = true;
            else if (value == SettingValue::Flag(false)) flags_[name] = false;
            else flags_.erase(name);
        }
        Keep();
    }
    void Set(const std::string& name, bool value) {
        const std::lock_guard<std::mutex> lock(mutex_);
        flags_[name] = value;
        Keep();
    }

  private:
    void Keep() {
        WritePrivateFile(file_, flags_.dump());
        Show();
    }
    void Show() const { Print("settings", flags_); }
    std::mutex mutex_;
    const std::filesystem::path file_;
    Json flags_;
};

const char* Word(LinkedDevice::Status status) {
    constexpr const char* kWords[] = {"paired", "waiting", "away", "unpaired"};
    return kWords[static_cast<int>(status)];
}
const char* Word(DevicePairingState::Kind kind) {
    constexpr const char* kWords[] = {"idle", "showing", "asking", "confirming", "waiting", "paired", "failed"};
    return kWords[static_cast<int>(kind)];
}
const char* Word(DeviceTransfer::State state) {
    constexpr const char* kWords[] = {"waiting", "sent", "delivered", "too-long", "blocked", "unsupported", "uncertain", "refused", "expired", "failed"};
    return kWords[static_cast<int>(state)];
}
const char* Word(SettingsSyncState::Kind kind) {
    constexpr const char* kWords[] = {"off", "working", "up-to-date", "waiting-for-key", "failed"};
    return kWords[static_cast<int>(kind)];
}

void Show(UserService& service) {
    // One after the other, so that the last line is also the latest.
    static std::mutex showing;
    const std::lock_guard<std::mutex> lock(showing);
    const auto account = service.page().state();
    if (account.loaded) {
        const bool is_signed_in = account.phase == ServiceAccountState::Phase::SignedIn;
        Print("account", {{"signedIn", is_signed_in},
                          {"name", account.credentials ? account.credentials->DisplayName() : ""},
                          {"member", service.page().Membership().has_value()},
                          {"error", account.error ? service_text::Message(*account.error, true) : ""}});
    }
    const auto state = service.devices().State();
    if (!state.is_loaded) return;
    Print("signed-in", state.is_signed_in);
    Print("may", {{"send", state.can_send}, {"sync", state.can_sync}});
    Json devices = Json::array(), transfers = Json::array();
    for (const auto* list : {&state.devices, &state.unpaired})
        for (const auto& device : *list) devices.push_back({{"name", device.name}, {"platform", Name(device.platform)}, {"status", Word(device.status)}});
    for (const auto& transfer : state.transfers) transfers.push_back(Word(transfer.state));
    Print("devices", devices);
    Print("transfers", transfers);
    Print("pairing", {{"state", Word(state.pairing.kind)},
                      {"code", state.pairing.code},
                      {"name", state.pairing.name},
                      {"error", state.pairing.failure ? device_link_text::Pairing(*state.pairing.failure, true) : ""}});
    Print("sync", {{"state", Word(state.sync.kind)}, {"error", state.sync.problem ? device_link_text::Sync(state.sync, !state.devices.empty(), true) : ""}});
    Print("problem", state.problem ? device_link_text::Problem(*state.problem, true) : "");
}

int Run(const std::string& address, const std::filesystem::path& folder, Platform platform, const std::string& name) {
    MakePrivateFolder(folder);
    const auto secrets = std::make_shared<PracticeSecrets>(folder / "secrets");
    const auto settings = std::make_shared<Settings>(folder / "settings.json");
    UserServiceParts parts;
    parts.transport = platform::MakeTransport();
    parts.secrets = secrets;
    parts.device_secrets = platform::MakeDeviceSecretStore(secrets);
    parts.folder = folder / "service";
    parts.platform = platform;
    parts.device_name = name;
    parts.inbox = std::make_shared<Inbox>(folder / "inbox.json");
    parts.settings = settings;
    parts.address = address;
    parts.official = address; // the stand-in plays the official service
    UserService service(std::move(parts));
    service.Observe([&] { Show(service); });
    SignInPage page([](const std::string& url) {
        Print("page", url);
        return true;
    });
    std::thread signing;
    const auto finish_signing = [&] {
        page.Cancel();
        if (signing.joinable()) signing.join();
    };
    service.page().Load();
    if (service.WasUsed()) service.Start();
    Print("ready", true);

    int count = 0;
    for (std::string line; std::getline(std::cin, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto space = line.find(' ');
        const std::string command = line.substr(0, space), rest = space == std::string::npos ? "" : line.substr(space + 1);
        auto& devices = service.devices();
        try {
            if (command == "quit") break;
            else if (command == "signin") {
                finish_signing();
                signing = std::thread([&] { service.page().SignIn([&](const std::string& url) { return page.Open(url); }); });
            } else if (command == "answer") {
                page.Answer(rest);
                if (signing.joinable()) signing.join();
                service.ShowDevices();
            } else if (command == "signout") service.page().SignOut();
            else if (command == "account") service.page().Refresh();
            else if (command == "devices") service.ShowDevices();
            else if (command == "refresh") devices.Refresh();
            else if (command == "wake") service.Start();
            else if (command == "rest") service.Stop();
            else if (command == "show") devices.ShowCode();
            else if (command == "scan") devices.Scan(rest);
            else if (command == "allow") devices.AllowPairing();
            else if (command == "decline") devices.DeclinePairing();
            else if (command == "close") devices.ClosePairing();
            else if (command == "send") {
                const auto state = devices.State();
                for (const auto& device : state.Recipients()) devices.Send(rest, device.id, "试一试");
            } else if (command == "remove") {
                const auto state = devices.State();
                for (const auto& device : state.devices)
                    if (device.name == rest) devices.Remove(device.id);
            } else if (command == "rename") devices.Rename(rest);
            else if (command == "set") {
                const auto at = rest.rfind(' ');
                settings->Set(rest.substr(0, at), at != std::string::npos && rest.substr(at + 1) == "on");
                devices.SettingsChanged();
            } else if (command == "sync") {
                if (rest == "on" || rest == "off") devices.SetSync(rest == "on");
                else if (rest == "now") devices.SyncNow();
                else if (rest == "reset") devices.ResetSync();
                else if (rest == "clear") devices.ClearSync();
            } else if (command == "ask") {
                Print("answer", service.account().AskAi({"回答", rest}, [](const std::string&, const std::string&) {}));
            } else std::cout << kHelp << std::endl;
        } catch (const ServiceError& error) {
            Print("failed", service_text::Message(error, true));
        } catch (const DeviceSendError& error) {
            Print("failed", device_link_text::Sending(error.kind, true));
        } catch (const std::exception& error) {
            Print("failed", error.what());
        }
        // Whoever reads "done" has seen what came of it.
        Show(service);
        Print("done", ++count);
    }
    page.Close();
    finish_signing();
    service.Close();
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    const auto address = argc == 5 ? Url::Parse(argv[1]) : std::nullopt;
    const auto platform = argc == 5 ? PlatformNamed(argv[3]) : std::nullopt;
    if (!address || address->scheme != "http" || address->host != "127.0.0.1" || !platform) {
        std::cerr << "xsime-service-device <http://127.0.0.1:port> <folder> <linux|windows|android|macos|ios> <name>\n" << kHelp << std::endl;
        return 2;
    }
    try {
        return Run(argv[1], std::filesystem::u8path(argv[2]), *platform, argv[4]);
    } catch (const std::exception& error) {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
