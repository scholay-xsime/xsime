// The account and the device put together, and a sign-in that knows its machine.
#include "../machine_store.hpp"
#include "../user_service.hpp"
#include "contract_site.hpp"

namespace xsime::service::testing {
namespace {
using Phase = ServiceAccountState::Phase;
const Json kMemberJson{{"plan", "member"}, {"until", nullptr}, {"entitlements", {"ai", "relay", "sync"}}};

/// One address with the account of a user behind it, and the devices of that account: `account`
/// deals with the tokens, and `devices` is shared by all who sign in to the same account.
class WholeSite final : public Transport {
  public:
    explicit WholeSite(std::shared_ptr<ContractSite> devices) : devices(std::move(devices)) {
        account.Set([](auto& s) { s.membership = kMemberJson; });
    }
    FakeSite account;
    const std::shared_ptr<ContractSite> devices;

    void Stream(const HttpRequest& request, const std::function<bool(int)>& status, const std::function<bool(std::string_view)>& data, const CancelToken& cancel) override {
        const auto path = Url::Parse(request.url)->path;
        const auto starts = [&](const char* prefix) { return path.rfind(prefix, 0) == 0; };
        if (!starts("/api/account/device") && !starts("/api/account/events") && !starts("/api/relay/") && !starts("/api/storage/")) {
            // Another sign-in is another connection to the devices' service, whatever it was before.
            if (request.body.find("authorization_code") != std::string::npos) {
                const std::lock_guard<std::mutex> lock(mutex_);
                token_ = "sign-in-" + Base64Encode(TheCrypto().Random(9));
                devices->Admit(token_);
            }
            return account.Stream(request, status, data, cancel);
        }
        HttpRequest inner = request;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            for (auto& [name, value] : inner.headers)
                if (name == "Authorization") value = !ended_ && value == "Bearer " + account.access() ? "Bearer " + token_ : "Bearer nobody";
        }
        devices->Stream(inner, status, data, cancel);
    }
    /// The service ends the sign-in: this device was taken off the list.
    void End() {
        account.RemoveDevice();
        const std::lock_guard<std::mutex> lock(mutex_);
        ended_ = true;
    }

  private:
    std::mutex mutex_;
    std::string token_;
    bool ended_ = false;
};

/// A program on one machine.
struct Program {
    explicit Program(const std::shared_ptr<ContractSite>& devices, Platform platform, std::string name)
        : site(std::make_shared<WholeSite>(devices)), platform(platform), name(std::move(name)) {
        Open();
    }
    void Open() {
        UserServiceParts parts;
        parts.transport = site;
        parts.secrets = secrets;
        parts.device_secrets = device_secrets;
        parts.folder = folder / "service";
        parts.platform = platform;
        parts.device_name = name;
        parts.inbox = inbox;
        parts.settings = settings;
        parts.address = "https://svc.test";
        parts.pace = 0.03;
        service = std::make_unique<UserService>(std::move(parts));
    }
    void SignIn() {
        service->page().SignIn([&](const std::string& page) { return site->account.Agree(page); });
        REQUIRE(service->page().state().phase == Phase::SignedIn);
    }
    DeviceLinkState devices() const { return service->devices().State(); }

    const std::shared_ptr<WholeSite> site;
    const Platform platform;
    const std::string name;
    const TemporaryFolder folder;
    const std::shared_ptr<MemoryStore> secrets = std::make_shared<MemoryStore>();
    const std::shared_ptr<MemoryDeviceSecretStore> device_secrets = std::make_shared<MemoryDeviceSecretStore>();
    const std::shared_ptr<TestInbox> inbox = std::make_shared<TestInbox>();
    const std::shared_ptr<TestSettings> settings = std::make_shared<TestSettings>(SettingValues{});
    std::unique_ptr<UserService> service;
};

void PairPrograms(Program& computer, Program& phone) {
    computer.service->ShowDevices();
    phone.service->ShowDevices();
    computer.service->devices().ShowCode();
    REQUIRE(computer.devices().pairing.kind == PairingKind::Showing);
    phone.service->devices().Scan(computer.devices().pairing.code);
    EVENTUALLY(computer.devices().pairing.kind == PairingKind::Asking);
    computer.service->devices().AllowPairing();
    EVENTUALLY(phone.devices().pairing.kind == PairingKind::Paired && computer.devices().pairing.kind == PairingKind::Paired);
    EVENTUALLY(!phone.devices().Recipients().empty() && !computer.devices().Recipients().empty());
}
} // namespace

TEST(user_service, NothingRunsBeforeAnybodySignsIn) {
    const auto devices = std::make_shared<ContractSite>();
    const Program program(devices, Platform::Linux, "书房的电脑");
    CHECK(!program.service->WasUsed());
    std::atomic<int> changes{0};
    program.service->Observe([&] { ++changes; });
    program.service->ShowAccount();
    program.service->ShowDevices();
    CHECK(program.service->page().state().loaded && program.service->page().state().phase == Phase::SignedOut);
    EVENTUALLY(changes > 0);
    Sleep(0.1);
    CHECK_MSG(devices->paths().empty(), "nothing was asked");
    CHECK_MSG(!program.service->WasUsed(), "and nothing was written");
}

