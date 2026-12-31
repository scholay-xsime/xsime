// The account and the device put together, and a sign-in that knows its machine.
#include "../machine_store.hpp"
#include "../service_text.hpp"
#include "../user_service.hpp"
#include "whole_site.hpp"

namespace xsime::service::testing {
namespace {
using Phase = ServiceAccountState::Phase;
/// A program on one machine.
struct Program {
    explicit Program(const std::shared_ptr<ContractSite>& devices, Platform platform, std::string name)
        : site(std::make_shared<WholeSite>(devices)), platform(platform), name(std::move(name)) {
        Open();
    }
    void Open() {
        UserServiceParts parts;
        parts.transport = site;
        parts.secrets = store ? store : secrets;
        parts.device_secrets = device_store ? device_store : device_secrets;
        parts.folder = folder / "service";
        parts.platform = platform;
        parts.device_name = name;
        parts.inbox = inbox;
        parts.settings = settings;
        if (is_address_fixed) parts.address = "https://svc.test";
        parts.official = "https://svc.test"; // the stand-in plays the official service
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
    /// Off: the service is the one the user set, as in an app.
    bool is_address_fixed = true;
    /// In place of those two, from the next `Open`.
    std::shared_ptr<ServiceSecretStore> store;
    std::shared_ptr<DeviceSecretStore> device_store;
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

/// 服务器地址 is kept for the next start, and going there takes the device out of the account
/// it was in: its keys and what it knew of the other devices are gone.
TEST(user_service, TheUsersOwnServerIsKept) {
    const auto devices = std::make_shared<ContractSite>();
    Program program(devices, Platform::Linux, "书房的电脑");
    program.is_address_fixed = false;
    program.Open();
    CHECK_EQ(program.service->page().state().address, "https://svc.test");
    program.SignIn();
    EVENTUALLY(program.service->WasUsed());

    CHECK(!program.service->page().UseServer("http://own.example"));
    CHECK(program.service->page().state().phase == Phase::SignedIn);

    CHECK(program.service->page().UseServer("https://own.example:8443/"));
    CHECK(program.service->page().state().phase == Phase::SignedOut);
    CHECK_MSG(!program.devices().is_signed_in, "it is no device of the old account any more");
    CHECK(!program.secrets->Read("site-credentials"));
    program.Open();
    CHECK_EQ(program.service->page().state().address, "https://own.example:8443");
    CHECK(!program.service->page().IsOfficial());
    program.service->page().SignIn([&](const std::string& page) {
        CHECK(page.rfind("https://own.example:8443/account/authorize/?", 0) == 0);
        return program.site->account.Agree(page);
    });
    CHECK(program.service->page().state().phase == Phase::SignedIn);
    CHECK_MSG(!program.service->page().Membership(), "nobody is called a member on a server of their own");

    // Back to the official service: nothing is kept, and the next start is there again.
    CHECK(program.service->page().UseServer(""));
    CHECK(program.service->page().IsOfficial());
    program.Open();
    CHECK_EQ(program.service->page().state().address, "https://svc.test");
    CHECK(program.service->page().state().phase == Phase::SignedOut);

    // A fixed address (a test's practice service) wins over what was kept.
    CHECK(program.service->page().UseServer("https://own.example"));
    program.is_address_fixed = true;
    program.Open();
    CHECK_EQ(program.service->page().state().address, "https://svc.test");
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
    const int before = program.site->account.seen().me_started;
    program.site->account.Set([](auto& s) { s.me_delay = 60; });
    auto asking = std::async(std::launch::async, [&] { program.service->ShowAccount(); });
    // Whoever asks without a way to call it off, before and after.
    auto refreshing = std::async(std::launch::async, [&] { program.service->account().RefreshAccount(); });
    EVENTUALLY(program.site->account.seen().me_started > before);
    const auto start = std::chrono::steady_clock::now();
    program.service->Close();
    program.service->Close();
    asking.wait();
    bool is_called_off = false;
    try {
        refreshing.get();
    } catch (const CancelledError&) {
        is_called_off = true;
    }
    CHECK(is_called_off);
    program.service->page().Refresh();
    CHECK(!program.service->page().state().error);
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::duration<double>(2 * Patience()));
    program.site->account.Set([](auto& s) { s.me_delay = 0; });
}

/// Items that were there when it was sealed do not open any more. Nobody can say why.
class SealedStore final : public ServiceSecretStore {
  public:
    explicit SealedStore(std::set<std::string> sealed) : sealed_(std::move(sealed)) {}
    std::optional<Bytes> Read(const std::string& key) override {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (sealed_.count(key) != 0) throw SystemError("Store", 1);
        return base_.Read(key);
    }
    void Write(const std::string& key, const Bytes& data) override {
        const std::lock_guard<std::mutex> lock(mutex_);
        base_.Write(key, data);
        sealed_.erase(key);
    }
    void Delete(const std::string& key) override {
        const std::lock_guard<std::mutex> lock(mutex_);
        base_.Delete(key);
        sealed_.erase(key);
    }

