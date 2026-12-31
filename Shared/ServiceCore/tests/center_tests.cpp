// The devices and the service's own code: the Center's `rssd/local-site/serve.cjs --client
// xsime=xsime://sign-in`, whose address is in XSIME_E2E_URL. Without an address only the stand-in
// is held to the rules. Tests that run at the same time each need a service of their own: they
// count what it lets through. Follows `DeviceCenterTests` of RimesCore.
#include "../adapters/platform.hpp"
#include "../site_cloud.hpp"
#include "../user_service.hpp"
#include "link_fakes.hpp"
#include "practice_pages.hpp"

namespace xsime::service::testing {
namespace {
constexpr double kPace = 0.5, kDay = 86'400;
const CancelToken kNever;

std::string PracticeAddress() {
    const std::string address = Environment("XSIME_E2E_URL");
    if (address.empty()) throw Skipped{"XSIME_E2E_URL is not set"};
    return address;
}
/// A server of the user's own (`server/` of this repository, started with XSIME_PRACTICE=on) is
/// held to the same rules. It has no 犀术AI and no membership to show: XSIME_E2E_OWN=1 says that
/// the address is one, and the account's page is then checked as the app shows it there.
bool IsOwnServer() { return !Environment("XSIME_E2E_OWN").empty(); }
std::shared_ptr<Transport> SystemTransport() {
    static const auto transport = platform::MakeTransport();
    return transport;
}

/// What a stream says, and how it ends.
class Events {
  public:
    explicit Events(std::shared_ptr<DeviceCloud> cloud)
        : cloud_(std::move(cloud)), work_(Meanwhile([this] {
              std::optional<CloudError> failure;
              try {
                  cloud_->Events(
                      [this](CloudEvent event) {
                          const std::lock_guard<std::mutex> lock(mutex_);
                          said_.push_back(event);
                          return true;
                      },
                      source_.token());
              } catch (const CloudError& error) {
                  failure = error;
              } catch (const CancelledError&) {
              }
              const std::lock_guard<std::mutex> lock(mutex_);
              is_over_ = true;
              failure_ = failure;
          })) {}
    ~Events() { source_.Cancel(); }
    std::vector<CloudEvent> all() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return said_;
    }
    bool Has(CloudEvent event) const {
        const auto said = all();
        return std::find(said.begin(), said.end(), event) != said.end();
    }
    bool IsOver() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return is_over_;
    }
    std::optional<ErrorKind> error() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return failure_ ? std::optional(failure_->kind) : std::nullopt;
    }

  private:
    const std::shared_ptr<DeviceCloud> cloud_;
    mutable std::mutex mutex_;
    std::vector<CloudEvent> said_;
    bool is_over_ = false;
    std::optional<CloudError> failure_;
    CancelSource source_;
    std::future<void> work_;
};

struct Rules {
    /// Starts one more sign-in to the same account.
    std::function<std::shared_ptr<DeviceCloud>()> sign_in;
    std::function<void(bool)> set_member;
    std::function<void()> end_sign_ins, forget_counts;
};

/// The error `work` ends with, in words.
std::string Said(const std::function<void()>& work) {
    try {
        work();
    } catch (const CloudError& error) {
        return std::to_string(static_cast<int>(error.kind)) + " " + error.code + " " + std::to_string(error.sequence);
    }
    return "nothing";
}
std::string Said(const CloudError& error) {
    return Said([&] { throw error; });
}

