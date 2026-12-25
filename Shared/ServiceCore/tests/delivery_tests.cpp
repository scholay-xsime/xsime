// That the service has taken something does not mean that it arrives: what waits there can be lost.
// Whatever was lost has to arrive in the end, or the user has to be told that it did not. And what
// arrives more than once must not count more than once.
#include "../private_file.hpp"
#include "link_fakes.hpp"

namespace xsime::service::testing {
namespace {
using Names = std::vector<std::string>;
using States = std::vector<TransferState>;
using Ids = std::vector<DeviceId>;
using Status = LinkedDevice::Status;
using Reason = DeviceReceipt::Reason;

/// With the pace of the tests, long enough for the first new attempt.
constexpr double kMinute = 1;
/// Really that long: how often a question is answered does not depend on the pace.
constexpr double kHour = 3'700;
constexpr double kDay = 86'400;

DeviceId Stranger() { return DeviceIdentity::Create().id(); }

/// What one device told another, sealed properly, without going through its own outbox.
SealedEnvelope Tell(const DeviceMessage& message, const TestDevice& from, const TestDevice& to, MemoryDeviceCloud& cloud) {
    auto sealed = Envelope::Seal(message, from.Identity(), to.OwnRecord(), from.clock->now());
    cloud.Inject(sealed.bytes, to.Id(), from.Id());
    return sealed;
}

/// The last thing a device was sent, opened.
DeviceMessage LastAnswer(const MemoryDeviceCloud& cloud, const TestDevice& to, const TestDevice& from) {
    const auto record = from.OwnRecord();
    return Envelope::Authenticate(cloud.sent().back(), to.Id(), [&](const DeviceId&) { return record; }, to.clock->now()).Open(to.Identity());
}

std::vector<bool> NeedsHello(const TestDevice& device) {
    std::vector<bool> out;
    const auto vault = device.Vault();
    for (const auto& peer : vault.peers()) out.push_back(peer.needs_hello);
    return out;
}

/// Tells when the keys are changed, and can be locked.
class WatchedStore final : public DeviceSecretStore {
  public:
    std::atomic<bool> is_locked{false};
    /// The user is being asked for the password, and takes time.
    std::atomic<bool> is_asking{false};
    std::atomic<int> waiting{0};
    std::optional<Bytes> Read() override { return Opened().Read(); }
    void Write(const Bytes& data) override { Opened().Write(data); }
    void Delete() override { Opened().Delete(); }