    /// Something that was there before.
    void Put(const std::string& key, const Bytes& data) { base_.Write(key, data); }

  private:
    std::mutex mutex_;
    std::set<std::string> sealed_;
    MemoryStore base_;
};

/// The user is not locked out by an old sign-in that does not open: a new one takes its place.
TEST(user_service, ASignInThatDoesNotOpenIsReplaced) {
    const auto site = std::make_shared<FakeSite>();
    const auto stored = std::make_shared<SealedStore>(std::set<std::string>{ServiceAccount::kCredentialsKey, "site-host"});
    const auto account = std::make_shared<ServiceAccount>(std::make_shared<MachineBoundStore>(stored, "here"), site);
    ServiceAccountModel page(account, "https://svc.test", "电脑");
    page.Load();
    CHECK(!page.state().loaded && page.state().error == ServiceError::StoreLocked());
    CHECK_MSG(!account->IsReadable(), "looking changes nothing");
    page.SignIn([&](const std::string& address) { return site->Agree(address); });
    CHECK(page.state().phase == Phase::SignedIn && page.state().loaded && !page.state().error);
    CHECK(stored->Read("site-host") == Base64Encode("here") && account->Credentials().has_value());
    // Which machine this is has to be known all the same.
    const auto unsure = std::make_shared<ServiceAccount>(std::make_shared<MachineBoundStore>(stored, ""), site);
    ServiceAccountModel other(unsure, "https://svc.test", "电脑");
    other.SignIn([&](const std::string& address) { return site->Agree(address); });
    CHECK(other.state().phase == Phase::SignedOut && other.state().error && account->Credentials().has_value());
}

namespace {
/// A keyring that is locked, and whose question for the password the user closes each time.
struct Keyring {
    std::atomic<bool> is_locked{false}, may_ask{true};
    std::atomic<int> questions{0};
    void Open() {
        if (!is_locked) return;
        if (may_ask.exchange(false)) ++questions;
        throw StoreLockedError("Keyring: locked", 2);
    }
};
class KeyringStore final : public ServiceSecretStore {
  public:
    KeyringStore(std::shared_ptr<Keyring> keyring, std::shared_ptr<ServiceSecretStore> base) : keyring_(std::move(keyring)), base_(std::move(base)) {}
    std::optional<Bytes> Read(const std::string& key) override { return keyring_->Open(), base_->Read(key); }
    void Write(const std::string& key, const Bytes& data) override { keyring_->Open(), base_->Write(key, data); }
    void Delete(const std::string& key) override { keyring_->Open(), base_->Delete(key); }
    void AskAgain() override { keyring_->may_ask = true; }