/// What all the other tests take for granted about the service.
void CheckRules(const Rules& rules) {
    const auto expect = [](const CloudError& expected, const char* what, const std::function<void()>& work) { CHECK_EQ_MSG(Said(work), Said(expected), what); };
    const auto passes = [](const char* what, const std::function<void()>& work) { CHECK_EQ_MSG(Said(work), "nothing", what); };
    const auto record = [](const DeviceIdentity& identity, std::uint64_t sequence, const char* name = "测试") { return DeviceRecord(identity, Platform::MacOs, name, sequence).signed_bytes(); };
    const auto number = [] { return TheCrypto().Random(16); };
    const auto one = rules.sign_in(), two = rules.sign_in();
    const DeviceIdentity a = DeviceIdentity::Create(), b = DeviceIdentity::Create();
    const double week = Now() + 7 * kDay;
    const auto read = [](DeviceCloud& cloud, std::optional<std::string> after = std::nullopt) { return cloud.Inbox(after, kNever); };
    const auto receipts_of = [](const CloudInbox& page) {
        std::vector<std::string> all;
        for (const auto& item : page.items) all.push_back(item.receipt);
        return all;
    };
    const auto bytes_of = [](const CloudInbox& page) {
        std::vector<Bytes> all;
        for (const auto& item : page.items) all.push_back(item.bytes);
        return all;
    };
    rules.set_member(true);

    // Devices.
    expect(CloudError(ErrorKind::NotRegistered), "nobody knows whose inbox it is", [&] { read(*one); });
    expect(CloudError(ErrorKind::NotRegistered), "nor who sends", [&] { one->Send("\1", number(), b.id(), week, kNever); });
    expect(CloudError::Other("account_device_invalid"), "no record", [&] { one->Register("\1", kNever); });
    const auto first = record(a, 1);
    one->Register(first, kNever);
    one->Register(first, kNever);
    expect(CloudError::StaleRecord(1), "changed under the same number", [&] { one->Register(record(a, 1, "改过"), kNever); });
    const auto renewed = record(a, 2, "改过"), other = record(b, 1);
    one->Register(renewed, kNever);
    expect(CloudError(ErrorKind::DeviceBound), "a second device on one sign-in", [&] { one->Register(other, kNever); });
    two->Register(other, kNever);
    const auto list = one->Devices(kNever);
    CHECK(!list.account.empty());
    std::set<Bytes> records, current;
    for (const auto& device : list.devices) {
        records.insert(device.record);
        if (device.is_current) current.insert(device.record);
    }
    CHECK_MSG(records.count(renewed) == 1 && records.count(other) == 1, "each record as it was signed");
    CHECK(current == std::set<Bytes>{renewed});

    // The relay.
    const auto id = number();
    expect(CloudError(ErrorKind::UnknownRecipient), "a stranger", [&] { one->Send("\1", id, DeviceIdentity::Create().id(), week, kNever); });
    expect(CloudError(ErrorKind::Expired), "over before it is sent", [&] { one->Send("\1", id, b.id(), Now() - 60, kNever); });
    one->Send("\1", id, b.id(), week, kNever);
    one->Send("\2", id, b.id(), week, kNever);
    one->Send("\3", number(), b.id(), std::nullopt, kNever);
    one->Send("\4", number(), b.id(), week + 30 * kDay, kNever);
    auto page = read(*two);
    CHECK_MSG(bytes_of(page) == (std::vector<Bytes>{"\1", "\3", "\4"}), "one number is one envelope, in the order they came");
    CHECK(!page.more);
    const auto receipts = receipts_of(page);
    REQUIRE(receipts.size() == 3);
    CHECK(receipts_of(read(*two, receipts[1])) == std::vector<std::string>{receipts[2]});
    passes("somebody else's receipts", [&] { one->Acknowledge(receipts, kNever); });
    two->Acknowledge(receipts, kNever);
    passes("acknowledged twice", [&] { two->Acknowledge(receipts, kNever); });
    CHECK(read(*two).items.empty());
    one->Send("\5", id, b.id(), week, kNever);
    page = read(*two);
    CHECK_MSG(bytes_of(page) == std::vector<Bytes>{"\5"}, "a number is free again once its envelope was fetched");
    two->Acknowledge(receipts_of(page), kNever);

    passes("the largest", [&] { one->Send(Bytes(98'304, '\1'), number(), b.id(), week, kNever); });
    expect(CloudError(ErrorKind::TooLarge), "one byte more", [&] { one->Send(Bytes(98'305, '\1'), number(), b.id(), week, kNever); });
    rules.set_member(false);
    expect(CloudError(ErrorKind::Membership), "sending is for members", [&] { one->Send("\1", number(), b.id(), week, kNever); });
    page = read(*two);
    CHECK_MSG(page.items.size() == 1 && page.items[0].bytes.size() == 98'304, "receiving is not");
    two->Acknowledge(receipts_of(page), kNever);
    rules.set_member(true);

    Bytes sent;
    for (int count = 0; count < 200; ++count) {
        if (count % 50 == 0) rules.forget_counts();
        sent.push_back(static_cast<char>(count));
        one->Send(Bytes(1, static_cast<char>(count)), number(), b.id(), week, kNever);
    }
    expect(CloudError(ErrorKind::RecipientFull), "two hundred are waiting", [&] { one->Send("\1", number(), b.id(), week, kNever); });
    Bytes got;
    std::optional<std::string> last;
    do {
        page = read(*two, last);
        CHECK(page.items.size() <= 50);
        for (const auto& item : page.items) got += item.bytes;
        last = page.items.empty() ? std::nullopt : std::optional(page.items.back().receipt);
    } while (page.more && last);
    CHECK_MSG(got == sent, "page after page, every one once");

    // Storage.
    const std::string settings = settings_object::kSettingsClass, name = settings_object::kSettingsObject;
    const auto look = [&](DeviceCloud& cloud) { return cloud.Object(settings, name, kNever); };
    const auto is = [](const CloudObject& object, std::int64_t epoch, std::uint64_t version, const std::optional<Bytes>& bytes) {
        return object.epoch == epoch && object.version == version && object.bytes == bytes;
    };
    const auto empty = look(*one);
    CHECK(is(empty, empty.epoch, 0, std::nullopt));
    auto written = one->Write("\1", settings, name, empty, kNever);
    CHECK(!written.conflict && written.version == 1);
    written = two->Write("\2", settings, name, empty, kNever);
    CHECK(written.conflict && is(*written.conflict, empty.epoch, 1, "\1"));
    written = two->Write("\2", settings, name, look(*two), kNever);
    CHECK(!written.conflict && written.version == 2);
    rules.set_member(false);
    auto object = look(*one);
    CHECK_MSG(is(object, empty.epoch, 2, "\2"), "reading is for everybody");
    expect(CloudError(ErrorKind::Membership), "writing is for members", [&] { one->Write("\3", settings, name, object, kNever); });
    one->Clear(empty.epoch, kNever);
    rules.set_member(true);
    expect(CloudError(ErrorKind::EpochChanged), "emptied since", [&] { two->Write("\3", settings, name, object, kNever); });
    expect(CloudError(ErrorKind::EpochChanged), "emptied twice by mistake", [&] { two->Clear(empty.epoch, kNever); });
    object = look(*two);
    CHECK(is(object, empty.epoch + 1, 0, std::nullopt));

    // The stream. One for a sign-in: the second ends the first.
    const Events events(two);
    EVENTUALLY(!events.all().empty() && events.all()[0] == CloudEvent::Ready);
    rules.forget_counts();
    one->Write("\4", settings, name, object, kNever);
    EVENTUALLY(events.Has(CloudEvent::Storage));
    one->Register(record(a, 3), kNever);
    EVENTUALLY(events.Has(CloudEvent::Devices));
    for (page = read(*two); !page.items.empty(); page = read(*two)) two->Acknowledge(receipts_of(page), kNever);
    one->Send("\6", number(), b.id(), week, kNever);
    EVENTUALLY(events.Has(CloudEvent::Relay));
    const Events second(two);
    EVENTUALLY(events.IsOver() && events.all().back() == CloudEvent::Replaced);
    CHECK(!events.error());

    // Removing ends the sign-in, for good as far as these keys go.
    one->Remove(b.id(), kNever);
    EVENTUALLY(second.error() == ErrorKind::SignedOut);
    expect(CloudError(ErrorKind::SignedOut), "its sign-in is over", [&] { read(*two); });
    passes("removed twice", [&] { one->Remove(b.id(), kNever); });
    const auto again = rules.sign_in();
    expect(CloudError(ErrorKind::DeviceRemoved), "the same keys", [&] { again->Register(record(b, 2), kNever); });
    passes("new ones", [&] { again->Register(record(DeviceIdentity::Create(), 1), kNever); });

    // So does the service, for everybody.
    const Events third(again);
    EVENTUALLY(!third.all().empty());
    rules.end_sign_ins();
    EVENTUALLY(third.error() == ErrorKind::SignedOut);
    expect(CloudError(ErrorKind::SignedOut), "all sign-ins are over", [&] { read(*one); });
}

/// A device signed in as the app does it. Its account and its keys go by one clock.
struct CenterDevice {
    CenterDevice(PracticePages& pages, Platform platform, const std::string& name, const SettingValues& settings = {})
        : clock(std::make_shared<TestClock>()), account(std::make_shared<ServiceAccount>(std::make_shared<MemoryStore>(), SystemTransport(), Options(clock))),
          device(std::make_shared<TestConnection>(std::make_shared<SiteDeviceCloud>(account, [clock = clock] { return clock->now(); })), platform, name, settings, std::nullopt, kPace, clock) {
        SignIn(pages);
    }
    static ServiceAccountOptions Options(const std::shared_ptr<TestClock>& clock) {
        ServiceAccountOptions options;
        options.now = [clock] { return clock->now(); };
        return options;
    }
    void SignIn(PracticePages& pages) const {
        const auto request = account->BeginSignIn(pages.address());
        account->CompleteSignIn(request, pages.Agree(request.url), device.name);
        device.link->AccountChanged();
        device.link->LoadDevices();
    }
    bool IsUpToDate() const { return device.sync() == SyncKind::UpToDate; }
    bool SetTo(const std::string& name, bool value) const { return (*device.settings)[name] == SettingValue::Flag(value); }
    void Change(const std::string& name, bool value) const {
        device.settings->Set(name, SettingValue::Flag(value));
        device.link->SettingsChanged();
    }

    const std::shared_ptr<TestClock> clock;
    const std::shared_ptr<ServiceAccount> account;
    const TestDevice device;
};

void SetMember(PracticePages& pages, bool is_member, std::initializer_list<const CenterDevice*> devices) {
    pages.SetMember(is_member);
    for (const auto* one : devices) {
        one->account->RefreshAccount();
        one->device.link->Refresh();
        const auto state = one->device.State();
        CHECK(state.can_send == is_member && state.can_sync == is_member);
    }
}

struct PairedMembers {
    explicit PairedMembers(const SettingValues& mac_settings = {}) : pages(PracticeAddress()), m(pages, Platform::Linux, "测试电脑", mac_settings), p(pages, Platform::Android, "测试手机") {
        mac.link->LoadDevices();
        const auto unpaired = mac.State().unpaired;
        CHECK_MSG(unpaired.size() == 1 && unpaired[0].name == "测试手机", "in the list, and not trusted");
        SetMember(pages, true, {&m, &p});
        Pair(mac, phone);
    }
    PracticePages pages;
    const CenterDevice m, p;
    const TestDevice& mac = m.device;
    const TestDevice& phone = p.device;
};

/// One more phone, paired with the computer.
struct AnotherPhone : CenterDevice {
    AnotherPhone(PairedMembers& d, const std::string& name) : CenterDevice(d.pages, Platform::Android, name) {
        account->RefreshAccount();
        device.link->Refresh();
        Pair(d.mac, device);
    }
};

std::vector<std::string> Numbered(int count) {
    std::vector<std::string> texts;
    for (int number = 1; number <= count; ++number) texts.push_back("第 " + std::to_string(number) + " 条");
    return texts;
}
std::vector<std::string> After(const TestInbox& inbox, std::size_t had) {
    const auto all = inbox.texts();
    return {all.begin() + static_cast<std::ptrdiff_t>(std::min(had, all.size())), all.end()};
}
std::string Repeated(const std::string& text, std::size_t times) {
    std::string out;
    while (times-- > 0) out += text;
    return out;
}
bool AllAre(const TestDevice& device, TransferState state) {
    const auto all = device.transfers();
    return !all.empty() && std::all_of(all.begin(), all.end(), [&](TransferState one) { return one == state; });
}
const std::string kWidth = synced_settings::Habit("wubi86", "full_shape"), kPunctuation = synced_settings::Habit("wubi86", "ascii_punct");
} // namespace

TEST(center, TheRulesOfTheStandIn) {
    const auto cloud = std::make_shared<MemoryDeviceCloud>();
    CheckRules({[&] { return cloud->SignIn(); }, [&](bool is_member) { cloud->SetMember(is_member); }, [&] { cloud->EndSignIns(); }, [] {}});

    // Nothing waits for longer than a week, whatever its sender says.
    const auto fresh = std::make_shared<MemoryDeviceCloud>();
    const auto one = fresh->SignIn();
    const DeviceIdentity me = DeviceIdentity::Create();
    const double now = Now();
    one->Register(DeviceRecord(me, Platform::MacOs, "测试", 1).signed_bytes(), kNever);
    for (const std::optional<double> end : {std::optional<double>(), std::optional(now + 30 * kDay), std::optional(now + kDay)}) one->Send("\1", TheCrypto().Random(16), me.id(), end, kNever);
    for (const auto& [days, left] : std::vector<std::pair<int, std::size_t>>{{0, 3}, {2, 2}, {8, 0}}) {
        fresh->SetClock(days * kDay);
        CHECK_EQ_MSG(one->Inbox(std::nullopt, kNever).items.size(), left, std::to_string(days));
    }
}

TEST(center, TheRulesOfTheService) {
    PracticePages pages(PracticeAddress());
    const auto sign_in = [&]() -> std::shared_ptr<DeviceCloud> {
        const auto account = std::make_shared<ServiceAccount>(std::make_shared<MemoryStore>(), SystemTransport());
        const auto request = account->BeginSignIn(pages.address());
        account->CompleteSignIn(request, pages.Agree(request.url), "C++ test");
        return std::make_shared<SiteDeviceCloud>(account);
    };
    // The stand-in has no such limit: too many questions are something to wait for.
    const auto one = sign_in();
    one->Register(DeviceRecord(DeviceIdentity::Create(), Platform::Ios, "测试", 1).signed_bytes(), kNever);
    std::string refusal = "nothing";
    for (int count = 0; count < 130 && refusal == "nothing"; ++count) refusal = Said([&] { one->Inbox(std::nullopt, kNever); });
    CHECK_EQ(refusal, Said(CloudError(ErrorKind::Busy)));
    pages.ForgetCounts();
    CheckRules({sign_in, [&](bool is_member) { pages.SetMember(is_member); }, [&] { pages.EndSignIns(); }, [&] { pages.ForgetCounts(); }});
}

/// Every day: each hears from the service at once, and nobody has to ask for anything.
TEST(center, TextsArriveByThemselves) {
    PairedMembers d;
    for (const auto* device : {&d.mac, &d.phone}) {
        device->link->Start();
        EVENTUALLY(device->connection->streams() == 1);
    }
    // As long as a text and its title may be.
    const std::string long_text = Repeated("🙂", DeviceMessage::kMaximumTextBytes / 4);
    d.phone.link->Send(long_text, d.mac.Id(), Repeated("题", DeviceMessage::kMaximumTitleBytes / 3));
    EVENTUALLY(d.mac.inbox->texts() == std::vector<std::string>{long_text});
    EVENTUALLY(d.phone.transfers() == std::vector<TransferState>{TransferState::Delivered});

    // An hour later the token has to be replaced. The stream stays.
    const auto before = d.p.account->Credentials()->access_token;
    Pass(3'590, {&d.mac, &d.phone});
    d.mac.link->Send("一小时以后", d.phone.Id());
    EVENTUALLY(d.phone.inbox->texts() == std::vector<std::string>{"一小时以后"});
    d.phone.link->Send("换过令牌", d.mac.Id());
    EVENTUALLY(d.mac.inbox->texts().back() == "换过令牌");
    CHECK(before != d.p.account->Credentials()->access_token);
    CHECK(d.mac.connection->streams() == 1 && d.phone.connection->streams() == 1);

    // What was sent while the computer was off, in order, over more than one page.
    d.mac.link->Stop();
    d.pages.ForgetCounts();
    const auto texts = Numbered(55);
    const auto had = d.mac.inbox->texts().size();
    for (const auto& text : texts) d.phone.link->Send(text, d.mac.Id());
    d.pages.ForgetCounts();
    d.mac.link->Start();
    EVENTUALLY_WITHIN(20, After(*d.mac.inbox, had) == texts);
    EVENTUALLY_WITHIN(20, AllAre(d.phone, TransferState::Delivered));
    CHECK(!d.mac.State().problem && !d.phone.State().problem);
}

/// More than the service takes in a minute, while the computer is off. The rest waits, and goes
/// out by itself.
TEST(center, MoreThanTheServiceTakesAtOnce) {
    PairedMembers d;
    d.phone.link->Start();
    auto texts = Numbered(70);
    for (const auto& text : texts) d.phone.link->Send(text, d.mac.Id());
    const auto states = d.phone.transfers();
    CHECK_MSG(std::count(states.begin(), states.end(), TransferState::Waiting) > 0, "nothing had to wait");
    CHECK_EQ(std::count(states.begin(), states.end(), TransferState::Failed), 0);
    const auto eventually_all = [&](TransferState state) {
        EVENTUALLY_WITHIN(60, (d.pages.ForgetCounts(), Sleep(1), AllAre(d.phone, state)));
    };
    eventually_all(TransferState::Sent);
    d.mac.link->Start();
    eventually_all(TransferState::Delivered);
    auto received = d.mac.inbox->texts();
    std::sort(received.begin(), received.end());
    std::sort(texts.begin(), texts.end());
    CHECK_MSG(received == texts, "each of them once");
}

/// The service loses the receipt. The phone asks again, the computer says it again, and has the
/// text once.
TEST(center, ALostReceipt) {
    PairedMembers d;
    d.phone.link->Send("只收一次", d.mac.Id());
    d.mac.link->Refresh();
    const auto lost = d.phone.connection->base->Inbox(std::nullopt, kNever);
    REQUIRE(lost.items.size() == 1);
    d.phone.connection->base->Acknowledge({lost.items[0].receipt}, kNever);
    d.phone.link->Refresh();
    CHECK(d.phone.transfers() == std::vector<TransferState>{TransferState::Sent});
    // The computer answers for the same text once an hour.
    Pass(3'700, {&d.mac, &d.phone});
    d.phone.link->Refresh();
    d.mac.link->Refresh();
    d.phone.link->Refresh();
    CHECK(d.phone.transfers() == std::vector<TransferState>{TransferState::Delivered});
    CHECK(d.mac.inbox->texts() == std::vector<std::string>{"只收一次"});
}

/// What does not fit the computer's clock stays at the service and hides nothing behind it, not
/// even on the next page. Once the clock is right it is taken in.
TEST(center, ATimeThatDoesNotFit) {
    PairedMembers d;
    const auto texts = Numbered(55);
    const AnotherPhone other(d, "时间也不对的手机");
    for (const double offset : {-3'600.0, 30 * kDay}) {
        const auto had = d.mac.inbox->texts().size();
        d.pages.ForgetCounts();
        // A clock that ran days ahead clears what the computer remembers of earlier envelopes, and
        // it then cannot tell whether it has seen one that ends no later than the last of those
        // (the `floor` of docs/protocols/envelope.md). Times are whole seconds, so texts written in
        // the very second of the round before would be turned down as uncertain. A quick service
        // gets here within that second.
        Sleep(1.1);
        for (const auto& text : texts) d.phone.link->Send(text, d.mac.Id());
        d.pages.ForgetCounts();
        // One that fits: its writer's clock is as wrong.
        d.mac.clock->SetOffset(offset);
        other.clock->SetOffset(offset);
        other.device.link->Send("排在后面", d.mac.Id());
        d.mac.link->Refresh();
        CHECK(After(*d.mac.inbox, had) == std::vector<std::string>{"排在后面"});
        CHECK(d.mac.problem() == ProblemKind::Clock);
        d.mac.clock->SetOffset(0);
        other.clock->SetOffset(0);
        d.mac.link->Refresh();
        CHECK(After(*d.mac.inbox, had + 1) == texts);
        CHECK(!d.mac.problem());
        d.phone.link->Refresh();
        CHECK(AllAre(d.phone, TransferState::Delivered));
    }
}

/// The other way round: the clock of the one that sends is days behind.
TEST(center, AClockThatIsDaysBehind) {
    PairedMembers d;
    const auto gone = DeviceIdentity::Create().id();
    d.phone.clock->SetOffset(-8 * kDay);
    const auto refused = d.phone.link->Send("时间慢了八天", d.mac.Id());
    CHECK(refused.state == TransferState::Failed && refused.failure && *refused.failure == TransferFailure::ClockBehind);
    d.phone.link->Remove(gone);
    CHECK(d.phone.problem() == ProblemKind::ClockBehind);
    d.phone.clock->SetOffset(0);
    d.phone.link->Send("时间对了", d.mac.Id());
    d.phone.link->Refresh();
    CHECK(!d.phone.problem());
    d.mac.link->Refresh();
    CHECK(d.mac.inbox->texts() == std::vector<std::string>{"时间对了"});
    CHECK(d.mac.Vault().removed() == std::vector<DeviceId>{gone});

    // Pairing says so on both, however far the clocks are apart.
    const CenterDevice other(d.pages, Platform::Android, "时间不对的手机");
    other.account->RefreshAccount();
    for (const double offset : {-30 * kDay, 30 * kDay}) {
        other.clock->SetOffset(offset);
        other.device.link->Scan(d.mac.ShowCode());
        for (const auto* one : {&d.mac, &other.device}) EVENTUALLY(one->PairingFailure() == FailureKind::ClocksDiffer);
    }
}

/// Turned on in both, a change on each side at once, emptied, and turned on again.
TEST(center, SettingsSync) {
    const std::string speak = synced_settings::kSpeakTranslation;
    PairedMembers d({{kWidth, SettingValue::Flag(true)}});
    for (const auto* device : {&d.mac, &d.phone}) device->link->Start();
    d.mac.link->SetSync(true);
    d.phone.link->SetSync(true);
    EVENTUALLY(d.p.SetTo(kWidth, true));

    // The computer writes between the phone's reading and writing.
    d.phone.connection->OnNextWrite([&] {
        d.m.Change(speak, true);
        Sleep(1.5);
    });
    d.p.Change(kPunctuation, true);
    for (const auto* one : {&d.m, &d.p}) EVENTUALLY_WITHIN(15, one->SetTo(kPunctuation, true) && one->SetTo(speak, true) && one->SetTo(kWidth, true));

    d.mac.link->ClearSync();
    CHECK(!d.mac.connection->base->Object(settings_object::kSettingsClass, settings_object::kSettingsObject, kNever).bytes);
    // The phone does not take an empty server for an order to forget.
    EVENTUALLY(d.phone.SyncProblem() == SyncTrouble::RolledBack);
    CHECK(d.p.SetTo(kWidth, true));
    d.phone.link->ResetSync();
    d.mac.link->SetSync(true);
    for (const auto* one : {&d.m, &d.p}) EVENTUALLY_WITHIN(15, one->IsUpToDate());
    d.p.Change(kWidth, false);
    EVENTUALLY_WITHIN(15, d.m.SetTo(kWidth, false));
}

/// A removed phone is out: of the account, of the other devices' trust and of the settings. It
/// comes back as a new device, which has to be paired.
TEST(center, ARemovedPhone) {
    PairedMembers d;
    const AnotherPhone other(d, "第二台手机");
    const std::vector<const CenterDevice*> all{&d.m, &d.p, &other};
    for (const auto* one : all) one->device.link->Start();
    for (const auto* one : all) one->device.link->SetSync(true);
    for (const auto* one : all) EVENTUALLY_WITHIN(15, one->IsUpToDate());
    const auto was = d.phone.Id();
    const auto key = d.phone.Sync().key;
    REQUIRE(key.has_value());

    d.mac.link->Remove(was);
    EVENTUALLY(!d.phone.State().is_signed_in);
    EVENTUALLY_WITHIN(15, d.mac.Sync().key && d.mac.Sync().key->generation() == 2 && d.mac.Sync().key == other.device.Sync().key);
    CHECK(other.device.Vault().removed() == std::vector<DeviceId>{was});
    d.m.Change(kWidth, true);
    EVENTUALLY_WITHIN(15, other.SetTo(kWidth, true));
    const auto object = d.mac.connection->base->Object(settings_object::kSettingsClass, settings_object::kSettingsObject, kNever);
    REQUIRE(object.bytes.has_value());
    CHECK_MSG(REFUSAL(settings_object::Open(*object.bytes, *key, object.version)) != "accepted", "the removed phone's key opens nothing new");

    d.p.SignIn(d.pages);
    CHECK(d.phone.Id() != was);
    CHECK_EQ(d.phone.Vault().peers().size(), 0u);
    d.mac.link->LoadDevices();
    const auto unpaired = d.mac.State().unpaired;
    CHECK(unpaired.size() == 1 && unpaired[0].id == d.phone.Id());
    d.p.account->RefreshAccount();
    Pair(d.mac, d.phone);
    d.phone.link->Send("重新配对以后", d.mac.Id());
    EVENTUALLY(!d.mac.inbox->texts().empty() && d.mac.inbox->texts().back() == "重新配对以后");
    d.phone.link->SetSync(true);
    EVENTUALLY_WITHIN(15, d.p.SetTo(kWidth, true));
}

/// What was sent before still arrives. Nothing new goes out, and it goes on once it is back.
TEST(center, AfterTheMembership) {
    PairedMembers d;
    for (const auto* device : {&d.mac, &d.phone}) {
        device->link->SetSync(true);
        for (const auto* each : {&d.mac, &d.phone}) each->link->Refresh();
    }
    d.phone.link->Send("还能收", d.mac.Id());
    d.pages.SetMember(false);

    // The computer has not heard of it yet: the service says no.
    const auto refused = d.mac.link->Send("发不出去", d.phone.Id());
    CHECK(refused.state == TransferState::Failed && refused.failure && *refused.failure == TransferFailure::Membership);
    d.mac.link->Refresh();
    CHECK(d.mac.inbox->texts() == std::vector<std::string>{"还能收"});
    d.mac.settings->Set(kWidth, SettingValue::Flag(true));
    d.mac.link->SyncNow();
    CHECK(d.mac.SyncProblem() == SyncTrouble::Membership);
    SetMember(d.pages, false, {&d.m, &d.p});
    CHECK(SendRefusal([&] { d.phone.link->Send("也发不出去", d.mac.Id()); }) == DeviceSendError::Kind::Membership);

    SetMember(d.pages, true, {&d.m, &d.p});
    d.mac.link->Refresh();
    d.phone.link->Refresh();
    CHECK_MSG(d.phone.transfers() == std::vector<TransferState>{TransferState::Delivered}, "the receipt had to wait");
    CHECK(d.p.SetTo(kWidth, true));
}

/// The service ends the sign-in. In the same account everything goes on. In another one nobody is
/// trusted any more.
TEST(center, AnotherAccount) {
    PairedMembers d;
    const auto was = d.phone.Id();
    d.phone.link->Start();
    EVENTUALLY(d.phone.connection->streams() == 1);
    d.pages.EndSignIns();
    EVENTUALLY(!d.phone.State().is_signed_in);
    for (const auto* one : {&d.p, &d.m}) one->SignIn(d.pages);
    CHECK(d.phone.Id() == was);
    d.phone.link->Send("还是那台", d.mac.Id());
    d.mac.link->Refresh();
    CHECK(d.mac.inbox->texts() == std::vector<std::string>{"还是那台"});

    d.pages.EndSignIns();
    EVENTUALLY(!d.phone.State().is_signed_in);
    PracticePages others(d.pages.address());
    d.p.SignIn(others);
    CHECK(d.phone.Id() != was);
    CHECK_EQ(d.phone.Vault().peers().size(), 0u);
    SetMember(others, true, {&d.p});
    CHECK(SendRefusal([&] { d.phone.link->Send("给以前的电脑", d.mac.Id()); }) == DeviceSendError::Kind::NotPaired);
    d.m.SignIn(d.pages);
    d.mac.link->Refresh();
    CHECK(d.mac.inbox->texts() == std::vector<std::string>{"还是那台"});
    CHECK(d.mac.statuses() == std::vector<LinkedDevice::Status>{LinkedDevice::Status::Away});
}

/// Two processes of one device are one sign-in and one stream. Whoever loses it leaves it alone,
/// and texts come in all the same.
TEST(center, TheAppAndItsKeyboard) {
    PairedMembers d;
    const auto keyboard = d.phone.SameDevice();
    d.phone.link->Start();
    EVENTUALLY(d.phone.connection->streams() == 1);
    keyboard.link->Start();
    // They share one connection object here, so it counts for both.
    EVENTUALLY(d.phone.connection->streams() == 2);
    Sleep(3);
    CHECK_EQ_MSG(d.phone.connection->streams(), 2, "they take it from each other");
    d.mac.link->Send("谁都收得到", d.phone.Id());
    EVENTUALLY(d.phone.inbox->texts() == std::vector<std::string>{"谁都收得到"});
}

/// The account as an application has it: the page to sign in, 犀术AI, the choice to improve it,
/// and deleting the account.
TEST(center, TheAccountOfAProgram) {
    PracticePages pages(PracticeAddress());
    const TemporaryFolder folder;
    const auto secrets = std::make_shared<MemoryStore>();
    UserServiceParts parts;
    parts.transport = SystemTransport();
    parts.secrets = secrets;
    parts.device_secrets = std::make_shared<MemoryDeviceSecretStore>();
    parts.folder = folder / "service";
    parts.platform = Platform::Linux;
    parts.device_name = "书房的电脑";
    parts.address = pages.address();
    if (!IsOwnServer()) parts.official = pages.address(); // the stand-in plays the official service
    parts.pace = kPace;
    UserService service(parts);
    const ServiceBrowser browser = [&](const std::string& page) { return pages.Agree(page); };
    service.page().Load();
    service.page().SignIn(browser);
    const auto state = [&] { return service.page().state(); };
    REQUIRE(state().phase == ServiceAccountState::Phase::SignedIn);
    CHECK_EQ(state().credentials->email, pages.email());
    CHECK(!service.page().Membership());
    EVENTUALLY(service.devices().State().is_signed_in);
    pages.SetMember(true);
    service.page().Refresh();
    CHECK(service.page().Membership().has_value() == !IsOwnServer());
    EVENTUALLY(service.devices().State().can_send);

    if (IsOwnServer()) {
        CHECK_MSG(!state().ai && !state().ai_allowance && !state().Improvement(), "nothing of 犀术AI on a server of the user's own");
    } else {
    // 犀术AI says back what it was asked, in pieces.
    REQUIRE(state().ai.has_value() && state().ai_allowance.has_value());
    int pieces = 0;
    const auto answer = service.account().AskAi({"照抄", "你好，世界"}, [&](const std::string&, const std::string&) { ++pieces; });
    CHECK_MSG(answer.find("你好，世界") != std::string::npos, answer);
    CHECK(pieces > 0);
    CancelSource source;
    bool is_cancelled = false;
    try {
        service.account().AskAi({"照抄", Repeated("很长的一段。", 400)}, [&](const std::string&, const std::string&) { source.Cancel(); }, source.token());
    } catch (const CancelledError&) {
        is_cancelled = true;
    }
    CHECK(is_cancelled);
    const auto asked = state().ai_allowance->remaining;
    service.page().Refresh();
    CHECK(state().ai_allowance->remaining < asked);

    // The choice, and what was kept because of it.
    REQUIRE(state().Improvement() == true);
    CHECK(service.page().SetImprovement(false) && state().Improvement() == false);
    CHECK(service.page().ForgetConversations());
    }

    // An hour later: the tokens are replaced once, whoever asks.
    {
        const auto before = service.account().Credentials()->access_token;
        auto old = *service.account().Credentials();
        old.access_expires_at = Now() - 1;
        secrets->Write(ServiceAccount::kCredentialsKey, old.Encode());
        std::vector<std::future<std::string>> all;
        for (int count = 0; count < 6; ++count) all.push_back(std::async(std::launch::async, [&] { return service.account().AccessToken().first; }));
        std::set<std::string> tokens;
        for (auto& one : all) tokens.insert(one.get());
        CHECK(tokens.size() == 1 && *tokens.begin() != before);
    }

    // Out, and in again.
    service.page().SignOut();
    CHECK(state().phase == ServiceAccountState::Phase::SignedOut && !service.account().Credentials());
    service.page().SignIn(browser);
    REQUIRE(state().phase == ServiceAccountState::Phase::SignedIn);
    CHECK(!service.page().DeleteAccount("a wrong password") && state().error.has_value());
    CHECK(state().phase == ServiceAccountState::Phase::SignedIn);
    CHECK(service.page().DeleteAccount(pages.password()) && state().account_deleted);
    CHECK(state().phase == ServiceAccountState::Phase::SignedOut && !service.account().Credentials());
}

} // namespace xsime::service::testing