/// Signing in is all the user does: the others list this machine from then on.
TEST(user_service, SigningInMakesItOneOfTheDevices) {
    const auto devices = std::make_shared<ContractSite>();
    Program program(devices, Platform::Windows, "办公室的电脑");
    program.SignIn();
    EVENTUALLY(devices->HasSeen("POST /api/account/device") && devices->HasSeen("GET /api/account/devices"));
    EVENTUALLY(program.devices().is_signed_in && program.devices().can_send);
    CHECK(program.service->WasUsed());

    // Out and in again at once is a new device: nothing of the old sign-in is used on.
    const auto before = program.device_secrets->Read();
    program.service->page().SignOut();
    CHECK(program.service->page().state().phase == Phase::SignedOut);
    CHECK_MSG(program.device_secrets->Read() != before, "the keys went with the sign-in");
    program.SignIn();
    EVENTUALLY(program.devices().is_signed_in && program.device_secrets->Read() && program.device_secrets->Read() != before);
    CHECK_EQ(devices->problems().size(), 0u);
}

TEST(user_service, TwoProgramsOfOneAccount) {
    const auto devices = std::make_shared<ContractSite>();
    Program computer(devices, Platform::Linux, "书房的电脑"), phone(devices, Platform::Android, "口袋里的手机");
    computer.SignIn();
    phone.SignIn();
    PairPrograms(computer, phone);
    phone.service->devices().Send("从手机来", phone.devices().Recipients()[0].id);
    EVENTUALLY(computer.inbox->texts() == std::vector<std::string>{"从手机来"});

    // The program starts again, and goes on without a page being opened.
    computer.service.reset();
    phone.service->devices().Send("它不在的时候", phone.devices().Recipients()[0].id);
    computer.Open();
    REQUIRE(computer.service->WasUsed());
    computer.service->Start();
    EVENTUALLY(computer.inbox->texts() == (std::vector<std::string>{"从手机来", "它不在的时候"}));
    for (const auto& problem : devices->problems()) CHECK_EQ(problem, "");
}

/// The connection hears it first, and the page that is open shows it.
TEST(user_service, WhatOneHalfHearsTheOtherShows) {
    const auto devices = std::make_shared<ContractSite>();
    Program computer(devices, Platform::Linux, "书房的电脑"), phone(devices, Platform::Android, "口袋里的手机");
    computer.SignIn();
    phone.SignIn();
    PairPrograms(computer, phone);
    // A membership that ends at the service takes sending with it.
    computer.site->account.Set([](auto& s) { s.membership = nullptr; });
    computer.service->page().Refresh();
    EVENTUALLY(!computer.devices().can_send);
    // The sign-in is ended from another device.
    computer.site->End();
    computer.service->devices().Refresh();
    EVENTUALLY(computer.service->page().state().phase == Phase::SignedOut);
    CHECK(computer.service->page().state().error && computer.service->page().state().error->IsDeviceRemoved());
    CHECK_MSG(computer.device_secrets->Read().has_value(), "the user did not sign out: the keys stay");
}

TEST(user_service, ClosingEndsWhatIsUnderWay) {
    const auto devices = std::make_shared<ContractSite>();
    Program program(devices, Platform::Linux, "书房的电脑");
    program.SignIn();
    // The follower is in the middle of asking.
    program.site->account.Set([](auto& s) { s.me_delay = 60; });
    auto asking = std::async(std::launch::async, [&] { program.service->ShowAccount(); program.service->page().Refresh(); });
    Sleep(0.05);
    const auto start = std::chrono::steady_clock::now();
    program.service->Close();
    program.service->Close();
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::duration<double>(2 * Patience()));
    program.site->account.Set([](auto& s) { s.me_delay = 0; });
}

/// Follows `checkMachine` of the macOS app.
TEST(user_service, ACopiedSignInIsNotUsed) {
    const auto site = std::make_shared<FakeSite>();
    const auto stored = std::make_shared<MemoryStore>();
    const auto account = [&](const Bytes& machine) { return std::make_shared<ServiceAccount>(std::make_shared<MachineBoundStore>(stored, machine), site); };
    const auto sign_in = [&](ServiceAccount& at) {
        const auto request = at.BeginSignIn("https://svc.test");
        return at.CompleteSignIn(request, site->Agree(request.url), "旧电脑");
    };
    const auto items = [&] {
        std::vector<std::optional<Bytes>> all;
        for (const char* key : {ServiceAccount::kCredentialsKey, ServiceAccount::kEndingKey, "site-host"}) all.push_back(stored->Read(key));
        return all;
    };
    // One from before this was written down belongs to the machine it is found on.
    const auto plain = std::make_shared<ServiceAccount>(stored, site);
    sign_in(*plain);
    CHECK(!stored->Read("site-host"));
    for (int time = 0; time < 2; ++time) CHECK(account("old")->Credentials().has_value());
    CHECK(stored->Read("site-host").has_value());
    // Which machine this is cannot be told: nothing is used, and nothing is lost.
    const auto before = items();
    const auto unsure = account("");
    CHECK(!unsure->Credentials() && !unsure->IsReadable());
    try {
        unsure->SignOut();
    } catch (const std::exception&) {
    }
    CHECK(items() == before);
    // On another machine. The first look comes from what would have asked the service with it.
    const auto copy = account("new");
    bool is_refused = false;
    try {
        copy->AccessToken();
    } catch (const ServiceError& error) {
        is_refused = error.IsUnauthorized();
    }
    CHECK(is_refused && !copy->Credentials() && copy->IsReadable());
    for (const auto& item : items()) CHECK(!item);
    CHECK_MSG(site->seen().refresh_calls == 0 && site->seen().revoked.empty(), "the service does not hear of it");
    // Signing in there works as anywhere, and signing out leaves nothing.
    sign_in(*copy);
    CHECK(stored->Read("site-host") == Base64Encode("new") && account("new")->Credentials().has_value());
    copy->SignOut();
    for (const auto& item : items()) CHECK(!item);
}

} // namespace xsime::service::testing