  private:
    const std::shared_ptr<Keyring> keyring_;
    const std::shared_ptr<ServiceSecretStore> base_;
};
/// The keys of the device: the system may refuse to decrypt them, want a password, or not get at
/// them at all, as while another program has the file.
class KeysStore final : public DeviceSecretStore {
  public:
    explicit KeysStore(std::shared_ptr<DeviceSecretStore> base) : base_(std::move(base)) {}
    std::atomic<bool> is_sealed{false}, is_locked{false}, is_busy{false};
    std::optional<Bytes> Read() override {
        if (is_busy) throw SystemError("Keys", 32);
        if (is_locked) throw StoreLockedError("Keys", 2);
        if (is_sealed) throw SealedError("Keys", 1);
        return base_->Read();
    }
    void Write(const Bytes& data) override {
        base_->Write(data);
        is_sealed = false;
    }
    void Delete() override {
        base_->Delete();
        is_sealed = false;
    }

  private:
    const std::shared_ptr<DeviceSecretStore> base_;
};
} // namespace

/// The question comes once for each thing the user does, and never by itself. What is said is a
/// sentence, not the system's words.
TEST(user_service, TheUserIsAskedForThePasswordAgain) {
    const auto devices = std::make_shared<ContractSite>();
    Program program(devices, Platform::Linux, "书房的电脑");
    const auto keyring = std::make_shared<Keyring>();
    program.store = std::make_shared<MachineBoundStore>(std::make_shared<KeyringStore>(keyring, program.secrets), "here");
    program.Open();
    program.SignIn();
    EVENTUALLY(program.devices().is_signed_in && program.device_secrets->Read());
    // The program starts again, and the keyring is locked.
    program.service.reset();
    keyring->is_locked = true;
    program.Open();
    auto& page = program.service->page();
    program.service->Start();
    page.Load();
    CHECK_EQ(keyring->questions.load(), 1);
    const auto says = [&](const char* where) {
        REQUIRE(page.state().error);
        CHECK_MSG(page.state().error->IsStoreLocked(), where);
        CHECK_EQ(service_text::Message(*page.state().error, true), "登录信息暂时读不出来，请稍后再试，或重新登录。");
    };
    says("at the start");
    page.Load();
    program.service->devices().Refresh();
    CHECK_EQ_MSG(keyring->questions.load(), 1, "nobody did anything");
    program.service->ShowAccount();
    CHECK_EQ_MSG(keyring->questions.load(), 2, "a page was opened");
    says("the page");
    page.SignOut();
    CHECK_EQ(keyring->questions.load(), 3);
    says("signing out");
    keyring->is_locked = false;
    program.service->ShowAccount();
    CHECK(page.state().phase == Phase::SignedIn && !page.state().error);
    // It is locked again while the page is open.
    keyring->is_locked = true;
    CHECK(!page.ForgetConversations());
    CHECK_EQ(keyring->questions.load(), 4);
    says("deleting the conversations");
    CHECK(page.state().phase == Phase::SignedIn);
    page.SignIn([&](const std::string& address) { return program.site->account.Agree(address); });
    CHECK_EQ_MSG(keyring->questions.load(), 5, "once, although it is read and written");
    says("signing in");
    keyring->is_locked = false;
    program.SignIn();
    page.SignOut();
    CHECK(page.state().phase == Phase::SignedOut && !page.state().error);
}

/// The keys of the device were lost together with the sign-in: a new sign-in is enough to go on.
TEST(user_service, KeysThatWereLostWithTheSignInAreMadeAnew) {
    const auto devices = std::make_shared<ContractSite>();
    Program program(devices, Platform::Windows, "办公室的电脑");
    program.SignIn();
    EVENTUALLY(program.devices().is_signed_in && program.device_secrets->Read());
    const auto keys = std::make_shared<KeysStore>(program.device_secrets);
    program.device_store = keys;
    // Starts again, with a sign-in that opens or not, and with keys that have some trouble.
    const auto restart = [&](std::set<std::string> sealed, std::atomic<bool>* trouble = nullptr) {
        // The follower may still be writing, and keys that are written open again.
        program.service.reset();
        for (auto* one : {&keys->is_sealed, &keys->is_locked, &keys->is_busy}) *one = one == trouble;
        const auto stored = std::make_shared<SealedStore>(std::move(sealed));
        if (const auto credentials = program.secrets->Read(ServiceAccount::kCredentialsKey)) stored->Put(ServiceAccount::kCredentialsKey, *credentials);
        program.store = stored;
        program.Open();
        program.service->ShowDevices();
    };
    const auto is_well = [&] { return program.devices().is_signed_in && !program.devices().problem && program.device_secrets->Read().has_value(); };
    const auto identity = [&] {
        const auto data = program.device_secrets->Read();
        REQUIRE(data.has_value());
        return DeviceVault::Decode(*data).Identity().id();
    };
    const auto first = identity();

    // The keys do not open, but nothing is wrong with the sign-in: that is no reason to lose them.
    restart({}, &keys->is_sealed);
    program.SignIn();
    Sleep(0.1);
    CHECK(keys->is_sealed && identity() == first);

    // They open: a new sign-in leaves them alone.
    restart({ServiceAccount::kCredentialsKey});
    program.SignIn();
    EVENTUALLY(is_well());
    CHECK(identity() == first);

    // They want a password, or cannot be read at all: nobody can say that they are lost.
    for (auto* trouble : {&keys->is_locked, &keys->is_busy}) {
        restart({ServiceAccount::kCredentialsKey}, trouble);
        program.SignIn();
        EVENTUALLY(program.devices().is_signed_in && program.devices().problem);
        program.service->devices().Refresh();
        CHECK(identity() == first);
        // And they are not.
        *trouble = false;
        EVENTUALLY(is_well());
        CHECK(identity() == first);
    }

    // Neither opens. Looking changes nothing.
    restart({ServiceAccount::kCredentialsKey}, &keys->is_sealed);
    program.service->devices().Refresh();
    CHECK(program.service->page().state().error && program.service->page().state().error->IsStoreLocked());
    CHECK(keys->is_sealed && identity() == first);
    program.SignIn();
    EVENTUALLY(is_well());
    CHECK(!keys->is_sealed && identity() != first);

    // That was for once. When they are lost later, the user has not said anything yet.
    const auto second = identity();
    EVENTUALLY(!program.service->account().Credentials()->has_replaced_unreadable);
    program.service.reset();
    keys->is_sealed = true;
    program.Open();
    program.service->ShowDevices();
    program.service->devices().Refresh();
    CHECK(program.devices().problem);
    CHECK(keys->is_sealed && identity() == second);
}

/// The keys cannot be looked at when the user signs in, and the program ends. It is made up for.
TEST(user_service, LostKeysAreLookedForAgainAfterARestart) {
    const auto devices = std::make_shared<ContractSite>();
    Program program(devices, Platform::Windows, "办公室的电脑");
    program.SignIn();
    EVENTUALLY(program.devices().is_signed_in && program.device_secrets->Read());
    program.service.reset();
    const auto before = program.device_secrets->Read();
    const auto keys = std::make_shared<KeysStore>(program.device_secrets);
    keys->is_sealed = keys->is_busy = true;
    program.device_store = keys;
    program.store = std::make_shared<SealedStore>(std::set<std::string>{ServiceAccount::kCredentialsKey});
    program.Open();
    program.SignIn();
    EVENTUALLY(program.devices().problem.has_value());
    CHECK(keys->is_sealed && program.device_secrets->Read() == before);
    // New tokens do not wipe the note.
    program.service->account().CheckSession();
    CHECK(program.service->account().Credentials()->has_replaced_unreadable);
    program.service.reset();
    keys->is_busy = false;
    CHECK(keys->is_sealed);
    program.Open();
    program.service->ShowDevices();
    EVENTUALLY(program.devices().is_signed_in && !program.devices().problem && !keys->is_sealed && program.device_secrets->Read().has_value());
    CHECK(program.device_secrets->Read() != before);
    EVENTUALLY(!program.service->account().Credentials()->has_replaced_unreadable);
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