  private:
    MemoryDeviceSecretStore& Opened() {
        ++waiting;
        while (is_asking) Sleep(0.005);
        --waiting;
        if (is_locked) throw SystemError("Store", 1);
        return base_;
    }
    MemoryDeviceSecretStore base_;
};
} // namespace

// Lost at the service

TEST(delivery, WhenThingsAreSentAgain) {
    const auto to = Stranger();
    const WallTime start = 1'800'000'000;
    const Bytes id(16, '\0');
    DeviceOutbox outbox;
    outbox.Add({id, to, static_cast<std::uint64_t>(start + 7 * kDay), "1"}, DeviceOutbox::Kind::Text(), start);
    const auto is_due = [&](WallTime date, bool fresh = false) { return !outbox.Due(date, 60, fresh).empty(); };
    CHECK(is_due(start));
    WallTime now = start;
    for (const double minutes : {1, 10, 60, 360, 720, 720, 720}) {
        outbox.Tried(id, true, std::nullopt, now);
        const WallTime next = now + minutes * 60;
        CHECK(!is_due(next - 1));
        CHECK(is_due(next));
        CHECK_EQ(outbox.NextDue(now, 60), std::optional(next));
        CHECK(!is_due(now + 59, true));
        CHECK_MSG(is_due(now + 60, true), "at every start, and when a connection stands anew");
        now = next;
    }
    outbox.Tried(id, true, std::nullopt, now);
    CHECK_MSG(is_due(now - 1), "the clock was set back: nobody knows how long it has been");
    CHECK(is_due(start + 7 * kDay));
    CHECK_MSG(!is_due(start + 7 * kDay + 1), "it has expired");
    outbox.Receive(DeviceReceipt::Accepted(), id, to);
    CHECK(!is_due(start + 7 * kDay));
}

TEST(delivery, ALostText) {
    PairedDevices d;
    const auto count = [&] { return d.cloud->sent().size(); };
    d.phone.link->Send("丢过一次", d.mac.Id());
    const auto envelope = d.cloud->sent().back();
    d.cloud->LoseWaiting();
    auto before = count();
    d.phone.link->Refresh();
    CHECK_EQ_MSG(count(), before, "not at once");
    Pass(kMinute, {&d.phone});
    d.phone.link->Refresh();
    CHECK_EQ(count(), before + 1);
    CHECK_MSG(d.cloud->sent().back() == envelope, "the same bytes");
    d.mac.link->Refresh();
    d.phone.link->Refresh();
    CHECK_EQ(d.mac.inbox->texts(), Names{"丢过一次"});
    CHECK_EQ(d.phone.transfers(), States{TransferState::Delivered});

    before = count();
    Pass(kHour * 100, {&d.phone, &d.mac});
    d.phone.Restarted().link->Refresh();
    CHECK_EQ_MSG(count(), before, "nothing more, once it is known to be there");
}

/// After a few attempts hours pass between two of them. Whoever opens the app, or gets a
/// connection back, does not have to wait for that.
TEST(delivery, AStartAndANewConnectionSendAgainAtOnce) {
    PairedDevices d;
    const auto id = d.mac.Id();
    const auto waiting = [&] { return d.cloud->WaitingFor(id); };
    d.phone.link->Send("早就该到了", id);
    for (const double wait : {kMinute, 10., 60.}) {
        d.cloud->LoseWaiting();
        Pass(wait, {&d.phone});
        d.phone.link->Refresh();
        CHECK_EQ(waiting(), 1u);
    }
    d.cloud->LoseWaiting();
    Pass(kMinute, {&d.phone});
    d.phone.link->Refresh();
    CHECK_EQ_MSG(waiting(), 0u, "now it is six of the tests' hours");
    const auto restarted = d.phone.Restarted();
    restarted.link->Refresh();
    CHECK_EQ(waiting(), 1u);

    d.cloud->LoseWaiting();
    Pass(kMinute, {&d.phone});
    restarted.link->Refresh();
    CHECK_EQ(waiting(), 0u);
    restarted.link->Start();
    EVENTUALLY(waiting() == 1);
    restarted.link->Stop();
}

TEST(delivery, ATextThatNeverArrivesIsNotCalledDelivered) {
    PairedDevices d;
    d.phone.link->Send("一直没到", d.mac.Id());
    d.cloud->LoseWaiting();
    Pass(7 * kDay + 60, {&d.phone});
    d.phone.link->Refresh();
    CHECK_EQ(d.phone.transfers(), States{TransferState::Expired});
}

/// The sender goes on asking until it hears how it went. It is told what was decided the first
/// time, whatever the app would say now, and the user gets the text once.
TEST(delivery, ALostReceipt) {
    using Answer = DeviceInboxAnswer;
    for (const auto& [answer, expected] :
         {std::pair(Answer::Accepted, TransferState::Delivered), {Answer::TooLarge, TransferState::TooLong}, {Answer::Blocked, TransferState::Blocked}}) {
        PairedDevices d;
        d.mac.inbox->Set(answer);
        d.phone.link->Send("回执丢了", d.mac.Id());
        d.mac.link->Refresh();
        d.cloud->LoseWaiting();
        d.phone.link->Refresh();
        CHECK_EQ(d.phone.transfers(), States{TransferState::Sent});

        const auto restarted = d.mac.Restarted();
        restarted.inbox->Set(answer == Answer::Accepted ? Answer::Blocked : Answer::Accepted);
        for (int round = 0; round < 3; ++round) {
            Pass(kMinute * 60, {&d.phone, &d.mac});
            d.phone.link->Refresh();
            CHECK_EQ(d.cloud->WaitingFor(d.mac.Id()), 1u);
            restarted.link->Refresh();
            CHECK_EQ_MSG(d.cloud->WaitingFor(d.phone.Id()), 0u, "one answer has to do for an hour");
        }
        Pass(kHour, {&d.phone, &d.mac});
        d.phone.Restarted().link->Refresh();
        restarted.link->Refresh();
        d.phone.link->Refresh();
        CHECK_EQ(d.phone.transfers(), States{expected});
        CHECK_EQ(d.mac.inbox->texts().size(), answer == Answer::Accepted ? 1u : 0u);
        CHECK(restarted.inbox->texts().empty());
    }
}

TEST(delivery, ALostRemoval) {
    // Lost at the service, or together with everything but the store for secrets.
    for (const bool forgets : {false, true}) {
        PairedDevices d;
        const auto gone = Stranger();
        d.mac.link->Remove(gone);
        const auto notices = d.mac.Vault().notices();
        CHECK(notices.size() == 1 && notices[0].recipient == d.phone.Id());
        const auto first = d.cloud->sent().back();
        d.cloud->LoseWaiting();
        // The phone was off for so long that nothing sent back then is still good.
        Pass(20 * kDay, {&d.mac, &d.phone});
        if (forgets) std::filesystem::remove_all(d.mac.storage.directory());
        d.mac.Restarted().link->Refresh();
        CHECK_MSG(d.cloud->sent().back() != first, "sealed anew");
        d.phone.link->Refresh();
        CHECK(d.phone.Vault().removed() == Ids{gone});
        d.mac.link->Refresh();
        CHECK(d.mac.Vault().notices().empty());

        const auto count = d.cloud->sent().size();
        Pass(20 * kDay, {&d.mac, &d.phone});
        d.mac.Restarted().link->Refresh();
        CHECK_EQ_MSG(d.cloud->sent().size(), count, "nothing more, once it is known there");
    }
}

/// The receipt for a removal is what the one who removed waits for, also when it comes twice.
TEST(delivery, ALostReceiptForARemoval) {
    PairedDevices d;
    const auto gone = Stranger();
    d.mac.link->Remove(gone);
    d.phone.link->Refresh();
    d.cloud->LoseWaiting();
    d.mac.link->Refresh();
    CHECK_EQ(d.mac.Vault().notices().size(), 1u);
    Pass(kHour, {&d.mac, &d.phone});
    d.mac.link->Refresh();
    d.phone.link->Refresh();
    d.mac.link->Refresh();
    CHECK(d.mac.Vault().notices().empty());
    CHECK(d.phone.Vault().removed() == Ids{gone});
}

/// The computer sends nothing to a phone that has not answered. Were hello said only once, the two
/// could stay like this for good.
TEST(delivery, ALostHello) {
    const auto cloud = std::make_shared<MemoryDeviceCloud>();
    const TestDevice mac(cloud, Platform::MacOs, "Mac"), phone(cloud, Platform::Ios, "手机");
    phone.link->Scan(mac.ShowCode());
    EVENTUALLY(mac.IsAskedAbout(phone));
    phone.connection->LoseSends(true);
    mac.link->AllowPairing();
    mac.link->ClosePairing();
    EVENTUALLY(phone.IsPairedWith("Mac"));
    phone.link->ClosePairing();
    Rest({&mac, &phone});
    phone.connection->LoseSends(false);
    mac.link->Refresh();
    CHECK_EQ(mac.statuses(), std::vector<Status>{Status::Waiting});
    CHECK_EQ(NeedsHello(phone), std::vector<bool>{true});

    // The computer's answer gets lost as well.
    mac.connection->LoseSends(true);
    Pass(kMinute, {&phone, &mac});
    phone.Restarted().link->Refresh();
    mac.link->Refresh();
    mac.connection->LoseSends(false);
    CHECK_EQ(mac.statuses(), std::vector<Status>{Status::Paired});
    phone.link->Refresh();
    CHECK_EQ(NeedsHello(phone), std::vector<bool>{true});
    Pass(kHour, {&phone, &mac});
    phone.Restarted().link->Refresh();
    mac.link->Refresh();
    phone.link->Refresh();
    CHECK_EQ(NeedsHello(phone), std::vector<bool>{false});

    // And that is the end of it: neither goes on greeting the other.
    const auto count = cloud->sent().size();
    for (int round = 0; round < 3; ++round) {
        Pass(kHour * 24, {&phone, &mac});
        phone.Restarted().link->Refresh();
        mac.Restarted().link->Refresh();
    }
    CHECK_EQ(cloud->sent().size(), count);
}

TEST(delivery, AnythingFromTheComputerAnswersHello) {
    PairedDevices d;
    auto vault = d.phone.Vault();
    vault.Add(d.mac.OwnRecord(), true, Now());
    d.phone.storage.Save(vault);
    d.phone.link->Refresh();
    d.cloud->LoseWaiting();
    d.mac.link->Send("任何一条都行", d.phone.Id());
    d.phone.link->Refresh();
    CHECK_EQ(NeedsHello(d.phone), std::vector<bool>{false});
}

TEST(delivery, ALostKeyRequestAndALostKey) {
    const auto name = synced_settings::Habit("wubi86", "full_shape");
    PairedDevices d({{name, SettingValue::Flag(true)}});
    d.mac.link->SetSync(true);
    d.phone.link->SetSync(true);
    CHECK_EQ(d.phone.sync(), SyncKind::WaitingForKey);
    d.cloud->LoseWaiting();
    d.mac.link->Refresh();

    // The wish is not something the app remembers while it runs. It stands until the key is here.
    Pass(kMinute, {&d.phone, &d.mac});
    d.phone.Restarted().link->Refresh();
    d.mac.link->Refresh();
    CHECK_EQ_MSG(d.cloud->WaitingFor(d.phone.Id()), 1u, "the key is on its way");
    d.cloud->LoseWaiting();
    d.phone.link->Refresh();
    CHECK_EQ(d.phone.sync(), SyncKind::WaitingForKey);

    Pass(kHour, {&d.phone, &d.mac});
    d.phone.Restarted().link->Refresh();
    d.mac.link->Refresh();
    d.phone.link->Refresh();
    CHECK_EQ(d.phone.sync(), SyncKind::UpToDate);
    CHECK((*d.phone.settings)[name] == SettingValue::Flag(true));
    CHECK(!d.phone.Sync().wanted);
    d.phone.link->Refresh();
    CHECK_EQ_MSG(d.phone.OutboxSize(), 0u, "nothing more is asked for");
    CHECK_EQ(d.cloud->WaitingFor(d.mac.Id()), 0u);
}

/// The request and the answers of a pairing are not kept in the outbox: the phone goes on asking
/// for as long as the code is good, and gets the same answer each time.
TEST(delivery, LostPairingMessages) {
    const auto cloud = std::make_shared<MemoryDeviceCloud>();
    const TestDevice mac(cloud, Platform::MacOs, "Mac"), phone(cloud, Platform::Ios, "手机");
    const auto code = mac.ShowCode();
    mac.connection->BreakInbox(5);
    phone.link->Scan(code);
    cloud->LoseWaiting();
    EVENTUALLY(mac.IsAskedAbout(phone));
    phone.connection->BreakInbox(10);
    mac.link->AllowPairing();
    cloud->LoseWaiting();
    EVENTUALLY(phone.IsPairedWith("Mac"));
    EVENTUALLY(mac.IsPairedWith("手机"));

    // A no as well.
    const TestDevice other(cloud, Platform::Ios, "另一台");
    other.link->Scan(mac.ShowCode());
    EVENTUALLY(mac.IsAskedAbout(other));
    other.connection->BreakInbox(10);
    mac.link->DeclinePairing();
    cloud->LoseWaiting();
    mac.link->Start();
    EVENTUALLY(other.PairingFailure() == FailureKind::Declined);
    mac.link->Stop();
}

TEST(delivery, WhatWasLostArrivesWithoutAnybodyAskingForIt) {
    PairedDevices d;
    d.phone.clock->Start();
    d.phone.link->Start();
    EVENTUALLY(d.cloud->ListenerCount() == 1);
    d.phone.link->Send("自己会到", d.mac.Id());
    d.cloud->LoseWaiting();
    d.mac.link->Start();
    EVENTUALLY(d.mac.inbox->texts() == Names{"自己会到"});
    EVENTUALLY(d.phone.transfers() == States{TransferState::Delivered});
    d.phone.link->Stop();
    d.mac.link->Stop();
}

/// No event of the service tells that it has time again, or that it has to be told anew which
/// device this is.
TEST(delivery, WhatTheServiceRefusesForNowIsSentAgain) {
    for (const auto refusal : {ErrorKind::Busy, ErrorKind::NotRegistered}) {
        PairedDevices d;
        d.phone.link->Start();
        EVENTUALLY(d.cloud->ListenerCount() == 1);
        d.phone.connection->RefuseSends(CloudError(refusal));
        CHECK_EQ(d.phone.link->Send("过一会儿再发", d.mac.Id()).state, TransferState::Waiting);
        // What a new connection prompts may go on meanwhile, and an answer to that ends the problem for now.
        EVENTUALLY(d.phone.ServiceProblem() == refusal);
        d.phone.connection->RefuseSends(std::nullopt);
        EVENTUALLY(d.phone.transfers() == States{TransferState::Sent} && !d.phone.problem());
        d.phone.link->Stop();
    }
}

/// Nor does any tell that the keys can be read again.
TEST(delivery, AStoreThatIsLockedForAWhile) {
    const auto secrets = std::make_shared<WatchedStore>();
    const TemporaryFolder folder;
    const auto cloud = std::make_shared<MemoryDeviceCloud>();
    const TestDevice phone(cloud, Platform::Ios, "手机");
    const TestDevice mac(std::make_shared<TestConnection>(cloud->SignIn()), Platform::MacOs, "Mac", {}, DeviceStorage(secrets, folder.path() / "devices"));
    Pair(mac, phone);
    const auto id = mac.Id(), other = phone.Id();
    mac.link->Start();
    EVENTUALLY(cloud->ListenerCount() == 1);
    secrets->is_locked = true;
    phone.link->Send("锁着的时候", id);
    EVENTUALLY(mac.problem() == ProblemKind::Storage);
    CHECK_EQ(SendRefusal([&] { mac.link->Send("发不出去", other); }), std::optional(DeviceSendError::Kind::Storage));
    CHECK(mac.inbox->texts().empty());
    secrets->is_locked = false;
    EVENTUALLY(mac.inbox->texts() == Names{"锁着的时候"} && !mac.problem());
    mac.link->Stop();
}

/// `Send` throws one kind of error, also for a sign-in that cannot be read.
TEST(delivery, SendingWithASignInThatDoesNotOpen) {
    PairedDevices d;
    d.mac.connection->is_store_locked = true;
    CHECK_EQ(SendRefusal([&] { d.mac.link->Send("发不出去", d.phone.Id()); }), std::optional(DeviceSendError::Kind::Storage));
    CHECK(d.mac.State().transfers.empty());
    d.mac.connection->is_store_locked = false;
    d.mac.link->Send("又能发了", d.phone.Id());
    CHECK_EQ(d.mac.State().transfers.size(), 1u);
}

/// The thread that draws calls these while the system asks for the password of the keyring.
TEST(delivery, AQuestionForAPasswordHoldsNobodyUp) {
    const auto secrets = std::make_shared<WatchedStore>();
    const TemporaryFolder folder;
    const auto cloud = std::make_shared<MemoryDeviceCloud>();
    const TestDevice phone(cloud, Platform::Ios, "手机");
    const TestDevice mac(std::make_shared<TestConnection>(cloud->SignIn()), Platform::MacOs, "Mac", {}, DeviceStorage(secrets, folder.path() / "devices"));
    Pair(mac, phone);
    mac.link->Start();
    EVENTUALLY(cloud->ListenerCount() == 1);
    secrets->is_asking = true;
    auto looking = Meanwhile([&] { mac.link->Look(); });
    EVENTUALLY(secrets->waiting > 0);
    std::atomic<int> told{0};
    auto drawing = Meanwhile([&] {
        CHECK(mac.link->State().devices.size() == 1);
        mac.link->Observe([&](const DeviceLinkState&) { ++told; });
        mac.link->SettingsChanged();
        mac.link->Stop();
    });
    const bool is_free = drawing.wait_for(std::chrono::duration<double>(2 * Patience())) == std::future_status::ready;
    CHECK(is_free && secrets->waiting > 0);
    if (is_free) EVENTUALLY(told > 0);
    secrets->is_asking = false;
    looking.get();
    drawing.get();
    // What was asked for meanwhile is done then, in its order.
    EVENTUALLY(cloud->ListenerCount() == 0);
    secrets->is_asking = true;
    looking = Meanwhile([&] { mac.link->Look(); });
    EVENTUALLY(secrets->waiting > 0);
    mac.link->Stop();
    auto starting = Meanwhile([&] { mac.link->Start(); });
    secrets->is_asking = false;
    looking.get();
    starting.get();
    EVENTUALLY(cloud->ListenerCount() == 1);
    mac.link->Close();
    mac.link->Stop();
    mac.link->SettingsChanged();
}

/// A computer that is started before its keyring is opened connects by itself afterwards.
TEST(delivery, AKeyringThatIsOpenedLater) {
    const auto secrets = std::make_shared<WatchedStore>();
    const TemporaryFolder folder;
    const auto cloud = std::make_shared<MemoryDeviceCloud>();
    const TestDevice phone(cloud, Platform::Ios, "手机");
    const TestDevice mac(std::make_shared<TestConnection>(cloud->SignIn()), Platform::MacOs, "Mac", {}, DeviceStorage(secrets, folder.path() / "devices"));
    Pair(mac, phone);
    secrets->is_locked = true;
    const auto restarted = mac.Restarted();
    restarted.link->Start();
    CHECK(restarted.problem() == ProblemKind::Storage && cloud->ListenerCount() == 0);
    secrets->is_locked = false;
    EVENTUALLY(cloud->ListenerCount() == 1 && !restarted.problem());
}

/// No event of the service tells that this device's clock was put right.
TEST(delivery, AClockThatWasPutRightIsNoticed) {
    PairedDevices d;
    d.mac.clock->SetOffset(30 * kDay);
    d.mac.link->Start();
    d.phone.link->Send("时间改对就到", d.mac.Id());
    EVENTUALLY(d.mac.problem() == ProblemKind::Clock);
    d.mac.clock->SetOffset(0);
    EVENTUALLY_WITHIN(20, d.mac.inbox->texts() == Names{"时间改对就到"});
    d.mac.link->Stop();
}

// Arrived twice

/// Everything but a text is simply done again when it comes again, so that nothing has to be
/// thrown away unread. That is only right as long as twice is the same as once.
TEST(delivery, TwiceIsTheSameAsOnce) {
    PairedDevices d({{synced_settings::kSpeakTranslation, SettingValue::Flag(true)}});
    for (const TestDevice* device : {&d.mac, &d.phone, &d.mac, &d.phone, &d.mac}) {
        device->link->SetSync(true);
        device->link->Refresh();
    }
    struct Stand {
        DeviceVault vault;
        Names texts;
        States transfers;
        SettingValues settings;
        std::uint64_t object;
        bool operator==(const Stand& other) const {
            return vault == other.vault && texts == other.texts && transfers == other.transfers && settings == other.settings && object == other.object;
        }
    };
    const auto stand = [&] {
        for (int round = 0; round < 3; ++round) {
            d.mac.link->Refresh();
            d.phone.link->Refresh();
        }
        const auto objects = d.cloud->objects();
        return Stand{d.mac.Vault(), d.mac.inbox->texts(), d.mac.transfers(), d.mac.settings->Values(), objects.count("settings/shared") ? objects.at("settings/shared").version : 0};
    };
    // The Mac's own text is still under way when the receipt for it comes.
    d.phone.inbox->Set(DeviceInboxAnswer::Later);
    const auto sent = Base64Decode(d.mac.link->Send("等回执", d.phone.Id()).id);
    REQUIRE(sent.has_value());
    const auto key = d.mac.Sync().key;
    REQUIRE(key.has_value());
    struct Case {
        const char* name;
        DeviceMessage message;
        bool changes;
    };
    const Case cases[] = {
        {"text", DeviceMessage::Text("", "只有一次"), true},
        {"receipt", DeviceMessage::Receipt(*sent, DeviceReceipt::Accepted()), true},
        {"receipt that says something else", DeviceMessage::Receipt(*sent, DeviceReceipt::Rejected(Reason::TooLarge)), false},
        {"hello", DeviceMessage::Hello(), false},
        {"key request", DeviceMessage::SyncKeyRequest(key->Id()), false},
        {"removal that somebody makes up for", DeviceMessage::DeviceRemoved(Stranger(), true), true},
        {"removal that nobody makes up for", DeviceMessage::DeviceRemoved(Stranger(), false), true},
        {"removal of the Mac itself", DeviceMessage::DeviceRemoved(d.mac.Id(), true), false},
        {"removal of the sender", DeviceMessage::DeviceRemoved(d.phone.Id(), true), false},
        {"key", DeviceMessage::SyncKey({SettingsSyncKey(9), {{"settings", "shared", 40}}, {Stranger()}}), true},
    };
    auto before = stand();
    for (const auto& [name, message, changes] : cases) {
        const auto envelope = Tell(message, d.phone, d.mac, *d.cloud);
        const auto once = stand();
        CHECK_EQ_MSG(!(once == before), changes, name);
        for (const double wait : {0., kHour, kHour}) {
            Pass(wait, {&d.mac, &d.phone});
            d.cloud->Inject(envelope.bytes, d.mac.Id(), d.phone.Id());
            CHECK_MSG(stand() == once, name);
        }
        before = once;
    }
    CHECK_EQ(before.texts, Names{"只有一次"});
    CHECK_EQ(before.transfers, States{TransferState::Delivered});
    CHECK_EQ(before.vault.removed().size(), 3u);
    CHECK(before.vault.FindPeer(d.phone.Id()));
}

/// What has been seen is noted until it has expired. A clock that runs ahead for a while clears it
/// away too early. Then nobody can tell a text that has been here from one that was only on its way:
/// neither is taken in, and the sender hears of it.
TEST(delivery, WhatWasClearedAwayTooEarly) {
    PairedDevices d;
    const TestDevice other(d.cloud, Platform::MacOs, "时间也不对的电脑");
    const double days = 9 * kDay;
    Pair(other, d.phone);
    d.mac.clock->SetOffset(60);
    d.mac.link->Send("只有一次", d.phone.Id());
    const auto seen = d.cloud->sent().back();
    const auto record = d.mac.OwnRecord();
    const auto id = Envelope::Authenticate(seen, d.phone.Id(), [&](const DeviceId&) { return record; }, d.phone.clock->now()).id();
    const auto is_noted = [&] { return d.phone.storage.ReplayLog(Seconds(d.phone.clock->now())).Find(id) != nullptr; };
    d.phone.link->Refresh();
    d.mac.link->Refresh();
    CHECK(is_noted());
    d.mac.clock->SetOffset(0);
    d.mac.link->Send("还在路上", d.phone.Id());
    const auto gone = Stranger();
    d.mac.link->Remove(gone);
    Pass(days, {&other, &d.phone});
    other.link->Send("两边都快了九天", d.phone.Id());
    d.phone.link->Refresh();
    CHECK(!is_noted());
    Pass(-days, {&other, &d.phone});

    // As after pairing anew: the phone waits for a word from the computer.
    auto vault = d.phone.Vault();
    vault.Add(record, true, Now());
    d.phone.storage.Save(vault);
    d.cloud->Inject(seen, d.phone.Id(), d.mac.Id());
    d.phone.link->Refresh();
    const auto after = d.phone.Vault();
    REQUIRE(after.FindPeer(d.mac.Id()));
    CHECK_MSG(after.FindPeer(d.mac.Id())->needs_hello, "what may be old is no such word");
    CHECK_MSG(after.removed() == Ids{gone}, "a notice counts: done twice it is the same");
    d.mac.link->Refresh();
    CHECK_EQ(d.phone.inbox->texts(), (Names{"只有一次", "两边都快了九天"}));
    CHECK_EQ_MSG(d.mac.transfers(), (States{TransferState::Uncertain, TransferState::Delivered}), "what the sender knows stands");

    // What is written from then on arrives.
    Pass(120, {&d.mac, &d.phone});
    d.mac.link->Send("时间改对以后", d.phone.Id());
    d.phone.link->Refresh();
    CHECK_EQ(d.phone.inbox->texts().back(), "时间改对以后");
}

TEST(delivery, AppAndKeyboardWithTheSameTextInHand) {
    PairedDevices d;
    const auto keyboard = d.phone.SameDevice();
    d.phone.inbox->Hold();
    d.mac.link->Send("两边同时收", d.phone.Id());
    {
        auto app = Meanwhile([&] { d.phone.link->Refresh(); }), other = Meanwhile([&] { keyboard.link->Refresh(); });
        CHECK(Eventually([&] { return d.phone.inbox->held() == 2; }));
        d.phone.inbox->Release();
    }
    CHECK_EQ(d.phone.inbox->texts(), Names{"两边同时收"});
    CHECK_EQ(d.cloud->WaitingFor(d.mac.Id()), 1u);
}

// Without its files

/// What a phone has after the app was deleted and installed again: the keys may still be there, the
/// files are gone. Or the file is there and makes no sense.
TEST(delivery, AfterTheRecordOfSeenMessagesIsGone) {
    for (const bool damaged : {false, true}) {
        PairedDevices d;
        const auto file = d.phone.storage.directory() / "seen-v1";
        d.mac.link->Send("以前收到过", d.phone.Id());
        const auto seen = d.cloud->sent().back();
        d.phone.link->Refresh();
        d.mac.link->Refresh();
        if (damaged) WritePrivateFile(file, "damaged");
        else std::filesystem::remove_all(d.phone.storage.directory());

        const auto again = d.phone.Restarted();
        again.link->Look();
        CHECK_EQ_MSG(REFUSAL(DeviceReplayLog::Decode(ReadPrivateFile(file).value_or(""))), "accepted", "started anew before the first message, and kept");
        d.cloud->Inject(seen, d.phone.Id(), d.mac.Id());
        again.link->Refresh();
        d.mac.link->Refresh();
        CHECK_MSG(again.inbox->texts().empty(), "nobody can tell any more whether it has been here");
        CHECK_EQ_MSG(d.mac.transfers(), States{TransferState::Delivered}, "what the sender knows stands");

        // For ten minutes the sender is told so, and what to do about it.
        Pass(60, {&d.mac, &d.phone});
        d.mac.link->Send("一分钟后", d.phone.Id());
        again.link->Refresh();
        d.mac.link->Refresh();
        CHECK(again.inbox->texts().empty());
        CHECK_EQ(d.mac.transfers(), (States{TransferState::Uncertain, TransferState::Delivered}));

        // Everything else counts: done twice it is the same, and to miss a removal would be worse.
        const auto gone = Stranger();
        d.mac.link->Remove(gone);
        again.link->Refresh();
        CHECK(d.phone.Vault().removed() == Ids{gone});

        for (const int minutes : {11, 60, 1'440, 4'320}) {
            d.phone.clock->SetOffset(minutes * 60);
            d.mac.clock->SetOffset(minutes * 60);
            const auto text = std::to_string(minutes) + " 分钟后";
            d.mac.link->Send(text, d.phone.Id());
            again.link->Refresh();
            d.mac.link->Refresh();
            REQUIRE(!again.inbox->texts().empty());
            CHECK_EQ(again.inbox->texts().back(), text);
            CHECK_EQ(d.mac.transfers().front(), TransferState::Delivered);
        }
    }
}

TEST(delivery, ARecordStartedWhileTheClockRanAhead) {
    PairedDevices d;
    std::filesystem::remove_all(d.phone.storage.directory());
    d.phone.clock->SetOffset(5 * kDay);
    d.phone.link->Look();
    d.phone.clock->SetOffset(0);
    d.phone.link->Look();
    Pass(660, {&d.mac, &d.phone});
    d.mac.link->Send("时间已经改对", d.phone.Id());
    d.phone.link->Refresh();
    CHECK_EQ(d.phone.inbox->texts(), Names{"时间已经改对"});
}

// What gets no answer

/// Two versions that cannot read each other must not go on telling each other so.
TEST(delivery, AReceiptIsNeverAnswered) {
    PairedDevices d;
    const auto recipient = d.mac.OwnRecord();
    const Bytes start = Bytes(1, 2) + Bytes(16, '\0');
    const Bytes contents[] = {Bytes(1, 2),  Bytes(1, 2) + Bytes(300, 7), start + Bytes("\x01\x01", 2), start + Bytes("\x02\x00", 2), start + Bytes("\x4D\x09", 2),
                              start + Bytes("\x01\x00\x05", 3)};
    for (const auto& content : contents) {
        for (const bool is_filled : {true, false}) {
            Bytes plaintext = content;
            if (is_filled) plaintext.resize((plaintext.size() + DeviceMessage::kBlock - 1) / DeviceMessage::kBlock * DeviceMessage::kBlock);
            const auto now = Seconds(Now());
            const auto sealed = Envelope::Seal(plaintext, d.phone.Identity(), recipient, TheCrypto().Random(16), now, now + 600, TheCrypto().Random(32));
            d.cloud->Inject(sealed.bytes, recipient.id(), d.phone.Id());
        }
    }
    const int before = d.mac.connection->sends();
    d.mac.link->Refresh();
    CHECK_EQ(d.cloud->WaitingFor(d.mac.Id()), 0u);
    CHECK_EQ(d.mac.connection->sends(), before);
    CHECK_EQ(d.mac.OutboxSize(), 0u);
}

TEST(delivery, AnUnknownVersionIsRefusedOnceAnHour) {
    PairedDevices d;
    const auto identity = d.phone.Identity();
    const auto newer = [&] {
        auto body = Envelope::Seal(DeviceMessage::Text("", "x"), identity, d.mac.OwnRecord(), d.phone.clock->now()).bytes;
        body.resize(body.size() - Crypto::kSignatureLength);
        body[3] = 2;
        d.cloud->Inject(body + identity.Sign(Bytes("xsime-envelope-sig-v1\0", 22) + body), d.mac.Id(), d.phone.Id());
    };
    for (int round = 0; round < 4; ++round) newer();
    d.mac.link->Refresh();
    CHECK_EQ(d.cloud->WaitingFor(d.phone.Id()), 1u);
    CHECK_EQ(d.cloud->WaitingFor(d.mac.Id()), 0u);
    const auto answer = LastAnswer(*d.cloud, d.phone, d.mac);
    CHECK(answer.kind == MessageKind::Receipt && answer.receipt == DeviceReceipt::Rejected(Reason::Unsupported));
    Pass(kHour, {&d.mac, &d.phone});
    for (int round = 0; round < 2; ++round) newer();
    d.mac.Restarted().link->Refresh();
    CHECK_EQ(d.cloud->WaitingFor(d.phone.Id()), 2u);
    CHECK_EQ(d.cloud->WaitingFor(d.mac.Id()), 0u);
}

// A clock that is days behind

/// What it seals has expired before it is sent. The user hears that it is the clock, not that the
/// text goes out later.
TEST(delivery, ATextFromAClockThatIsDaysBehind) {
    PairedDevices d;
    d.phone.clock->SetOffset(-8 * kDay);
    const auto refused = d.phone.link->Send("时间慢了八天", d.mac.Id());
    CHECK_EQ(refused.state, TransferState::Failed);
    CHECK_EQ(refused.failure, std::optional(TransferFailure::ClockBehind));
    CHECK_MSG(!d.phone.problem(), "the text says it already");
    const int tries = d.phone.connection->sends();
    Pass(kHour, {&d.phone});
    d.phone.link->Refresh();
    CHECK_EQ_MSG(d.phone.connection->sends(), tries, "it would be as late again");

    d.phone.clock->SetOffset(0);
    CHECK_EQ(d.phone.link->Send("时间对了", d.mac.Id()).state, TransferState::Sent);
    d.mac.link->Refresh();
    CHECK_EQ(d.mac.inbox->texts(), Names{"时间对了"});
}

/// A text that waited for a connection until its very end has expired, and that is all.
TEST(delivery, WhatRunsOutOnTheWayIsNotTheClocksFault) {
    PairedDevices d;
    d.cloud->SetOffline(true);
    d.phone.link->Send("七天没有网络", d.mac.Id());
    d.cloud->SetOffline(false);
    // Over by the service's clock, and almost by the phone's.
    d.cloud->SetClock(7 * kDay + 60);
    for (const auto& [left, expected] : {std::pair(540., TransferState::Waiting), {-60., TransferState::Expired}}) {
        d.phone.clock->SetOffset(7 * kDay - left);
        d.phone.link->Refresh();
        CHECK_EQ(d.phone.transfers(), States{expected});
        CHECK(!d.phone.problem());
    }
}

/// Nobody waits for these to go out, so it is the page that says what is wrong, for as long as it
/// is. Once the clock is right they are sealed anew.
TEST(delivery, ANoticeFromAClockThatIsDaysBehind) {
    PairedDevices d;
    const auto gone = Stranger();
    const std::optional behind(ProblemKind::ClockBehind);
    d.mac.clock->SetOffset(-8 * kDay);
    d.mac.link->Remove(gone);
    // Whatever the service answers to other things, and also where nothing is tried again yet.
    d.mac.link->Refresh();
    CHECK_EQ(d.mac.problem(), behind);
    d.mac.link->LoadDevices();
    CHECK_EQ(d.mac.problem(), behind);
    d.mac.link->InboxHasRoom();
    CHECK_EQ(d.mac.problem(), behind);
    const auto restarted = d.mac.Restarted();
    restarted.link->Look();
    CHECK_EQ(restarted.problem(), behind);
    d.phone.link->Refresh();
    CHECK(d.phone.Vault().removed().empty());

    // Still two days behind: that is as wrong.
    d.mac.clock->SetOffset(-2 * kDay);
    d.mac.link->Look();
    CHECK_EQ(d.mac.problem(), behind);

    d.mac.clock->SetOffset(0);
    d.mac.link->Refresh();
    CHECK(!d.mac.problem());
    d.phone.link->Refresh();
    CHECK(d.phone.Vault().removed() == Ids{gone});
}

/// The service has had this one, lost it, and says when it comes again that it is over. That is the
/// clock too, until the text is over by this clock as well.
TEST(delivery, ATextThatRanOutWhileTheClockWasBehind) {
    PairedDevices d;
    d.phone.link->Send("早就发过", d.mac.Id());
    d.cloud->LoseWaiting();
    d.cloud->SetClock(8 * kDay);
    Pass(kHour, {&d.phone});
    d.phone.link->Refresh();
    CHECK_EQ(d.phone.transfers(), States{TransferState::Sent});
    CHECK_EQ(d.phone.problem(), std::optional(ProblemKind::ClockBehind));
    d.phone.clock->SetOffset(7 * kDay + 60);
    d.phone.link->Refresh();
    CHECK_EQ(d.phone.transfers(), States{TransferState::Expired});
    CHECK(!d.phone.problem());
}

/// No event of the service tells of that either, and the next try may be half a day away.
TEST(delivery, AClockThatWasPutRightIsNoticedWhereNothingComesIn) {
    PairedDevices d;
    const auto gone = Stranger();
    d.mac.clock->SetOffset(-8 * kDay);
    d.mac.link->Remove(gone);
    for (int round = 0; round < 4; ++round) {
        Pass(kHour, {&d.mac});
        d.mac.link->Refresh();
    }
    d.mac.link->Start();
    EVENTUALLY(d.cloud->ListenerCount() == 1);
    // What a new connection prompts is over.
    Sleep(0.5);
    d.mac.clock->SetOffset(0);
    const auto has_heard = [&] {
        d.phone.link->Refresh();
        return d.phone.Vault().removed() == Ids{gone};
    };
    EVENTUALLY_WITHIN(20, has_heard());
    d.mac.link->Stop();
}

/// Also where there is nothing left to say to anybody by then, or no device any more.
TEST(delivery, AClockThatIsRightAgainIsNoProblem) {
    for (const bool signs_out : {false, true}) {
        PairedDevices d;
        d.mac.clock->SetOffset(-8 * kDay);
        d.mac.link->Remove(Stranger());
        CHECK_EQ(d.mac.problem(), std::optional(ProblemKind::ClockBehind));
        if (signs_out) {
            d.mac.link->SignedOut();
        } else {
            d.mac.clock->SetOffset(0);
            d.mac.link->Remove(d.phone.Id());
        }
        CHECK(!d.mac.problem());
    }
}

// One of many

/// A computer that is switched off for days leaves the phone with much to send again.
TEST(delivery, WhatIsNewGoesFirst) {
    PairedDevices d;
    for (const char* text : {"没有回音", "也没有回音"}) d.phone.link->Send(text, d.mac.Id());
    d.cloud->LoseWaiting();
    d.cloud->SetOffline(true);
    d.phone.link->Send("刚写的", d.mac.Id());
    d.cloud->SetOffline(false);
    Pass(kHour, {&d.phone});
    d.phone.link->Refresh();
    const auto sent = d.cloud->sent();
    const auto outbox = d.phone.storage.Outbox();
    const auto& kept = outbox.entries();
    REQUIRE(kept.size() == 3 && sent.size() >= 3);
    CHECK(sent[sent.size() - 3] == kept[2].envelope);
    CHECK(sent[sent.size() - 2] == kept[0].envelope);
    CHECK(sent[sent.size() - 1] == kept[1].envelope);
}

TEST(delivery, WhatCannotBeSentDoesNotHoldBackTheRest) {
    PairedDevices d;
    const TestDevice second(d.cloud, Platform::Ios, "第二台");
    Pair(d.mac, second);
    d.cloud->SetOffline(true);
    CHECK_EQ(d.mac.link->Send("给不在的", d.phone.Id()).device_name, "测试 iPhone");
    CHECK_EQ(d.mac.link->Send("给第二台", second.Id()).device_name, "第二台");
    d.cloud->SetOffline(false);
    d.cloud->EndSession(d.phone.connection->session);
    d.mac.link->Refresh();
    const auto transfers = d.mac.State().transfers;
    REQUIRE(transfers.size() == 2);
    CHECK(transfers[0].state == TransferState::Sent && transfers[0].device_name == "第二台");
    CHECK(transfers[1].state == TransferState::Failed && transfers[1].failure == TransferFailure::RecipientAway && transfers[1].device_name == "测试 iPhone");
    second.link->Refresh();
    CHECK_EQ(second.inbox->texts(), Names{"给第二台"});
}

TEST(delivery, WithoutAMembershipNothingIsTriedOverAndOver) {
    PairedDevices d;
    d.phone.link->Send("还能收", d.mac.Id());
    d.cloud->SetMember(false);
    const int before = d.mac.connection->sends();
    for (int round = 0; round < 5; ++round) {
        d.mac.link->Refresh();
        Pass(kHour, {&d.mac});
    }
    CHECK_EQ(d.mac.inbox->texts(), Names{"还能收"});
    CHECK_EQ(d.mac.connection->sends(), before);
    d.cloud->SetMember(true);
    d.mac.link->Refresh();
    d.phone.link->Refresh();
    CHECK_EQ(d.phone.transfers(), States{TransferState::Delivered});
}

// The lock

/// Nothing that takes its time may happen while a process holds the lock both share, or the other
/// one is kept waiting.
TEST(delivery, TheLockIsFreeWhileTheAppTakesItsTime) {
    PairedDevices d({{synced_settings::kSpeakTranslation, SettingValue::Flag(true)}});
    const auto keyboard = d.phone.SameDevice();
    d.phone.inbox->Hold();
    d.mac.link->Send("慢慢收", d.phone.Id());
    {
        auto fetching = Meanwhile([&] { d.phone.link->Refresh(); });
        CHECK(Eventually([&] { return d.phone.inbox->held() == 1; }));
        CHECK(d.phone.IsLockFree());
        CHECK_EQ(SendRefusal([&] { keyboard.link->Send("不用等", d.mac.Id()); }), std::optional<DeviceSendError::Kind>());
        d.phone.inbox->Release();
    }
    std::atomic<bool> is_applied{false};
    d.phone.settings->OnNextApply([&] {
        CHECK(d.phone.IsLockFree());
        is_applied = true;
    });
    d.mac.link->SetSync(true);
    d.phone.link->SetSync(true);
    d.mac.link->Refresh();
    d.phone.link->Refresh();
    CHECK_MSG(is_applied, "settings are changed without the lock");
}

/// What the app and the keyboard change at the same moment is all kept.
TEST(delivery, TwoProcessesDoNotOverwriteEachOther) {
    PairedDevices d;
    // Another process has read what is stored and is about to change it.
    auto lock = d.phone.storage.Lock({});
    auto theirs = d.phone.Vault();
    auto renaming = Meanwhile([&] { d.phone.link->Rename("这边改的名字"); });
    Sleep(0.3);
    theirs.Remove(d.mac.Id(), std::nullopt);
    d.phone.storage.Save(theirs);
    lock.reset();
    renaming.get();
    const auto stored = d.phone.Vault();
    CHECK_EQ(stored.name, "这边改的名字");
    CHECK(stored.removed() == Ids{d.mac.Id()});
    CHECK(stored.peers().empty());
}

// Registering

TEST(delivery, ManyWhoAskAtOnceRegisterOnce) {
    const auto cloud = std::make_shared<MemoryDeviceCloud>();
    const TestDevice phone(cloud, Platform::Ios, "手机");
    // Long enough for all the others to have asked as well.
    phone.connection->OnNextRegistration([] { Sleep(0.5); });
    {
        std::vector<std::future<void>> all;
        for (int round = 0; round < 6; ++round) {
            all.push_back(Meanwhile([&] { phone.link->LoadDevices(); }));
            all.push_back(Meanwhile([&] { phone.link->ShowCode(); }));
        }
    }
    CHECK_EQ(phone.connection->registrations(), 1);
    CHECK(!phone.problem());
    phone.link->ClosePairing();
}

/// As when the app comes to the front right after the user has signed in: the connection and the app
/// both register. The first to hear that the device was removed makes new keys, and the other must
/// not throw those away again.
TEST(delivery, ARemovedPhoneThatSignsInAgainIsOneNewDevice) {
    PairedDevices d;
    const auto gone = d.phone.Id();
    d.mac.link->Remove(gone);
    const auto back = d.phone.SignedInAgain(d.cloud);
    CHECK_MSG(!back.Vault().peers().empty(), "it does not know yet, and opens a connection");
    // Slow enough for both to be under way.
    back.connection->OnNextRegistration([] { Sleep(0.5); });
    back.link->Start();
    EVENTUALLY(back.connection->registrations() == 1);
    back.link->AccountChanged();

    CHECK(!back.problem());
    const auto own = back.Id();
    Ids phones;
    for (const auto& [id, stored] : d.cloud->devices())
        if (stored.record.platform() == Platform::Ios) phones.push_back(id);
    CHECK(phones == Ids{own});
    CHECK(own != gone);
    CHECK_EQ_MSG(back.connection->registrations(), 2, "once with the keys that were removed, once with the new ones");
    back.link->Stop();
    Pair(d.mac, back);
}

TEST(delivery, ANumberFarAheadIsNotFollowed) {
    const TestDevice phone(std::make_shared<MemoryDeviceCloud>(), Platform::Ios, "手机");
    for (const std::uint64_t claimed : {std::uint64_t{UINT64_MAX}, std::uint64_t{INT64_MAX}, std::uint64_t{1'000'010}}) {
        phone.connection->ClaimRecord(claimed);
        phone.link->LoadDevices();
        CHECK(phone.State().problem == (DeviceLinkProblem{ProblemKind::Service, CloudError::StaleRecord(claimed)}));
        CHECK(phone.Vault().sequence < 10);
    }
    // A count that was really lost, as with a backup.
    phone.connection->ClaimRecord(900'000);
    phone.link->LoadDevices();
    CHECK(!phone.problem());
    CHECK_EQ(phone.Vault().sequence, 900'001u);
}

} // namespace xsime::service::testing
