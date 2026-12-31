// A phone asks a computer for the clipboard's text: docs/architecture/clipboard-fetch.md and its
// vectors, then two devices over a service in memory. Follows DeviceClipboardTests.swift.
#include "../device_link_text.hpp"
#include "link_fakes.hpp"

namespace xsime::service::testing {
namespace {
using Json = nlohmann::json;
using Refusal = DeviceClipboardRefusal;
using Failure = DeviceClipboardError::Kind;
using Items = std::vector<DeviceClipboardItem>;
using Lines = std::vector<std::string>;
using Notices = std::vector<std::pair<std::string, std::size_t>>;

struct VectorDevice {
    DeviceIdentity identity;
    DeviceRecord record;
    explicit VectorDevice(const Json& json) : identity(Hex(json.at("sign_seed")), Hex(json.at("kex_priv"))), record(Hex(json.at("signed_record"))) {
        CHECK(record.id() == identity.id());
    }
};

DeviceMessage Open(std::string_view bytes, const VectorDevice& device, const VectorDevice& peer, std::uint64_t now) {
    return Envelope::Authenticate(
               bytes, device.identity.id(), [&](const DeviceId& id) { return id == peer.record.id() ? std::optional(peer.record) : std::nullopt; }, static_cast<double>(now))
        .Open(device.identity);
}

std::string Text(const Json& entry, const char* name) { return entry.at(name).get<std::string>(); }

/// A text of the vectors: written out, or one character many times.
std::string TextOf(const Json& entry) {
    if (entry.contains("text") && entry.at("text").is_string()) return Text(entry, "text");
    const Json& made = entry.contains("text") ? entry.at("text") : entry;
    std::string out;
    const std::string part = Text(made, "repeat");
    for (std::size_t count = made.at("count").get<std::size_t>(); count > 0; --count) out += part;
    return out + made.value("then", std::string());
}

Items ItemsOf(const Json& list) {
    Items out;
    for (const auto& item : list) out.push_back({TextOf(item), item.at("copied_at").get<std::uint64_t>()});
    return out;
}

/// The content the vectors describe.
DeviceMessage Described(const Json& content) {
    if (Text(content, "kind") == "clipboard_request") return DeviceMessage::ClipboardRequest(content.at("max_items").get<std::size_t>());
    DeviceClipboardAnswer answer{Hex(content.at("request")), {}, ItemsOf(content.at("items"))};
    if (const auto status = content.at("status").get<int>(); status != 0) answer.refusal = static_cast<Refusal>(status);
    return DeviceMessage::ClipboardResponse(std::move(answer));
}

/// An answer written by hand, for what `Encode` refuses to write.
Bytes HandWritten(const Bytes& request, const Items& items) {
    ByteWriter writer(Bytes("\x08", 1));
    writer.Raw(request);
    writer.Integer(std::uint8_t{0});
    writer.Integer(static_cast<std::uint8_t>(items.size()));
    for (const auto& item : items) {
        writer.Integer(item.copied_at);
        writer.Integer(static_cast<std::uint32_t>(item.text.size()));
        writer.Raw(item.text);
    }
    writer.Fill(DeviceMessage::kBlock);
    return writer.data();
}

/// How one request ended on the phone.
struct Asked {
    std::optional<Items> items;
    std::optional<Failure> failure;
    std::vector<std::string> texts() const {
        std::vector<std::string> out;
        for (const auto& item : items.value_or(Items{})) out.push_back(item.text);
        return out;
    }
};

/// Long enough for a slow machine; an answer ends it at once.
double Long() { return 8 * Patience(); }

Asked Ask(const TestDevice& phone, const DeviceId& computer, std::size_t limit = 10, double wait = Long()) {
    try {
        return {phone.link->RequestClipboard(computer, limit, wait), std::nullopt};
    } catch (const DeviceClipboardError& error) {
        return {std::nullopt, error.kind};
    }
}

/// A computer and a phone that both keep their connection, as two apps that are open do.
struct Connected : PairedDevices {
    Connected() {
        mac.clock->Start();
        phone.clock->Start();
        mac.link->Start();
        phone.link->Start();
        EVENTUALLY(cloud->ListenerCount() == 2);
        Rest({&mac, &phone});
    }
    Asked Ask(std::size_t limit = 10) const { return testing::Ask(phone, mac.Id(), limit); }
};

/// The number of the envelope that was sent last.
Bytes LastId(const MemoryDeviceCloud& cloud) { return cloud.sent().back().substr(4, Envelope::kIdLength); }

/// What a device told another, sealed properly, without going through its own outbox.
SealedEnvelope Tell(const DeviceMessage& message, const TestDevice& from, const TestDevice& to, MemoryDeviceCloud& cloud) {
    auto sealed = Envelope::Seal(message, from.Identity(), to.OwnRecord(), from.clock->now());
    cloud.Inject(sealed.bytes, to.Id(), from.Id());
    return sealed;
}

/// The last thing a device was sent, opened.
DeviceMessage LastAnswer(const MemoryDeviceCloud& cloud, const TestDevice& to, const TestDevice& from) {
    const auto record = from.OwnRecord();
    return Envelope::Authenticate(
               cloud.sent().back(), to.Id(), [&](const DeviceId&) { return record; }, to.clock->now())
        .Open(to.Identity());
}
} // namespace

// The vectors

TEST(clipboard, Vectors) {
    const Json vectors = Vectors("clipboard-fetch");
    const VectorDevice mac(vectors.at("mac")), phone(vectors.at("phone"));
    const auto now = vectors.at("now").get<std::uint64_t>();
    CHECK(vectors.at("valid").size() >= 10 && vectors.at("invalid").size() >= 13);
    for (const auto& entry : vectors.at("valid")) {
        const std::string name = Text(entry, "name");
        const bool from_phone = Text(entry, "from") == "ios";
        const VectorDevice &sender = from_phone ? phone : mac, &receiver = from_phone ? mac : phone;
        const Bytes plaintext = Hex(entry.at("plaintext")), expected = Hex(entry.at("envelope")), ephemeral = Hex(entry.at("eph_priv"));
        const Bytes shared = AgreedSecret(ephemeral, receiver.record.agreement_key());
        CHECK_EQ_MSG(shared, Hex(entry.at("shared")), name);
        CHECK_EQ_MSG(Envelope::Key(shared, std::string_view(expected).substr(0, 100), receiver.record.agreement_key()), Hex(entry.at("key")), name);
        const DeviceMessage described = Described(entry.at("content"));
        CHECK_EQ_MSG(described.Encode(), plaintext, name);
        const auto sealed = Envelope::Seal(described.Encode(), sender.identity, receiver.record, Hex(entry.at("id")), entry.at("created_at"), entry.at("expires_at"), ephemeral);
        CHECK_EQ_MSG(sealed.bytes, expected, name);
        const DeviceMessage message = Open(expected, receiver, sender, now);
        CHECK_MSG(message == described, name);
        CHECK_EQ_MSG(message.Encode(), plaintext, name);
    }
    for (const auto& entry : vectors.at("unknown_refusals")) {
        const DeviceMessage message = Open(Hex(entry.at("envelope")), phone, mac, now);
        CHECK_MSG(message == DeviceMessage::ClipboardResponse({Hex(vectors.at("request")), Refusal::Other, {}}), Text(entry, "name"));
    }
    for (const auto& entry : vectors.at("invalid")) {
        const bool from_phone = Text(entry, "from") == "ios";
        CHECK_EQ_MSG(REFUSAL(Open(Hex(entry.at("envelope")), from_phone ? mac : phone, from_phone ? phone : mac, entry.at("now"))), Text(entry, "error"), Text(entry, "name"));
    }
}

TEST(clipboard, TheLongestAnswerAndOneByteMore) {
    const Json vectors = Vectors("clipboard-fetch");
    const VectorDevice mac(vectors.at("mac")), phone(vectors.at("phone"));
    const auto sealed_as = [&](const Json& entry, const Bytes& content) {
        const auto sealed = Envelope::Seal(content, mac.identity, phone.record, Hex(entry.at("id")), entry.at("created_at"), entry.at("expires_at"), Hex(entry.at("eph_priv")));
        const std::string_view unsigned_part = std::string_view(sealed.bytes).substr(0, sealed.bytes.size() - 64);
        CHECK_EQ(unsigned_part.size(), entry.at("unsigned_length").get<std::size_t>());
        CHECK_EQ(TheCrypto().Sha256(unsigned_part), Hex(entry.at("unsigned_sha256")));
        return sealed.bytes;
    };
    const Json& longest = vectors.at("longest_answer");
    const DeviceMessage answer = DeviceMessage::ClipboardResponse({Hex(longest.at("request")), {}, {{TextOf(longest), longest.at("copied_at").get<std::uint64_t>()}}});
    CHECK(Open(sealed_as(longest, answer.Encode()), phone, mac, vectors.at("now")) == answer);

    const Json& oversize = vectors.at("oversize_text");
    const Items too_long{{TextOf(oversize), oversize.at("copied_at").get<std::uint64_t>()}};
    CHECK_REFUSED(DeviceMessage::ClipboardResponse({Hex(oversize.at("request")), {}, too_long}).Encode());
    CHECK_EQ(REFUSAL(Open(sealed_as(oversize, HandWritten(Hex(oversize.at("request")), too_long)), phone, mac, vectors.at("now"))), Text(oversize, "error"));
}

TEST(clipboard, WhatFitsIntoOneAnswer) {
    const Json vectors = Vectors("clipboard-fetch");
    const Bytes request = Hex(vectors.at("request"));
    CHECK(vectors.at("fitting").size() >= 9);
    for (const auto& entry : vectors.at("fitting")) {
        const std::string name = Text(entry, "name");
        const Items offered = ItemsOf(entry.at("offered"));
        const auto kept = device_clipboard::Fit(offered, entry.at("max_items").get<std::size_t>());
        CHECK_EQ_MSG(kept, entry.at("kept").get<std::vector<std::size_t>>(), name);
        const Bytes content = DeviceMessage::ClipboardResponse({request, {}, device_clipboard::Fitted(offered, entry.at("max_items").get<std::size_t>())}).Encode();
        CHECK_EQ_MSG(content.size(), entry.at("plaintext_length").get<std::size_t>(), name);
        CHECK_EQ_MSG(TheCrypto().Sha256(content), Hex(entry.at("plaintext_sha256")), name);
        CHECK_MSG(content.size() <= device_clipboard::kMaximumContentBytes, name);
    }
    // The limits of the document are the ones in the code.
    const Json& limits = vectors.at("limits");
    CHECK_EQ(device_clipboard::kMaximumItems, limits.at("max_items").get<std::size_t>());
    CHECK_EQ(device_clipboard::kMaximumTextBytes, limits.at("max_text_bytes").get<std::size_t>());
    CHECK_EQ(device_clipboard::kMaximumContentBytes, limits.at("max_plaintext_bytes").get<std::size_t>());
    CHECK_EQ(device_clipboard::kFreshSeconds, limits.at("fresh_seconds").get<std::uint64_t>());
    CHECK_EQ(device_clipboard::kFreshSeconds, limits.at("service_lifetime_seconds").get<std::uint64_t>());
    CHECK_EQ(device_clipboard::kMinimumInterval, limits.at("min_interval_seconds").get<double>());
    CHECK_EQ(device_clipboard::kWait, limits.at("wait_seconds").get<double>());
    for (const auto& [name, number] : vectors.at("refusals").items()) {
        const DeviceClipboardEvent event{"Ab3dE9xQ", 0, static_cast<Refusal>(number.get<int>())};
        CHECK_EQ(event.Line(), "clipboard-fetch id=Ab3dE9xQ refused=" + name);
    }
}

TEST(clipboard, BlankIsWhatUnicodeCallsWhiteSpace) {
    for (const char* blank : {"", " ", "\t\n\v\f\r", "\xC2\x85", "\xC2\xA0", "\xE1\x9A\x80", "\xE2\x80\x80", "\xE2\x80\x8A", "\xE2\x80\xA8", "\xE2\x80\xA9", "\xE2\x80\xAF",
                              "\xE2\x81\x9F", "\xE3\x80\x80", " \xE3\x80\x80\n"})
        CHECK_MSG(device_clipboard::IsBlank(blank), blank);
    // A zero-width space is no white space, and neither is anything that is not text.
    for (const char* text : {"a", " a ", "\xE2\x80\x8B", "\xF0\x9F\x91\x8B", "\xE3\x80", "\xFF"}) CHECK_MSG(!device_clipboard::IsBlank(text), text);
}

TEST(clipboard, WhatMayBeWrittenToALog) {
    CHECK_EQ((DeviceClipboardEvent{"Ab3dE9xQ", 3, {}}.Line()), "clipboard-fetch id=Ab3dE9xQ count=3");
    CHECK_EQ((DeviceClipboardEvent{"Ab3dE9xQ", 0, {}}.Line()), "clipboard-fetch id=Ab3dE9xQ count=0");
    CHECK_EQ((DeviceClipboardEvent{"Ab3dE9xQ", 0, Refusal::Off}.Line()), "clipboard-fetch id=Ab3dE9xQ refused=off");
    CHECK_EQ((DeviceClipboardEvent{"Ab3dE9xQ", 0, Refusal::Other}.Line()), "clipboard-fetch id=Ab3dE9xQ refused=other");
}

TEST(clipboard, WhatIsNeverWritten) {
    CHECK_REFUSED(DeviceMessage::ClipboardRequest(0).Encode());
    CHECK_REFUSED(DeviceMessage::ClipboardRequest(11).Encode());
    const Bytes request(16, '\1');
    CHECK_REFUSED(DeviceMessage::ClipboardResponse({Bytes(15, '\1'), {}, {}}).Encode());
    CHECK_REFUSED(DeviceMessage::ClipboardResponse({request, Refusal::Off, {{"a", 0}}}).Encode());
    CHECK_REFUSED(DeviceMessage::ClipboardResponse({request, Refusal::Other, {}}).Encode());
    CHECK_REFUSED(DeviceMessage::ClipboardResponse({request, {}, {{"", 0}}}).Encode());
    CHECK_REFUSED(DeviceMessage::ClipboardResponse({request, {}, {{"\xff", 0}}}).Encode());
    CHECK_REFUSED(DeviceMessage::ClipboardResponse({request, {}, Items(11, {"a", 0})}).Encode());
    // Two texts that are each allowed, and together more than an envelope holds.
    CHECK_REFUSED(DeviceMessage::ClipboardResponse({request, {}, {{std::string(40'000, 'a'), 0}, {std::string(40'000, 'b'), 0}}}).Encode());
}

// The computer

TEST(clipboard, TheSwitchIsOffUntilTheUserTurnsItOn) {
    Connected d;
    d.mac.clipboard->Hold({"在剪贴板上"});
    const auto asked = d.Ask();
    CHECK_EQ(asked.failure, std::optional(Failure::Off));
    CHECK_EQ_MSG(d.mac.clipboard->reads(), 0, "the clipboard is not even read");
    CHECK(d.mac.clipboard->notices().empty());
    REQUIRE(d.mac.clipboard->lines().size() == 1);
    CHECK(d.mac.clipboard->lines()[0].find(" refused=off") != std::string::npos);
}

TEST(clipboard, TurnedOnTheTextsComeTheClipboardFirst) {
    Connected d;
    d.mac.clipboard->Allow(true);
    d.mac.clipboard->Hold(Items{{"现在的剪贴板", 0}, {"历史里的第一条", 1'799'999'970}, {"历史里的第二条 👋\n两行", 1'799'999'000}});
    const std::size_t sent_before = d.cloud->sent().size(), mac_outbox = d.mac.OutboxSize(), phone_outbox = d.phone.OutboxSize();
    const auto asked = d.Ask();
    REQUIRE(asked.items.has_value());
    CHECK(*asked.items == (Items{{"现在的剪贴板", 0}, {"历史里的第一条", 1'799'999'970}, {"历史里的第二条 👋\n两行", 1'799'999'000}}));
    CHECK_EQ_MSG(d.mac.clipboard->reads(), 1, "read once, when it was asked for");
    EVENTUALLY(d.mac.clipboard->notices().size() == 1);
    CHECK(d.mac.clipboard->notices() == (Notices{{"测试 iPhone", 3}}));

    // One envelope each way, sent once: nothing waits anywhere, nothing is kept, nobody sends a receipt.
    Rest({&d.mac, &d.phone});
    CHECK_EQ(d.cloud->sent().size(), sent_before + 2);
    CHECK_EQ(d.mac.OutboxSize(), mac_outbox);
    CHECK_EQ(d.phone.OutboxSize(), phone_outbox);
    CHECK_EQ(d.cloud->WaitingFor(d.mac.Id()), 0u);
    CHECK_EQ(d.cloud->WaitingFor(d.phone.Id()), 0u);
    CHECK(d.phone.inbox->texts().empty() && d.mac.inbox->texts().empty());

    // All that a log gets: the kind, the start of the number, how many.
    const Lines lines = d.mac.clipboard->lines();
    REQUIRE(lines.size() == 1);
    const std::string id = Base64Encode(d.cloud->sent()[sent_before].substr(4, Envelope::kIdLength)).substr(0, 8);
    CHECK_EQ(lines[0], "clipboard-fetch id=" + id + " count=3");
    for (const char* text : {"剪贴板", "历史", "两行", "iPhone"}) CHECK_MSG(lines[0].find(text) == std::string::npos, text);
}

TEST(clipboard, OnlyAsManyAsWereAskedForAndNothingBlankLongOrTwice) {
    Connected d;
    d.mac.clipboard->Allow(true);
    std::string long_text;
    for (int count = 0; count < 20'001; ++count) long_text += "字";
    d.mac.clipboard->Hold(Items{{" \n\t", 0}, {"甲", 0}, {long_text, 0}, {"甲", 5}, {"\xff\xfe", 0}, {"乙", 0}, {"丙", 0}, {"丁", 0}});
    CHECK_EQ(d.Ask(2).texts(), (std::vector<std::string>{"甲", "乙"}));
    Pass(3, {&d.mac});
    CHECK_EQ(d.Ask(10).texts(), (std::vector<std::string>{"甲", "乙", "丙", "丁"}));
    Pass(3, {&d.mac});
    // More than ten are never asked for.
    CHECK_EQ(d.Ask(99).texts().size(), 4u);
    CHECK_EQ(LastAnswer(*d.cloud, d.phone, d.mac).clipboard->items.size(), 4u);
}

TEST(clipboard, NothingToGiveIsAnAnswerAndNotANotice) {
    Connected d;
    d.mac.clipboard->Allow(true);
    const auto asked = d.Ask();
    REQUIRE(asked.items.has_value());
    CHECK(asked.items->empty());
    Rest({&d.mac, &d.phone});
    CHECK_MSG(d.mac.clipboard->notices().empty(), "nothing was given");
    REQUIRE(d.mac.clipboard->lines().size() == 1);
    CHECK(d.mac.clipboard->lines()[0].find(" count=0") != std::string::npos);
}

TEST(clipboard, AClipboardThatCannotBeReadSaysSo) {
    Connected d;
    d.mac.clipboard->Allow(true);
    d.mac.clipboard->Hold(std::nullopt);
    CHECK_EQ(d.Ask().failure, std::optional(Failure::Unavailable));
    Pass(3, {&d.mac});
    d.mac.clipboard->Hold({"有了"});
    d.mac.clipboard->SetThrows(true);
    CHECK_EQ_MSG(d.Ask().failure, std::optional(Failure::Off), "a switch that cannot be read is off");
    CHECK(d.mac.clipboard->notices().empty());
}

TEST(clipboard, TheSamePhoneWaitsTwoSecondsBetweenRequests) {
    Connected d;
    d.mac.clock->Stop();
    d.mac.clipboard->Allow(true);
    d.mac.clipboard->Hold({"一"});
    CHECK_EQ(d.Ask().texts(), (std::vector<std::string>{"一"}));
    CHECK_EQ(d.Ask().failure, std::optional(Failure::Busy));
    Pass(1.5, {&d.mac});
    CHECK_EQ(d.Ask().failure, std::optional(Failure::Busy));
    CHECK_EQ(d.mac.clipboard->reads(), 1);
    Pass(0.6, {&d.mac});
    // Counted from the one that was given, not from those that were told to wait.
    CHECK_EQ(d.Ask().texts(), (std::vector<std::string>{"一"}));
    CHECK_EQ(d.mac.clipboard->reads(), 2);
    EVENTUALLY(d.mac.clipboard->notices().size() == 2);
}

TEST(clipboard, ARequestThatIsNotFreshGetsNoText) {
    PairedDevices d;
    d.mac.clipboard->Allow(true);
    d.mac.clipboard->Hold({"不该给"});
    // The phone's clock is more than two minutes behind the computer's.
    Pass(-121, {&d.phone});
    const auto request = Tell(DeviceMessage::ClipboardRequest(10), d.phone, d.mac, *d.cloud);
    d.mac.link->Refresh();
    CHECK(LastAnswer(*d.cloud, d.phone, d.mac) == DeviceMessage::ClipboardResponse({request.id, Refusal::Stale, {}}));
    CHECK_EQ(d.mac.clipboard->reads(), 0);
    CHECK(d.mac.clipboard->notices().empty());
    d.phone.link->Refresh();
    // The service, which keeps a request for two minutes by its own clock, does not even take
    // one from such a phone. Either way the phone hears that it is the time.
    try {
        d.phone.link->RequestClipboard(d.mac.Id(), 10, 0.2);
        CHECK_MSG(false, "it has expired before it is sent");
    } catch (const DeviceClipboardError& error) {
        CHECK_EQ(error.kind, Failure::Service);
        CHECK(error.error == std::optional(CloudError(ErrorKind::Expired)));
        CHECK_EQ(device_link_text::Clipboard(error, true), device_link_text::Problem({ProblemKind::ClockBehind}, true));
    }

    // One whose clock is ahead is not late. The envelope itself allows ten minutes of that.
    Pass(121 + 300, {&d.phone});
    Pass(3, {&d.mac});
    auto again = Meanwhile([&] { CHECK_EQ(Ask(d.phone, d.mac.Id()).texts(), (std::vector<std::string>{"不该给"})); });
    EVENTUALLY(d.cloud->WaitingFor(d.mac.Id()) == 1);
    d.mac.link->Refresh();
    again.get();
}

TEST(clipboard, TheSameRequestIsAnsweredWithTextOnce) {
    PairedDevices d;
    d.mac.clipboard->Allow(true);
    d.mac.clipboard->Hold({"只给一次"});
    const auto request = Tell(DeviceMessage::ClipboardRequest(10), d.phone, d.mac, *d.cloud);
    d.mac.link->Refresh();
    CHECK(LastAnswer(*d.cloud, d.phone, d.mac) == DeviceMessage::ClipboardResponse({request.id, {}, {{"只给一次", 0}}}));
    const std::size_t sent = d.cloud->sent().size();

    // Played back within the hour it is dropped without a word, also after a restart.
    d.cloud->Inject(request.bytes, d.mac.Id(), d.phone.Id());
    d.mac.link->Refresh();
    const auto restarted = d.mac.Restarted();
    d.cloud->Inject(request.bytes, d.mac.Id(), d.phone.Id());
    restarted.link->Refresh();
    CHECK_EQ(d.cloud->sent().size(), sent);
    CHECK_EQ(d.cloud->WaitingFor(d.mac.Id()), 0u);

    // Later it is answered, and not with the clipboard. Not even a fresh clock helps it.
    Pass(3'700, {&d.mac, &d.phone});
    d.cloud->Inject(request.bytes, d.mac.Id(), d.phone.Id());
    restarted.link->Refresh();
    CHECK(LastAnswer(*d.cloud, d.phone, d.mac) == DeviceMessage::ClipboardResponse({request.id, Refusal::Stale, {}}));
    CHECK_EQ(d.mac.clipboard->reads(), 1);
    CHECK_EQ(d.mac.clipboard->notices().size(), 1u);
}

TEST(clipboard, ARequestThatMayHaveBeenHereBeforeIsStale) {
    PairedDevices d;
    d.mac.clipboard->Allow(true);
    d.mac.clipboard->Hold({"不该给"});
    // The record of what was seen is gone, and is started anew: what was made before cannot be told apart.
    std::filesystem::remove(d.mac.storage.directory() / "seen-v1");
    const auto restarted = d.mac.Restarted();
    restarted.link->Look();
    const auto request = Tell(DeviceMessage::ClipboardRequest(10), d.phone, d.mac, *d.cloud);
    restarted.link->Refresh();
    if (restarted.storage.ReplayLog(Seconds(d.mac.clock->now())).created() != 0)
        CHECK(LastAnswer(*d.cloud, d.phone, d.mac) == DeviceMessage::ClipboardResponse({request.id, Refusal::Stale, {}}));
    else
        CHECK_MSG(false, "the log was not started anew: the test does not test what it says");
    CHECK_EQ(d.mac.clipboard->reads(), 0);
}

TEST(clipboard, ADeviceThatIsNotPairedGetsNoAnswerAtAll) {
    PairedDevices d;
    d.mac.clipboard->Allow(true);
    d.mac.clipboard->Hold({"不给陌生设备"});
    const TestDevice stranger(d.cloud, Platform::Ios, "同账号的陌生手机");
    stranger.link->LoadDevices();
    const std::size_t sent = d.cloud->sent().size();
    // It knows the Mac's record from the service's list and seals to it properly.
    Tell(DeviceMessage::ClipboardRequest(10), stranger, d.mac, *d.cloud);
    d.mac.link->Refresh();
    CHECK_EQ_MSG(d.cloud->sent().size(), sent, "no answer, not even a refusal");
    CHECK_EQ(d.cloud->WaitingFor(stranger.Id()), 0u);
    CHECK_EQ(d.cloud->WaitingFor(d.mac.Id()), 0u);
    CHECK_EQ(d.mac.clipboard->reads(), 0);
    CHECK(d.mac.clipboard->notices().empty() && d.mac.clipboard->lines().empty());
    // And it does not get as far as asking.
    CHECK_EQ(Ask(stranger, d.mac.Id(), 10, 0.2).failure, std::optional(Failure::UnknownComputer));
    CHECK_EQ(d.cloud->sent().size(), sent);

    // A phone that was removed is a stranger again.
    d.mac.link->Remove(d.phone.Id());
    const std::size_t after_removal = d.cloud->sent().size();
    Tell(DeviceMessage::ClipboardRequest(10), d.phone, d.mac, *d.cloud);
    d.mac.link->Refresh();
    CHECK_EQ(d.cloud->sent().size(), after_removal);
    CHECK_EQ(d.mac.clipboard->reads(), 0);
}

TEST(clipboard, OnlyAComputerGivesAndOnlyToAPhone) {
    PairedDevices d;
    d.phone.clipboard->Allow(true);
    d.phone.clipboard->Hold({"手机的剪贴板"});
    // A computer asks a phone.
    const auto request = Tell(DeviceMessage::ClipboardRequest(10), d.mac, d.phone, *d.cloud);
    d.phone.link->Refresh();
    CHECK(LastAnswer(*d.cloud, d.mac, d.phone) == DeviceMessage::ClipboardResponse({request.id, Refusal::NotPaired, {}}));
    CHECK_EQ(d.phone.clipboard->reads(), 0);
    // And it cannot ask through this library either.
    CHECK_EQ(Ask(d.mac, d.phone.Id(), 10, 0.2).failure, std::optional(Failure::UnknownComputer));
}

TEST(clipboard, AComputerWithoutAClipboardSaysNotPaired) {
    const auto cloud = std::make_shared<MemoryDeviceCloud>();
    const auto connection = std::make_shared<TestConnection>(cloud->SignIn());
    const TemporaryFolder folder;
    const DeviceStorage storage(std::make_shared<MemoryDeviceSecretStore>(), folder.path() / "devices");
    const auto inbox = std::make_shared<TestInbox>();
    // As `TestDevice`, but nothing is given for the clipboard.
    DeviceLink link(connection, storage, Platform::Windows, "没有剪贴板的电脑", inbox, nullptr, TestDevice::kPace);
    const TestDevice phone(cloud, Platform::Android, "测试手机");
    link.ShowCode();
    phone.link->Scan(link.State().pairing.code);
    EVENTUALLY(link.State().pairing.kind == PairingKind::Asking);
    link.AllowPairing();
    EVENTUALLY(phone.pairing() == PairingKind::Paired);
    const auto computer = storage.Vault()->Identity().id();
    auto asking = Meanwhile([&] { CHECK_EQ(Ask(phone, computer).failure, std::optional(Failure::NotPaired)); });
    EVENTUALLY(cloud->WaitingFor(computer) >= 1);
    EVENTUALLY([&] {
        link.Refresh();
        return asking.wait_for(std::chrono::milliseconds(20)) == std::future_status::ready;
    }());
    asking.get();
}

// The phone

TEST(clipboard, AComputerThatDoesNotAnswer) {
    PairedDevices d;
    d.mac.clipboard->Allow(true);
    d.mac.clipboard->Hold({"来晚了"});
    // The computer is not running. The phone, without a connection of its own, looks four times.
    const auto inboxes = d.cloud->sent().size();
    CHECK_EQ(Ask(d.phone, d.mac.Id(), 10, 0.4 * Patience()).failure, std::optional(Failure::NoAnswer));
    CHECK_EQ(d.cloud->sent().size(), inboxes + 1);
    CHECK_EQ_MSG(d.phone.OutboxSize(), 0u, "it is not said again later");

    // The answer that comes after that is taken off the service and shown nowhere.
    d.mac.link->Refresh();
    CHECK_EQ(d.cloud->WaitingFor(d.phone.Id()), 1u);
    d.phone.link->Refresh();
    CHECK_EQ(d.cloud->WaitingFor(d.phone.Id()), 0u);
    CHECK(d.phone.inbox->texts().empty());
    Rest({&d.mac, &d.phone});
    CHECK_EQ_MSG(d.cloud->WaitingFor(d.mac.Id()), 0u, "and it is not answered with a receipt");

    // The next request is one of its own: the late answer does not count for it.
    Pass(3, {&d.mac});
    d.mac.clipboard->Hold({"这一次的"});
    auto asking = Meanwhile([&] { CHECK_EQ(Ask(d.phone, d.mac.Id()).texts(), (std::vector<std::string>{"这一次的"})); });
    EVENTUALLY(d.cloud->WaitingFor(d.mac.Id()) == 1);
    d.mac.link->Refresh();
    asking.get();
}

TEST(clipboard, OnlyTheAnswerThatIsWaitedForCounts) {
    PairedDevices d;
    auto asking = Meanwhile([&] { CHECK_EQ(Ask(d.phone, d.mac.Id(), 10, 0.8 * Patience()).failure, std::optional(Failure::NoAnswer)); });
    EVENTUALLY(d.cloud->WaitingFor(d.mac.Id()) == 1);
    // An answer to another request, from the computer that is asked.
    Tell(DeviceMessage::ClipboardResponse({Bytes(16, '\7'), {}, {{"不是问的那一条", 0}}}), d.mac, d.phone, *d.cloud);
    asking.get();
    CHECK_EQ(d.cloud->WaitingFor(d.phone.Id()), 0u);
    // And one that nobody asked for at all.
    Tell(DeviceMessage::ClipboardResponse({Bytes(16, '\7'), {}, {{"没人问", 0}}}), d.mac, d.phone, *d.cloud);
    d.phone.link->Refresh();
    CHECK_EQ(d.cloud->WaitingFor(d.phone.Id()), 0u);
    CHECK(d.phone.inbox->texts().empty());
}

TEST(clipboard, AnOlderComputerIsToldApart) {
    PairedDevices d;
    // A version from before answers what it does not know with a receipt, as it does today.
    for (const auto& [reason, failure] : {std::pair(DeviceReceipt::Reason::Unsupported, Failure::NeedsUpdate), std::pair(DeviceReceipt::Reason::Invalid, Failure::Refused)}) {
        const std::size_t sent = d.cloud->sent().size();
        auto asking = Meanwhile([&, failure = failure] { CHECK_EQ(Ask(d.phone, d.mac.Id()).failure, std::optional(failure)); });
        EVENTUALLY(d.cloud->sent().size() == sent + 1);
        Tell(DeviceMessage::Receipt(LastId(*d.cloud), DeviceReceipt::Rejected(reason)), d.mac, d.phone, *d.cloud);
        asking.get();
    }
    // A receipt that says it was taken says nothing: the answer is still to come.
    const std::size_t sent = d.cloud->sent().size();
    auto asking = Meanwhile([&] { CHECK_EQ(Ask(d.phone, d.mac.Id(), 10, 0.6 * Patience()).failure, std::optional(Failure::NoAnswer)); });
    EVENTUALLY(d.cloud->sent().size() == sent + 1);
    Tell(DeviceMessage::Receipt(LastId(*d.cloud), DeviceReceipt::Accepted()), d.mac, d.phone, *d.cloud);
    asking.get();
}

TEST(clipboard, WhatThisVersionDoesToday) {
    // What the document relies on for versions from before: a kind nobody knows is answered with
    // a receipt, taken off the service, and shown nowhere.
    PairedDevices d;
    ByteWriter unknown(Bytes("\x09\x01", 2));
    unknown.Fill(DeviceMessage::kBlock);
    const Bytes id = TheCrypto().Random(16);
    const auto now = Seconds(d.phone.clock->now());
    const auto sealed = Envelope::Seal(unknown.data(), d.phone.Identity(), d.mac.OwnRecord(), id, now, now + Envelope::kLifetime, TheCrypto().Random(32));
    d.cloud->Inject(sealed.bytes, d.mac.Id(), d.phone.Id());
    d.mac.link->Refresh();
    CHECK(LastAnswer(*d.cloud, d.phone, d.mac) == DeviceMessage::Receipt(id, DeviceReceipt::Rejected(DeviceReceipt::Reason::Unsupported)));
    CHECK_EQ(d.cloud->WaitingFor(d.mac.Id()), 0u);
    CHECK(d.mac.inbox->texts().empty());
    CHECK_EQ(d.mac.State().problem, std::nullopt);
}

TEST(clipboard, OneRequestAtATimeToOneComputer) {
    PairedDevices d;
    auto asking = Meanwhile([&] { CHECK_EQ(Ask(d.phone, d.mac.Id(), 10, 0.8 * Patience()).failure, std::optional(Failure::NoAnswer)); });
    EVENTUALLY(d.cloud->WaitingFor(d.mac.Id()) == 1);
    CHECK_EQ(Ask(d.phone, d.mac.Id(), 10, 0.2).failure, std::optional(Failure::Pending));
    asking.get();
    CHECK_EQ_MSG(d.cloud->WaitingFor(d.mac.Id()), 1u, "the second one was never sent");
}

TEST(clipboard, WhatKeepsAPhoneFromAsking) {
    PairedDevices d;
    const std::size_t sent = d.cloud->sent().size();
    d.cloud->SetMember(false);
    CHECK_EQ(Ask(d.phone, d.mac.Id(), 10, 0.2).failure, std::optional(Failure::Membership));
    d.cloud->SetMember(true);
    CHECK_EQ(Ask(d.phone, DeviceIdentity::Create().id(), 10, 0.2).failure, std::optional(Failure::UnknownComputer));
    d.phone.connection->is_store_locked = true;
    CHECK_EQ(Ask(d.phone, d.mac.Id(), 10, 0.2).failure, std::optional(Failure::Storage));
    d.phone.connection->is_store_locked = false;
    d.phone.connection->RefuseSends(CloudError(ErrorKind::UnknownRecipient));
    const auto refused = Ask(d.phone, d.mac.Id(), 10, 0.2);
    CHECK_EQ(refused.failure, std::optional(Failure::Service));
    d.phone.connection->RefuseSends(CloudError(ErrorKind::Membership));
    CHECK_EQ(Ask(d.phone, d.mac.Id(), 10, 0.2).failure, std::optional(Failure::Membership));
    d.phone.connection->RefuseSends(std::nullopt);
    CHECK_EQ_MSG(d.cloud->sent().size(), sent, "none of them reached the computer");
    d.cloud->EndSignIns();
    CHECK_EQ(Ask(d.phone, d.mac.Id(), 10, 0.2).failure, std::optional(Failure::SignedOut));
}

TEST(clipboard, ClosingEndsTheWait) {
    PairedDevices d;
    auto asking = Meanwhile([&] {
        try {
            d.phone.link->RequestClipboard(d.mac.Id(), 10, 60);
            CHECK_MSG(false, "it should have been called off");
        } catch (const CancelledError&) {
        } catch (const DeviceClipboardError&) {
            CHECK_MSG(false, "called off is not an answer");
        }
    });
    EVENTUALLY(d.cloud->WaitingFor(d.mac.Id()) == 1);
    d.phone.link->Close();
    asking.get();
}

TEST(clipboard, Sentences) {
    using Error = DeviceClipboardError;
    for (const bool chinese : {true, false}) {
        std::set<std::string> said;
        for (const auto kind : {Failure::Off, Failure::NotPaired, Failure::Busy, Failure::Stale, Failure::Unavailable, Failure::Refused, Failure::NeedsUpdate, Failure::NoAnswer,
                                Failure::SignedOut, Failure::Membership, Failure::UnknownComputer, Failure::Pending, Failure::Storage}) {
            const std::string words = device_link_text::Clipboard(Error(kind), chinese);
            CHECK(!words.empty());
            CHECK_MSG(said.insert(words).second, words);
        }
        CHECK_EQ(device_link_text::Clipboard(Error(Failure::Service, CloudError(ErrorKind::Offline)), chinese),
                 device_link_text::Service(CloudError(ErrorKind::Offline), chinese, false));
        CHECK(!device_link_text::ClipboardEmpty(chinese).empty());
        CHECK(device_link_text::ClipboardTaken("我的手机", chinese).find("我的手机") != std::string::npos);
    }
    // The document's own words.
    CHECK_EQ(device_link_text::ClipboardSwitch(true), "允许我的手机取这台电脑的剪贴板");
    CHECK_EQ(device_link_text::ClipboardTaken("小白", true), "手机「小白」取了剪贴板");
    CHECK_EQ(device_link_text::Clipboard(Error(Failure::NoAnswer), true), "电脑没有回应");
    CHECK_EQ(device_link_text::Clipboard(Error(Failure::NeedsUpdate), true), "这台电脑上的犀术IME 需要更新");
    CHECK_EQ(device_link_text::Clipboard(Error(Failure::Off), true), "这台电脑没有打开“允许手机取剪贴板”");
    CHECK_EQ(device_link_text::ClipboardEmpty(true), "电脑的剪贴板里没有文字");
    std::set<std::string> names;
    for (int kind = 0; kind <= static_cast<int>(Failure::Service); ++kind) names.insert(Error(static_cast<Failure>(kind)).Name());
    CHECK_EQ(names.size(), 14u);
}

} // namespace xsime::service::testing
