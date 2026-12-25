// Two or three devices of one account over a service in memory: pairing, texts, removal.
#include "../device_link_text.hpp"
#include "../private_file.hpp"
#include "../text.hpp"
#include "link_fakes.hpp"

namespace xsime::service::testing {
namespace {
using Status = LinkedDevice::Status;
using Names = std::vector<std::string>;
using States = std::vector<TransferState>;
using Statuses = std::vector<Status>;
using Ids = std::vector<DeviceId>;
using SendKind = DeviceSendError::Kind;

std::shared_ptr<MemoryDeviceCloud> NewCloud() { return std::make_shared<MemoryDeviceCloud>(); }

Names NamesOf(const std::vector<LinkedDevice>& devices) {
    Names out;
    for (const auto& device : devices) out.push_back(device.name);
    return out;
}
std::vector<Platform> PlatformsOf(const std::vector<LinkedDevice>& devices) {
    std::vector<Platform> out;
    for (const auto& device : devices) out.push_back(device.platform);
    return out;
}
Ids IdsOf(const std::vector<LinkedDevice>& devices) {
    Ids out;
    for (const auto& device : devices) out.push_back(device.id);
    return out;
}
Ids RecipientsOf(const std::vector<DeviceVault::Notice>& notices) {
    Ids out;
    for (const auto& notice : notices) out.push_back(notice.recipient);
    return out;
}
Names Numbered(int count) {
    Names out;
    for (int number = 0; number < count; ++number) out.push_back("第 " + std::to_string(number) + " 条");
    return out;
}
RecordLookup Always(const DeviceRecord& record) {
    return [record](const DeviceId&) { return record; };
}
} // namespace

// Pairing

TEST(link, PairingAndTextsBothWays) {
    PairedDevices d;
    CHECK_EQ(NamesOf(d.mac.State().devices), Names{"测试 iPhone"});
    CHECK_EQ(d.mac.statuses(), Statuses{Status::Paired});
    CHECK_EQ(d.mac.State().Phones().size(), 1u);
    CHECK_EQ(PlatformsOf(d.phone.State().devices), std::vector<Platform>{Platform::MacOs});

    const auto sent = d.phone.link->Send("你好，Mac 👋", d.mac.Id(), "标题");
    CHECK_EQ(sent.state, TransferState::Sent);
    d.mac.link->Refresh();
    const auto received = d.mac.inbox->all();
    REQUIRE(received.size() == 1);
    CHECK_EQ(received[0].text, "你好，Mac 👋");
    CHECK_EQ(received[0].title, "标题");
    CHECK_EQ(received[0].device_name, "测试 iPhone");
    CHECK(received[0].device == d.phone.Id());
    d.phone.link->Refresh();
    CHECK_EQ(d.phone.transfers(), States{TransferState::Delivered});

    d.mac.link->Send("回一条", d.phone.Id());
    d.phone.link->Refresh();
    CHECK_EQ(d.phone.inbox->texts(), Names{"回一条"});

    // Nothing is left at the service, and nothing it saw contains a text.
    std::size_t waiting = 0;
    for (const auto& [device, items] : d.cloud->waiting()) waiting += items.size();
    CHECK_EQ_MSG(waiting, 1u, "only the receipt of the last text");
    for (const char* text : {"你好", "标题", "回一条"}) {
        for (const auto& bytes : d.cloud->sent()) CHECK(bytes.find(text) == Bytes::npos);
        for (const TestDevice* device : {&d.mac, &d.phone})
            for (const auto& file : std::filesystem::directory_iterator(device->storage.directory()))
                CHECK_MSG(ReadPrivateFile(file.path()).value_or("").find(text) == Bytes::npos, "a file holds a text");
    }
}

TEST(link, TheUserHasToAllowIt) {
    const auto cloud = NewCloud();
    const TestDevice mac(cloud, Platform::MacOs, "Mac"), phone(cloud, Platform::Ios, "手机");
    const auto code = mac.ShowCode();
    phone.link->Scan(code);
    EVENTUALLY(mac.IsAskedAbout(phone));
    CHECK(mac.State().devices.empty());
    mac.link->DeclinePairing();
    EVENTUALLY(phone.PairingFailure() == FailureKind::Declined);
    CHECK(mac.State().devices.empty() && phone.State().devices.empty());
    // The code is used up.
    phone.link->Scan(code);
    Sleep(0.2);
    CHECK_EQ(mac.pairing(), PairingKind::Idle);
    phone.link->ClosePairing();
}

TEST(link, NothingIsSentToAPhoneThatHasNotConfirmed) {
    const auto cloud = NewCloud();
    const TestDevice mac(cloud, Platform::MacOs, "Mac"), phone(cloud, Platform::Ios, "手机");
    phone.link->Scan(mac.ShowCode());
    EVENTUALLY(mac.IsAskedAbout(phone));
    phone.link->ClosePairing();
    mac.link->AllowPairing();
    CHECK_EQ(mac.statuses(), Statuses{Status::Waiting});
    CHECK(mac.State().Phones().empty());
    const auto before = cloud->sent().size();
    const auto id = phone.Id();
    CHECK_EQ(SendRefusal([&] { mac.link->Send("给谁？", id); }), std::optional(SendKind::NotConfirmed));
    CHECK_EQ(cloud->sent().size(), before);
    mac.link->ClosePairing();
}

TEST(link, ASecondDeviceWithTheSameCodeUndoesThePairing) {
    const auto cloud = NewCloud();
    const TestDevice mac(cloud, Platform::MacOs, "Mac"), phone(cloud, Platform::Ios, "手机"), other(cloud, Platform::Ios, "别人的");
    const auto code = mac.ShowCode();
    phone.link->Scan(code);
    EVENTUALLY(mac.IsAskedAbout(phone));
    mac.link->AllowPairing();
    EVENTUALLY(mac.IsPairedWith("手机"));
    mac.link->ClosePairing();
    other.link->Scan(code);
    mac.link->Refresh();
    EVENTUALLY(mac.PairingFailure() == FailureKind::CodeSeenElsewhere);
    CHECK(mac.State().devices.empty());
    // Undone, and not removed: the phone that was allowed may well be the user's own.
    CHECK(mac.Vault().removed().empty());
    CHECK(mac.Vault().removals_to_report.empty());
    // Both hear why, also the one that had been told yes.
    EVENTUALLY(other.PairingFailure() == FailureKind::CodeSeenElsewhere);
    phone.link->ClosePairing();
    phone.link->Refresh();
    CHECK_EQ(phone.PairingFailure(), std::optional(FailureKind::CodeSeenElsewhere));
    CHECK_MSG(phone.State().devices.empty(), "the phone does not go on trusting the computer");
    CHECK(cloud->removed().empty());
    CHECK_EQ_MSG(cloud->devices().size(), 3u, "all of them stay in the account");
    Pair(mac, phone);
}

TEST(link, ASecondDeviceBeforeTheAnswerCancelsThePairing) {
    const auto cloud = NewCloud();
    const TestDevice mac(cloud, Platform::MacOs, "Mac"), phone(cloud, Platform::Ios, "手机"), other(cloud, Platform::Ios, "别人的");
    const auto code = mac.ShowCode();
    other.link->Scan(code);
    EVENTUALLY(mac.IsAskedAbout(other));
    phone.link->Scan(code);
    EVENTUALLY(mac.PairingFailure() == FailureKind::CodeSeenElsewhere);
    mac.link->AllowPairing();
    CHECK_MSG(mac.State().devices.empty(), "allowing after that does nothing");
    for (const TestDevice* guest : {&other, &phone}) EVENTUALLY(guest->PairingFailure() == FailureKind::CodeSeenElsewhere);
}

/// A phone that has not answered may be removed from the list. Nobody else has heard of it, so
/// nobody has to be told, and it may be paired again.
TEST(link, TakingBackAPhoneThatHasNotAnswered) {
    PairedDevices d;
    const TestDevice phone(d.cloud, Platform::Ios, "手机");
    phone.link->Scan(d.mac.ShowCode());
    EVENTUALLY(d.mac.IsAskedAbout(phone));
    // Its hello is lost, so the computer still waits for it.
    phone.connection->LoseSends(true);
    d.mac.link->AllowPairing();
    d.mac.link->ClosePairing();
    EVENTUALLY(phone.IsPairedWith("测试 Mac"));
    phone.link->ClosePairing();
    Rest({&d.mac, &phone});
    const auto id = phone.Id();
    {
        const auto vault = d.mac.Vault();
        REQUIRE(vault.FindPeer(id));
        CHECK(!vault.FindPeer(id)->confirmed);
    }
    d.mac.link->Remove(id);
    const auto vault = d.mac.Vault();
    CHECK(!vault.FindPeer(id));
    CHECK(vault.removed().empty() && vault.notices().empty() && vault.removals_to_report.empty());
    CHECK(d.cloud->removed().empty());
    CHECK_MSG(d.cloud->devices().count(id) == 1, "it stays signed in");

    // The phone is told as well, and does not go on trusting the computer.
    phone.link->Refresh();
    CHECK(phone.State().devices.empty());
    CHECK_EQ(phone.PairingFailure(), std::optional(FailureKind::Declined));
    CHECK(d.mac.Vault().FindPeer(d.phone.Id()));
    phone.connection->LoseSends(false);
    Pair(d.mac, phone);
}

/// Somebody who is not there must not leave the phone waiting, nor the question open.
TEST(link, AQuestionNobodyAnswersIsANo) {
    const auto cloud = NewCloud();
    const TestDevice mac(cloud, Platform::MacOs, "Mac"), phone(cloud, Platform::Ios, "手机");
    phone.link->Scan(mac.ShowCode());
    EVENTUALLY(mac.IsAskedAbout(phone));
    EVENTUALLY(mac.PairingFailure() == FailureKind::Expired);
    EVENTUALLY(phone.PairingFailure() == FailureKind::Declined);
    mac.link->AllowPairing();
    CHECK(mac.State().devices.empty());

    // Closing the page, or showing another code, while the question is open is a no too.
    for (const bool shows : {false, true}) {
        phone.link->Scan(mac.ShowCode());
        EVENTUALLY(mac.IsAskedAbout(phone));
        if (shows) mac.link->ShowCode();
        else mac.link->ClosePairing();
        EVENTUALLY(phone.PairingFailure() == FailureKind::Declined);
        mac.link->ClosePairing();
    }
    // And a code that is not shown any more is no good.
    const auto code = mac.ShowCode();
    mac.link->ClosePairing();
    phone.link->Scan(code);
    mac.link->Refresh();
    CHECK_EQ(mac.pairing(), PairingKind::Idle);
    phone.link->ClosePairing();
}

TEST(link, PairingFailures) {
    const auto cloud = NewCloud();
    const TestDevice mac(cloud, Platform::MacOs, "Mac"), phone(cloud, Platform::Ios, "手机");
    phone.link->Scan("https://xsime.com");
    CHECK_EQ(phone.PairingFailure(), std::optional(FailureKind::NotACode));
    CHECK_MSG(!phone.storage.Vault(), "a wrong picture does not make a device");

    // A computer in another account.
    const TestDevice elsewhere(NewCloud(), Platform::MacOs, "Mac");
    phone.link->Scan(elsewhere.ShowCode());
    CHECK_EQ(phone.PairingFailure(), std::optional(FailureKind::OtherAccount));

    // Clocks that are too far apart, whichever of them is wrong, by an hour or a month.
    for (const double offset : {3'600., -3'600., 30 * 86'400., -30 * 86'400.}) {
        for (const TestDevice* wrong : {&phone, &mac}) {
            wrong->clock->SetOffset(offset);
            phone.link->Scan(mac.ShowCode());
            EVENTUALLY(phone.PairingFailure() == FailureKind::ClocksDiffer);
            EVENTUALLY(mac.PairingFailure() == FailureKind::ClocksDiffer);
            wrong->clock->SetOffset(0);
        }
    }

    // Members only.
    cloud->SetMember(false);
    mac.link->ShowCode();
    CHECK(mac.State().pairing == DevicePairingState::Failed({FailureKind::Service, CloudError(ErrorKind::Membership)}));
    elsewhere.link->ClosePairing();
}

// What is not taken

TEST(link, OnlyPairedDevicesAreHeard) {
    PairedDevices d;
    const TestDevice stranger(d.cloud, Platform::Ios, "同账号的陌生设备");
    stranger.link->LoadDevices();
    CHECK_EQ(NamesOf(d.mac.State().devices), Names{"测试 iPhone"});
    d.mac.link->LoadDevices();
    CHECK_EQ_MSG(NamesOf(d.mac.State().unpaired), Names{"同账号的陌生设备"}, "listed, not trusted");

    // The stranger knows the Mac's record from the service's list and seals to it properly.
    const auto envelope = Envelope::Seal(DeviceMessage::Text("", "混进来"), stranger.Identity(), d.mac.OwnRecord(), Now());
    d.cloud->Inject(envelope.bytes, d.mac.Id(), stranger.Id());
    d.mac.link->Refresh();
    CHECK(d.mac.inbox->texts().empty());
    CHECK_EQ_MSG(d.cloud->WaitingFor(d.mac.Id()), 0u, "dropped, and gone from the service");
    CHECK_EQ_MSG(d.cloud->WaitingFor(stranger.Id()), 0u, "a stranger gets no answer");
    const auto id = d.mac.Id();
    CHECK_EQ(SendRefusal([&] { stranger.link->Send("x", id); }), std::optional(SendKind::NotPaired));
}

TEST(link, ReplaysAreDroppedAlsoAfterARestart) {
    PairedDevices d;
    d.phone.link->Send("一次", d.mac.Id());
    const auto envelope = d.cloud->sent().back();
    d.mac.link->Refresh();
    for (int round = 0; round < 3; ++round) {
        d.cloud->Inject(envelope, d.mac.Id(), d.phone.Id());
        d.mac.link->Refresh();
    }
    const auto restarted = d.mac.Restarted();
    d.cloud->Inject(envelope, d.mac.Id(), d.phone.Id());
    restarted.link->Refresh();
    CHECK_EQ(d.mac.inbox->texts(), Names{"一次"});
    CHECK(restarted.inbox->texts().empty());
}

TEST(link, ALostReplayLogDoesNotForgetWhatWasSeen) {
    PairedDevices d;
    d.phone.link->Send("一次", d.mac.Id());
    const auto envelope = d.cloud->sent().back();
    d.mac.link->Refresh();
    const auto file = d.mac.storage.directory() / "seen-v1";
    std::filesystem::remove(file);
    d.cloud->Inject(envelope, d.mac.Id(), d.phone.Id());
    d.mac.link->Refresh();
    CHECK_EQ_MSG(d.mac.inbox->texts().size(), 1u, "it may have been seen before the log was started");

    // One that is there and cannot be read now stops everything, and nothing is lost at the service.
    std::filesystem::remove(file);
    std::filesystem::create_directory(file);
    d.phone.link->Send("两次", d.mac.Id());
    d.mac.link->Refresh();
    CHECK_EQ(d.mac.inbox->texts().size(), 1u);
    CHECK_EQ(d.cloud->WaitingFor(d.mac.Id()), 1u);
    CHECK_EQ(d.mac.problem(), std::optional(ProblemKind::Storage));
}

TEST(link, WhatWasSentBeforeTheFirstMessageArrivesIsTaken) {
    PairedDevices d;
    d.mac.link->Send("一小时前", d.phone.Id());
    d.phone.clock->SetOffset(3'600);
    d.phone.link->Refresh();
    CHECK_EQ(d.phone.inbox->texts(), Names{"一小时前"});
}

TEST(link, ReplayLog) {
    const auto id = [](std::uint64_t number) {
        ByteWriter writer{Bytes(8, '\0')};
        writer.Integer(number);
        return writer.data();
    };
    const auto fresh_id = [] { return DeviceIdentity::Create().id(); };
    CHECK_MSG(DeviceReplayLog(0).Covers(1), "made with the keys: nothing came before");
    DeviceReplayLog log(1'000'000);
    CHECK_MSG(!log.Covers(1'000'600), "a clock may run ten minutes ahead");
    CHECK(log.Covers(1'000'601));

    // Started while the clock ran ahead. Once that is put right, texts are not older than it for days.
    CHECK_MSG(!log.FollowClock(999'400), "within what clocks may differ");
    CHECK(log.FollowClock(999'399));
    CHECK_EQ(log.created(), 999'399u);

    log = DeviceReplayLog(0);
    const auto device = fresh_id();
    log.Record(id(0), 1'100'000, DeviceReceipt::Accepted(), true, 1'000'000);
    log.Record(id(5), 1'100'000, DeviceReceipt::Rejected(DeviceReceipt::Reason::TooLarge), false, 1'000'000);
    log.Record(id(6), 1'100'000, std::nullopt, false, 1'000'000);
    CHECK(log.Refuses(device, 1'000'000));
    REQUIRE(log.Find(id(5)));
    CHECK(log.Find(id(5))->receipt == DeviceReceipt::Rejected(DeviceReceipt::Reason::TooLarge));
    const auto bytes = log.Encode();
    CHECK(DeviceReplayLog::Decode(bytes) == log);
    CHECK_REFUSED(DeviceReplayLog::Decode(bytes.substr(0, bytes.size() - 1)));
    CHECK_REFUSED(DeviceReplayLog::Decode(""));

    // One answer has to do for an hour.
    CHECK(log.IsAnswered(id(0), 1'003'599));
    CHECK(!log.IsAnswered(id(0), 1'003'600));
    CHECK_MSG(!log.IsAnswered(id(0), 999'999), "the clock has been put right since");
    CHECK(!log.IsAnswered(id(6), 1'000'000));
    CHECK(!log.Refuses(device, 1'003'599));
    CHECK_MSG(log.Refuses(fresh_id(), 1'003'599), "each device on its own");
    CHECK(log.Refuses(device, 1'003'600));

    // Cleared away a day after it expired, and refused all the same, even when the clock is set back.
    log.Record(id(1), 3'000'000, std::nullopt, false, 1'100'000 + 86'401);
    CHECK(!log.Find(id(0)));
    CHECK(log.HasDropped(1'100'000));
    CHECK(!log.HasDropped(1'100'001));

    // As full as it gets, and one more: the one that expires first makes room.
    constexpr auto kMost = DeviceReplayLog::kMaximumEntries;
    ByteWriter full{Bytes("XSR")};
    full.Integer(std::uint8_t{1});
    full.Integer(std::uint64_t{0});
    full.Integer(std::uint64_t{0});
    full.Integer(static_cast<std::uint32_t>(kMost));
    for (std::uint64_t number = 0; number < kMost; ++number) {
        full.Raw(id(number));
        full.Integer(std::uint64_t{4'000'000} + number);
        full.Integer(std::uint16_t{0});
        full.Integer(std::uint64_t{0});
    }
    full.Integer(std::uint16_t{0});
    log = DeviceReplayLog::Decode(full.data());
    CHECK_EQ(log.entries().size(), kMost);
    log.Record(id(kMost), 5'000'000, std::nullopt, false, 1'200'000);
    CHECK_EQ(log.entries().size(), kMost);
    CHECK(!log.Find(id(0)));
    CHECK(log.HasDropped(4'000'000));
    CHECK(!log.HasDropped(4'000'001));
}

/// Slow or fast: what does not fit this device's clock stays at the service, and comes in once the
/// clock is right.
TEST(link, AWrongClockLosesNothing) {
    for (const double offset : {-1'200., 30 * 86'400.}) {
        PairedDevices d;
        d.phone.link->Send("等时间改对", d.mac.Id());
        d.mac.clock->SetOffset(offset);
        d.mac.link->Refresh();
        CHECK_EQ(d.mac.problem(), std::optional(ProblemKind::Clock));
        CHECK(d.mac.inbox->texts().empty());
        CHECK_EQ_MSG(d.cloud->WaitingFor(d.mac.Id()), 1u, "not acknowledged");
        // It does not hide what comes after it. Sent a while later, this one fits a slow clock.
        d.cloud->SetInboxPage(1);
        d.mac.clock->SetOffset(0);
        d.phone.link->Send("后来的", d.mac.Id());
        d.mac.link->Refresh();
        CHECK(!d.mac.problem());
        CHECK_EQ(d.mac.inbox->texts(), (Names{"等时间改对", "后来的"}));
    }
}

TEST(link, WhatDoesNotFitTheClockDoesNotHideWhatIsBehindIt) {
    PairedDevices d;
    d.cloud->SetInboxPage(2);
    // Signed by the phone, and written by a clock that runs an hour ahead of all others.
    const auto id = d.mac.Id();
    for (int round = 0; round < 5; ++round)
        d.cloud->Inject(Envelope::Seal(DeviceMessage::Text("", "早了"), d.phone.Identity(), d.mac.OwnRecord(), Now() + 3'600).bytes, id, d.phone.Id());
    d.phone.link->Send("正好", id);
    d.mac.link->Refresh();
    CHECK_EQ(d.mac.inbox->texts(), Names{"正好"});
    CHECK_EQ(d.mac.problem(), std::optional(ProblemKind::Clock));
    CHECK_EQ(d.cloud->WaitingFor(id), 5u);
}

TEST(link, RefusalsReachTheSender) {
    PairedDevices d;
    for (const auto& [answer, expected] : {std::pair(DeviceInboxAnswer::TooLarge, TransferState::TooLong), {DeviceInboxAnswer::Blocked, TransferState::Blocked}}) {
        d.mac.inbox->Set(answer);
        d.phone.link->Send("x", d.mac.Id());
        d.mac.link->Refresh();
        d.phone.link->Refresh();
        CHECK_EQ(d.phone.transfers().front(), expected);
    }
    // A message of a kind this version does not know, and one that is not well formed.
    const auto recipient = d.phone.Vault().RecordOf(d.mac.Id());
    REQUIRE(recipient.has_value());
    const auto now = Seconds(Now());
    for (const auto& [start, reason] :
         {std::pair(Bytes("\x63\x01\x02"), DeviceReceipt::Reason::Unsupported), {Bytes("\x01\0\0\0\0\0\0\0", 8), DeviceReceipt::Reason::Invalid}}) {
        Bytes plaintext = start;
        plaintext.resize(DeviceMessage::kBlock);
        const auto sealed = Envelope::Seal(plaintext, d.phone.Identity(), *recipient, TheCrypto().Random(16), now, now + 60, TheCrypto().Random(32));
        d.cloud->Inject(sealed.bytes, d.mac.Id(), d.phone.Id());
        d.mac.link->Refresh();
        const auto opened = Envelope::Authenticate(d.cloud->sent().back(), d.phone.Id(), Always(*recipient), Now()).Open(d.phone.Identity());
        CHECK(opened == DeviceMessage::Receipt(sealed.id, DeviceReceipt::Rejected(reason)));
    }
}

// Delivery

TEST(link, AFullInboxLeavesTheTextAtTheService) {
    PairedDevices d;
    d.mac.inbox->Set(DeviceInboxAnswer::Later);
    d.phone.link->Send("等位子", d.mac.Id());
    d.mac.link->Refresh();
    CHECK_EQ(d.cloud->WaitingFor(d.mac.Id()), 1u);
    d.phone.link->Refresh();
    CHECK_EQ_MSG(d.phone.transfers(), States{TransferState::Sent}, "no receipt before it is on disk");
    d.mac.inbox->Set(DeviceInboxAnswer::Accepted);
    d.mac.link->InboxHasRoom();
    d.phone.link->Refresh();
    CHECK_EQ(d.mac.inbox->texts(), Names{"等位子"});
    CHECK_EQ(d.phone.transfers(), States{TransferState::Delivered});
}

TEST(link, TextsThatHaveToWaitDoNotHideWhatIsBehindThem) {
    PairedDevices d;
    d.mac.inbox->Set(DeviceInboxAnswer::Later);
    // More than one page of them.
    d.cloud->SetInboxPage(3);
    for (const auto& text : Numbered(7)) d.phone.link->Send(text, d.mac.Id());
    d.mac.link->Refresh();
    const TestDevice second(d.cloud, Platform::Ios, "第二台手机");
    second.link->Scan(d.mac.ShowCode());
    EVENTUALLY(d.mac.IsAskedAbout(second));
    d.mac.link->DeclinePairing();
    d.mac.inbox->Set(DeviceInboxAnswer::Accepted);
    d.mac.link->InboxHasRoom();
    EVENTUALLY(d.mac.inbox->texts() == Numbered(7));
    const auto id = d.mac.Id();
    EVENTUALLY(d.cloud->WaitingFor(id) == 0);
}

TEST(link, SendingAgainSendsTheSameBytes) {
    PairedDevices d;
    d.cloud->SetOffline(true);
    CHECK_EQ(d.phone.link->Send("离线写的", d.mac.Id()).state, TransferState::Waiting);
    const auto sealed = [&] { return d.phone.storage.Outbox().entries().at(0).envelope; };
    const auto first = sealed();
    CHECK(first.has_value());
    d.phone.link->Refresh();
    CHECK(sealed() == first);
    d.cloud->SetOffline(false);
    const auto restarted = d.phone.Restarted();
    restarted.link->Refresh();
    CHECK(d.cloud->sent().back() == first);
    d.mac.link->Refresh();
    CHECK_EQ(d.mac.inbox->texts(), Names{"离线写的"});
}

TEST(link, SendingLimits) {
    PairedDevices d;
    const auto id = d.mac.Id();
    const auto failure = [&](const std::string& text) { return SendRefusal([&] { d.phone.link->Send(text, id); }); };
    std::string longest;
    for (int count = 0; count < 20'000; ++count) longest += "字";
    CHECK_EQ(failure(" \n"), std::optional(SendKind::Empty));
    CHECK_EQ(failure(std::string(20'001, 'a')), std::optional(SendKind::TooLong));
    CHECK_EQ(failure(longest), std::optional<SendKind>());
    d.cloud->SetMember(false);
    CHECK_EQ(failure("x"), std::optional(SendKind::Membership));

    // Receiving does not need a membership; the receipt waits until there is one.
    d.mac.link->Refresh();
    CHECK_EQ(d.mac.inbox->texts().size(), 1u);
    d.phone.link->Refresh();
    CHECK_EQ(d.phone.transfers(), States{TransferState::Sent});
    d.cloud->SetMember(true);
    d.mac.link->Refresh();
    d.phone.link->Refresh();
    CHECK_EQ(d.phone.transfers(), States{TransferState::Delivered});
}

TEST(link, TheAppAndItsKeyboardAreOneDevice) {
    PairedDevices d;
    const auto keyboard = d.phone.SameDevice();
    for (const auto& text : Numbered(12)) d.mac.link->Send(text, d.phone.Id());
    {
        std::vector<std::future<void>> rounds;
        for (const TestDevice* device : {&d.phone, &keyboard, &d.phone, &keyboard}) rounds.push_back(Meanwhile([device] { device->link->Refresh(); }));
    }
    d.phone.link->Refresh();
    auto texts = d.phone.inbox->texts(), expected = Numbered(12);
    std::sort(texts.begin(), texts.end());
    std::sort(expected.begin(), expected.end());
    CHECK_EQ_MSG(texts, expected, "each exactly once");
    keyboard.link->Send("从键盘发", d.mac.Id());
    d.mac.link->Refresh();
    CHECK_EQ(d.mac.inbox->texts(), Names{"从键盘发"});
}

TEST(link, AStrangersReceiptCountsForNothing) {
    using Entry = DeviceOutbox::State::Type;
    const auto to = DeviceIdentity::Create().id(), other = DeviceIdentity::Create().id();
    const WallTime now = 1'800'000'000;
    const Bytes id = TheCrypto().Random(16);
    DeviceOutbox outbox;
    outbox.Add({id, to, static_cast<std::uint64_t>(now) + 60, "1"}, DeviceOutbox::Kind::Text(), now);
    outbox.Tried(id, true, std::nullopt, now);
    CHECK_MSG(outbox.entries()[0].envelope.has_value(), "it may have to be sent again");
    outbox.Receive(DeviceReceipt::Accepted(), id, other);
    outbox.Receive(DeviceReceipt::Accepted(), TheCrypto().Random(16), to);
    outbox.Receive(DeviceReceipt(), id, to);
    CHECK_EQ(outbox.entries()[0].state.type, Entry::Sent);
    CHECK(outbox.Receive(DeviceReceipt::Accepted(), id, to) == DeviceOutbox::Kind::Text());
    CHECK_MSG(!outbox.entries()[0].envelope, "nothing is kept once it has arrived");
    CHECK(!outbox.Receive(DeviceReceipt::Rejected(DeviceReceipt::Reason::Blocked), id, to));
    CHECK_EQ_MSG(outbox.entries()[0].state.type, Entry::Accepted, "the first one stands");
    outbox.Prune(now + 86'401);
    CHECK(outbox.entries().empty());
}

TEST(link, AConnectedDeviceHearsAtOnce) {
    PairedDevices d;
    d.mac.link->Start();
    EVENTUALLY(d.cloud->ListenerCount() == 1);
    d.phone.link->Send("马上到", d.mac.Id());
    EVENTUALLY(d.mac.inbox->texts() == Names{"马上到"});
    d.cloud->SetOffline(true);
    d.cloud->SetOffline(false);
    d.phone.link->Send("断线以后", d.mac.Id());
    EVENTUALLY(d.mac.inbox->texts().size() == 2);
    d.mac.link->Stop();
    EVENTUALLY(d.cloud->ListenerCount() == 0);
}

/// As when an app has been updated and its old copy still runs. The service gives a sign-in one
/// connection, and two that took it back from each other would do so for ever.
TEST(link, AConnectionThatAnotherProcessTookIsLeftToIt) {
    PairedDevices d;
    const auto other = d.mac.SameDevice();
    const auto streams = [&] { return d.mac.connection->streams(); };
    d.mac.link->Start();
    EVENTUALLY(d.cloud->ListenerCount() == 1);
    const int before = streams();
    other.link->Start();
    EVENTUALLY(streams() == before + 1);
    // Forty times what it waits after a connection that broke.
    Sleep(0.6);
    CHECK_EQ_MSG(streams(), before + 1, "it was taken back");
    // The other one may be gone: this one asks now and then.
    other.link->Stop();
    for (std::size_t count = 1; count <= 2; ++count) {
        d.phone.link->Send("过一会儿到", d.mac.Id());
        EVENTUALLY(d.mac.inbox->texts().size() == count);
    }
    CHECK_EQ_MSG(streams(), before + 1, "asking does not take it either");
    // The user is back at this one.
    d.mac.link->Refresh();
    EVENTUALLY(d.cloud->ListenerCount() == 1);
    // So is an app that comes to the front.
    other.link->Start();
    EVENTUALLY(streams() == before + 3);
    d.mac.link->Stop();
    d.mac.link->Start();
    EVENTUALLY(streams() == before + 4);
    d.mac.link->Stop();
    other.link->Stop();
    EVENTUALLY(d.cloud->ListenerCount() == 0);
}

/// As when an app is left and opened again at once, while a text is coming in: the connection from
/// before is still busy with it when the next one takes its place.
TEST(link, AConnectionFromBeforeDoesNotEndTheNextOne) {
    PairedDevices d;
    const auto streams = [&] { return d.mac.connection->streams(); };
    d.mac.link->Start();
    EVENTUALLY(d.cloud->ListenerCount() == 1);
    Rest({&d.mac});
    const int before = streams();
    d.mac.connection->OnNextSend([&] {
        d.mac.link->Stop();
        d.mac.link->Start();
        CHECK(Eventually([&] { return streams() == before + 1; }));
        Sleep(0.05);
    });
    for (const char* text : {"正在收", "马上到", "也马上到"}) {
        d.phone.link->Send(text, d.mac.Id());
        const auto has_it = [&] {
            const auto texts = d.mac.inbox->texts();
            return !texts.empty() && texts.back() == text;
        };
        EVENTUALLY(has_it());
        Rest({&d.mac});
    }
    CHECK_EQ_MSG(d.cloud->ListenerCount(), 1u, "it closed the connection it had just opened");
    CHECK_EQ(streams(), before + 1);
    d.mac.link->Stop();
}

TEST(link, AFailedFetchIsTriedAgainWhileTheConnectionStands) {
    PairedDevices d;
    d.mac.link->Start();
    EVENTUALLY(d.cloud->ListenerCount() == 1);
    EVENTUALLY(!d.mac.problem());
    d.mac.connection->BreakInbox(1);
    d.phone.link->Send("晚一点到", d.mac.Id());
    EVENTUALLY(d.mac.inbox->texts() == Names{"晚一点到"});
    d.mac.link->Stop();
}

/// One event comes for each text. That of the second arrives while the receipt for the first is on
/// its way.
TEST(link, ATextThatComesWhileTheReceiptIsSentIsFetched) {
    PairedDevices d;
    const auto id = d.mac.Id();
    std::future<void> event;
    d.phone.link->Send("第一条", id);
    d.mac.connection->OnNextSend([&] {
        d.phone.link->Send("第二条", id);
        event = Meanwhile([&] { d.mac.link->InboxHasRoom(); });
        Sleep(0.05);
    });
    d.mac.link->InboxHasRoom();
    EVENTUALLY(d.mac.inbox->texts() == (Names{"第一条", "第二条"}));
}

TEST(link, TextsSentAtOnceAreAllSent) {
    PairedDevices d;
    const auto id = d.mac.Id();
    std::vector<std::future<TransferState>> sends;
    for (const auto& text : Numbered(8)) sends.push_back(std::async(std::launch::async, [&, text] { return d.phone.link->Send(text, id).state; }));
    for (auto& one : sends) CHECK_EQ_MSG(one.get(), TransferState::Sent, "sent by the time the user is told how it went");
    CHECK_EQ(d.cloud->WaitingFor(id), 8u);
}

TEST(link, AProblemWithTheServiceIsOverOnceItAnswers) {
    PairedDevices d;
    d.mac.connection->BreakInbox(1);
    d.mac.link->Refresh();
    CHECK_EQ(d.mac.ServiceProblem(), std::optional(ErrorKind::Offline));
    d.mac.link->Refresh();
    CHECK(!d.mac.problem());
}

TEST(link, NothingConnectsBeforeItIsUsed) {
    const auto cloud = NewCloud();
    const TestDevice mac(cloud, Platform::MacOs, "Mac");
    mac.link->Start();
    mac.link->Refresh();
    Sleep(0.1);
    CHECK(cloud->devices().empty());
    CHECK_EQ(cloud->ListenerCount(), 0u);
    CHECK(!mac.storage.Vault());
}

// Removing

TEST(link, ARemovedDeviceIsOut) {
    PairedDevices d;
    const TestDevice second(d.cloud, Platform::Ios, "第二台");
    Pair(d.mac, second);
    Pair(d.phone, second);
    const auto gone = d.phone.Id();
    d.cloud->SetOffline(true);
    d.mac.link->Send("还没发出去", gone);
    d.mac.link->Remove(gone);
    CHECK_MSG(!d.mac.Vault().FindPeer(gone), "at once, also without a connection");
    const auto outbox = d.mac.storage.Outbox();
    for (const auto& entry : outbox.entries()) CHECK(entry.recipient != gone);
    CHECK(d.mac.Vault().removals_to_report == Ids{gone});
    d.cloud->SetOffline(false);
    d.mac.link->Refresh();
    CHECK(d.mac.Vault().removals_to_report.empty());
    CHECK(d.cloud->devices().count(gone) == 0);
    second.link->Refresh();
    CHECK_MSG(second.Vault().removed() == Ids{gone}, "the other device is told");
    CHECK(!second.Vault().FindPeer(gone));
    CHECK_EQ(PlatformsOf(second.State().devices), std::vector<Platform>{Platform::MacOs});

    // Its sign-in is over, and what it still has sealed is not taken.
    CHECK(d.phone.State().is_signed_in);
    d.phone.link->Refresh();
    CHECK(!d.phone.State().is_signed_in);
    d.cloud->Inject(Envelope::Seal(DeviceMessage::Text("", "还在吗"), d.phone.Identity(), d.mac.OwnRecord(), Now()).bytes, d.mac.Id(), gone);
    d.mac.link->Refresh();
    CHECK(d.mac.inbox->texts().empty());

    // Signed in again it has to become a new device, and be allowed again.
    const auto back = d.phone.SignedInAgain(d.cloud);
    back.link->LoadDevices();
    CHECK(back.Id() != gone);
    CHECK(back.Vault().peers().empty());
    Pair(d.mac, back);
}

/// The service ties a sign-in to the keys it was first used with. So a phone that has to have new
/// ones has to sign in anew, and only then can it be paired again.
TEST(link, APhoneThatHadBeenRemovedIsSignedOutWhenItScans) {
    PairedDevices d;
    const auto gone = d.phone.Id();
    // The computer could not tell the service about it yet.
    auto vault = d.mac.Vault();
    vault.Remove(gone, std::nullopt);
    d.mac.storage.Save(vault);
    d.mac.link->Look();
    d.phone.link->Scan(d.mac.ShowCode());
    EVENTUALLY(d.phone.PairingFailure() == FailureKind::RemovedBefore);
    CHECK(!d.phone.State().is_signed_in);
    CHECK_MSG(!d.phone.connection->Entitlements(), "at the service as well");
    CHECK(d.phone.State().devices.empty());
    CHECK_MSG(!d.phone.storage.Vault(), "keys that were removed are of no use any more");
    EVENTUALLY(d.mac.PairingFailure() == FailureKind::RemovedBefore);

    const auto back = d.phone.SignedInAgain(d.cloud);
    Pair(d.mac, back);
    CHECK(back.Id() != gone);
}

TEST(link, AComputerThatHadBeenRemovedIsNotAsked) {
    PairedDevices d;
    auto vault = d.phone.Vault();
    vault.Remove(d.mac.Id(), std::nullopt);
    d.phone.storage.Save(vault);
    d.phone.link->Look();
    const auto code = d.mac.ShowCode();
    const int before = d.phone.connection->sends();
    d.phone.link->Scan(code);
    CHECK_EQ(d.phone.PairingFailure(), std::optional(FailureKind::ComputerRemovedBefore));
    CHECK_EQ(d.phone.connection->sends(), before);
    CHECK(!d.phone.Vault().FindPeer(d.mac.Id()));
    d.mac.link->ClosePairing();
}

/// Computers are not paired with each other, so the phone between them passes it on.
TEST(link, ARemovalIsPassedOn) {
    PairedDevices d;
    const TestDevice other(d.cloud, Platform::Linux, "另一台电脑"), lost(d.cloud, Platform::Android, "丢了的");
    Pair(other, d.phone);
    Pair(other, lost);
    Pair(d.mac, lost);
    const auto gone = lost.Id();
    d.mac.link->Remove(gone);
    d.phone.connection->BreakSends(1);
    d.phone.link->Refresh();
    CHECK(d.phone.Vault().removed() == Ids{gone});
    CHECK_MSG(RecipientsOf(d.phone.Vault().notices()) == Ids{other.Id()}, "not back to where it came from");
    d.phone.clock->Pass(1);
    d.phone.link->Refresh();
    other.link->Refresh();
    CHECK(other.Vault().removed() == Ids{gone});
    CHECK(!other.Vault().FindPeer(gone));
    CHECK_MSG(other.Vault().notices().empty(), "nobody is left who does not know");
    for (int round = 0; round < 3; ++round)
        for (const TestDevice* device : {&d.mac, &d.phone, &other}) device->link->Refresh();
    for (const TestDevice* device : {&d.mac, &d.phone, &other}) CHECK(device->Vault().notices().empty());

    // What is known already is not passed on again.
    const auto count = d.cloud->sent().size();
    d.cloud->Inject(Envelope::Seal(DeviceMessage::DeviceRemoved(gone, false), other.Identity(), d.phone.OwnRecord(), Now()).bytes, d.phone.Id(), other.Id());
    for (int round = 0; round < 2; ++round)
        for (const TestDevice* device : {&d.phone, &d.mac, &other}) device->link->Refresh();
    CHECK_EQ_MSG(d.cloud->sent().size(), count + 1, "only the receipt");
}

// The account

TEST(link, SigningOutByHandForgetsTheDevice) {
    PairedDevices d;
    const auto before = d.phone.Id();
    d.phone.link->SignedOut();
    CHECK(!d.phone.storage.Vault());
    CHECK(d.phone.State().devices.empty());
    d.phone.link->LoadDevices();
    CHECK(d.phone.Id() != before);
}

TEST(link, ASignInTheServiceEndedKeepsThePairing) {
    PairedDevices d;
    d.cloud->EndSession(d.phone.connection->session);
    d.phone.link->Refresh();
    CHECK(!d.phone.State().is_signed_in);
    CHECK_EQ(d.phone.State().devices.size(), 1u);
    d.mac.link->LoadDevices();
    CHECK_EQ(d.mac.statuses(), Statuses{Status::Away});

    const auto back = d.phone.SignedInAgain(d.cloud);
    back.link->AccountChanged();
    d.mac.link->LoadDevices();
    CHECK_EQ(d.mac.statuses(), Statuses{Status::Paired});
    back.link->Send("我回来了", d.mac.Id());
    d.mac.link->Refresh();
    CHECK_EQ(d.mac.inbox->texts(), Names{"我回来了"});
}

/// The user signs out on the phone, signs in again and pairs anew. The page lists the old one until
/// it is removed. A menu with the same name twice would leave the user to guess.
TEST(link, APhoneThatCameBackAsANewDeviceIsOfferedOnce) {
    PairedDevices d;
    const auto was = d.phone.Id();
    d.phone.link->SignedOut();
    d.phone.connection->SignOut();
    d.mac.link->LoadDevices();
    CHECK_EQ(d.mac.statuses(), Statuses{Status::Away});
    CHECK_MSG(IdsOf(d.mac.State().Phones()) == Ids{was}, "the only one there is");

    const auto back = d.phone.SignedInAgain(d.cloud);
    back.link->LoadDevices();
    Pair(d.mac, back);
    d.mac.link->LoadDevices();
    CHECK_EQ(d.mac.statuses(), (Statuses{Status::Paired, Status::Away}));
    CHECK(IdsOf(d.mac.State().Phones()) == Ids{back.Id()});

    // For all anybody can tell, another name is another phone. So is another kind of device.
    back.link->Rename("新手机");
    d.mac.link->LoadDevices();
    CHECK_EQ(NamesOf(d.mac.State().Phones()), (Names{"新手机", "测试 iPhone"}));
    const TestDevice tablet(d.cloud, Platform::Android, d.phone.name);
    Pair(d.mac, tablet);
    d.mac.link->LoadDevices();
    CHECK_EQ(PlatformsOf(d.mac.State().Phones()), (std::vector<Platform>{Platform::Android, Platform::Ios, Platform::Ios}));
}

TEST(link, AnotherAccountStartsAnew) {
    PairedDevices d;
    const auto before = d.phone.Id();
    const auto elsewhere = NewCloud();
    elsewhere->SetAccount("someone-else");
    const auto moved = d.phone.SignedInAgain(elsewhere);
    moved.link->AccountChanged();
    CHECK(moved.Id() != before);
    CHECK(moved.Vault().peers().empty());
    CHECK(moved.Vault().account == "someone-else");
}

TEST(link, KeysCarriedToAnotherMachineAreNotUsedThere) {
    const auto secrets = std::make_shared<MemoryDeviceSecretStore>();
    const TemporaryFolder folder;
    const Bytes one("1"), two("2");
    const DeviceStorage first(secrets, folder.path(), one), second(secrets, folder.path(), two);
    first.Begin(DeviceVault(DeviceIdentity::Create(), one, "Mac"));
    CHECK(first.Vault().has_value());
    CHECK(!first.NeedsRepair(1));
    // Looking changes nothing: another process may just be making new ones.
    CHECK(!second.Vault());
    CHECK(first.Vault().has_value());
    CHECK(second.NeedsRepair(1));

    // A machine that cannot tell which one it is neither uses them nor deletes them.
    const DeviceStorage unknown(secrets, folder.path(), Bytes());
    const std::optional unavailable(StorageError::Kind::Unavailable);
    CHECK_EQ(StorageRefusal([&] { (void)unknown.Vault(); }), unavailable);
    CHECK_EQ(StorageRefusal([&] { (void)unknown.NeedsRepair(1); }), unavailable);
    CHECK_EQ(StorageRefusal([&] { unknown.Repair(1); }), unavailable);
    CHECK(first.Vault().has_value());

    second.Repair(1);
    CHECK_MSG(!first.Vault(), "gone, now that this is another machine");
    const TestDevice device(std::make_shared<TestConnection>(NewCloud()->SignIn()), Platform::MacOs, "Mac", {}, second);
    device.link->LoadDevices();
    CHECK(device.Vault().host == two);
}

TEST(link, KeysFromAnotherMachineAreDeletedWhenTheAppLooks) {
    const auto secrets = std::make_shared<MemoryDeviceSecretStore>();
    const TemporaryFolder folder;
    DeviceStorage(secrets, folder.path(), Bytes("1")).Begin(DeviceVault(DeviceIdentity::Create(), Bytes("1"), "Mac"));
    const TestDevice here(std::make_shared<TestConnection>(NewCloud()->SignIn()), Platform::MacOs, "Mac", {}, DeviceStorage(secrets, folder.path(), Bytes("2")));
    here.link->Look();
    CHECK(!secrets->Read());
}

TEST(link, DataOfANewerVersionIsLeftAlone) {
    const TestDevice device(NewCloud(), Platform::MacOs, "Mac");
    const Bytes newer = R"({"version":2,"something":"else"})";
    device.secrets().Write(newer);
    device.link->Refresh();
    device.link->LoadDevices();
    CHECK_EQ(device.problem(), std::optional(ProblemKind::NewerData));
    CHECK(device.secrets().Read() == newer);
    // What makes no sense at all is left alone as well.
    device.secrets().Write("{}");
    device.link->LoadDevices();
    CHECK_EQ(device.problem(), std::optional(ProblemKind::Storage));
    CHECK(device.secrets().Read() == Bytes("{}"));
}

TEST(link, Renaming) {
    PairedDevices d;
    const auto name = [&] {
        d.mac.link->LoadDevices();
        return d.mac.State().devices.at(0).name;
    };
    d.phone.link->Rename("  我的\n小手机 ");
    CHECK_EQ(name(), "我的小手机");
    d.phone.link->Rename("");
    CHECK_EQ(name(), "测试 iPhone");
}

// Of this library alone

/// What a page draws from comes in order, away from whoever caused it, and without a lock.
TEST(link, ObserversHearOfEveryChangeInOrder) {
    PairedDevices d;
    std::mutex mutex;
    std::vector<DeviceLinkState> seen;
    d.mac.link->Observe([&](const DeviceLinkState& state) {
        (void)d.mac.link->State();
        const std::lock_guard<std::mutex> lock(mutex);
        seen.push_back(state);
    });
    d.phone.link->Send("看得到变化", d.mac.Id());
    d.mac.link->Refresh();
    d.mac.link->Send("也看得到", d.phone.Id());
    const auto now = d.mac.State();
    const auto is_there = [&] {
        const std::lock_guard<std::mutex> lock(mutex);
        return !seen.empty() && seen.back() == now;
    };
    EVENTUALLY(is_there());
    const std::lock_guard<std::mutex> lock(mutex);
    for (std::size_t index = 1; index < seen.size(); ++index) CHECK_EQ(seen[index].revision, seen[index - 1].revision + 1);
}

/// A program that ends must not wait for a service that does not answer, and what was not finished
/// goes on the next time.
TEST(link, ClosingEndsWhatIsUnderWayAndLosesNothing) {
    PairedDevices d;
    std::atomic<bool> is_inside{false};
    d.phone.connection->OnNextSend([&] {
        is_inside = true;
        Sleep(0.3);
        is_inside = false;
    });
    const auto id = d.mac.Id();
    auto sending = Meanwhile([&] { (void)SendRefusal([&] { d.phone.link->Send("关掉时还在发", id); }); });
    EVENTUALLY(is_inside);
    d.phone.link->Close();
    CHECK_MSG(!is_inside, "closing waits for other threads");
    sending.get();
    const auto before = d.phone.secrets().Read();
    d.phone.link->Rename("关了以后");
    d.phone.link->SignedOut();
    CHECK_MSG(d.phone.secrets().Read() == before, "nothing works any more");
    CHECK(d.phone.IsLockFree());
    const auto restarted = d.phone.Restarted();
    d.phone.clock->Pass(60);
    restarted.link->Refresh();
    d.mac.link->Refresh();
    CHECK_EQ(d.mac.inbox->texts(), Names{"关掉时还在发"});
}

/// Whatever is on disk has to be read back as it was: also what no test meets on its way.
TEST(link, WhatIsStoredIsReadBack) {
    const auto a = DeviceIdentity::Create(), b = DeviceIdentity::Create(), c = DeviceIdentity::Create();
    DeviceVault vault(a, Bytes("\0\xFF", 2), "名字 \"x\"\\");
    vault.account = "account";
    vault.chosen_name = "选的";
    vault.sequence = 1'234'567'890'123;
    vault.Add(DeviceRecord(b, Platform::Android, "手机", 7), true, 1'800'000'000.123);
    vault.Add(DeviceRecord(c, Platform::Linux, "电脑", 1), false, 1'800'000'001);
    vault.removals_to_report = {c.id()};
    DeviceVault::Sync sync;
    sync.enabled = true;
    sync.key = SettingsSyncKey(3);
    sync.pending = SettingsSyncKey(4);
    sync.offered = {SettingsSyncKey(5), SettingsSyncKey(6)};
    sync.wanted = TheCrypto().Random(16);
    sync.mark = SettingsSyncMark{3, 40, TheCrypto().Random(32)};
    sync.past = 2;
    vault.sync = sync;
    vault.Remove(c.id(), 1'800'000'002.5);
    vault.Announce(c.id(), true);
    CHECK(DeviceVault::Decode(vault.Encode()) == vault);
    CHECK_EQ(vault.notices().size(), 1u);
    CHECK_EQ(vault.sync->exposed.size(), 1u);

    using Kind = DeviceOutbox::Kind;
    DeviceOutbox outbox;
    const WallTime now = 1'800'000'000.75;
    const Bytes about = TheCrypto().Random(16);
    int number = 0;
    for (const auto& kind : {Kind::Text(), Kind::Removal(c.id(), true), Kind::Hello(), Kind::KeyRequest(about), Kind::Answer(about), Kind::Key(), Kind::Text(), Kind::Text()})
        outbox.Add({Bytes(16, static_cast<char>(++number)), b.id(), 1'800'604'800, "bytes"}, kind, now);
    outbox.Tried(Bytes(16, 1), true, std::nullopt, now);
    outbox.Tried(Bytes(16, 2), false, TransferFailure::ClockBehind, now);
    outbox.Tried(Bytes(16, 7), false, TransferFailure::RecipientFull, now);
    outbox.Receive(DeviceReceipt::Rejected(DeviceReceipt::Reason::Uncertain), Bytes(16, 8), b.id());
    CHECK(DeviceOutbox::Decode(outbox.Encode()) == outbox);
    CHECK(!DeviceOutbox::Decode("damaged"));
    CHECK(!DeviceOutbox::Decode(R"({"entries":[{}]})"));
}

/// Only for this user, whole or not at all.
TEST(link, PrivateFiles) {
    const TemporaryFolder folder;
    const auto place = folder.path() / "a" / "devices", file = place / "file";
    MakePrivateFolder(place);
    MakePrivateFolder(place);
    CHECK(!ReadPrivateFile(file));
    const Bytes large(200'000, 'x');
    WritePrivateFile(file, large);
    WritePrivateFile(file, Bytes("\0two\n", 5));
    CHECK(ReadPrivateFile(file) == Bytes("\0two\n", 5));
#ifndef _WIN32
    // Who may do what. In an app's cache on Android a folder also inherits a flag for its group (02700), which lets nobody in.
    const auto Permissions = [](const auto& path) { return static_cast<int>(std::filesystem::status(path).permissions() & std::filesystem::perms::all); };
    CHECK_EQ(Permissions(file), 0600);
    CHECK_EQ(Permissions(place), 0700);
#endif
    // What a crash left half written does not count, and is written over.
    std::filesystem::create_directory(place / "other.new");
    bool is_refused = false;
    try {
        WritePrivateFile(place / "other", "x");
    } catch (const SystemError&) {
        is_refused = true;
    }
    CHECK(is_refused);
    CHECK(!ReadPrivateFile(place / "other"));
    RemoveFile(file);
    RemoveFile(file);
    CHECK(!ReadPrivateFile(file));
    // One that stays is not passed over in silence.
    WritePrivateFile(place / "other.new" / "in it", "x");
    is_refused = false;
    try {
        RemoveFile(place / "other");
    } catch (const SystemError&) {
        is_refused = true;
    }
    CHECK(is_refused);
}

/// The pages say the same as on the Apple apps. A few of the sentences, with what is filled in.
TEST(link, Sentences) {
    using namespace device_link_text;
    const auto id = DeviceIdentity::Create().id();
    CHECK_EQ(Transfer({"1", id, "书房的电脑", 0, TransferState::Sent}, true), "已发出，等待“书房的电脑”接收");
    CHECK_EQ(Transfer({"1", id, "Desk", 0, TransferState::Failed, TransferFailure::RecipientAway}, false), "Not sent: “Desk” is not signed in to this account");
    CHECK_EQ(PairingQuestion("我的手机", Platform::Android, true), "允许“我的手机”（Android）和这台电脑配对？");
    CHECK_EQ(Service(CloudError::Other("x_y"), true), "操作失败（x_y）。");
    CHECK_EQ(Service(CloudError(ErrorKind::Offline), true, false), "现在连不上服务，请稍后再试。");
    CHECK_EQ(Pairing({FailureKind::Service, CloudError(ErrorKind::Offline)}, true), "现在连不上服务，请稍后再试。");
    CHECK_EQ(Sync(SettingsSyncState::Failed({SyncTrouble::Service, CloudError(ErrorKind::Busy)}), true, true), "服务正忙，稍后会自动重试。");
    CHECK_EQ(Problem({ProblemKind::Service, CloudError(ErrorKind::Expired)}, true), "这台设备的时间不对，请设为自动。");
}

} // namespace xsime::service::testing
