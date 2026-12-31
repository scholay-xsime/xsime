// The device protocols against docs/protocols/vectors, which a separate Python program
// made. Follows DeviceProtocolTests.swift.
#include "../device_envelope.hpp"
#include "../device_pairing.hpp"
#include "../device_storage.hpp"
#include "../settings_sync.hpp"
#include "../text.hpp"
#include "../url.hpp"
#include "harness.hpp"
#include <algorithm>
#include <random>

using namespace xsime::service;
using namespace xsime::service::testing;
using Json = nlohmann::json;

namespace {
struct Device {
    DeviceIdentity identity;
    DeviceRecord record;

    explicit Device(const Json& json) : identity(Hex(json.at("sign_seed")), Hex(json.at("kex_priv"))), record(Hex(json.at("signed_record"))) {
        CHECK_EQ(identity.id().text(), json.at("device_id").get<std::string>());
        CHECK(record.id() == identity.id());
        CHECK_EQ(record.name(), json.at("name").get<std::string>());
        CHECK_EQ(std::string(Name(record.platform())), json.at("platform").get<std::string>());
        CHECK_EQ(record.agreement_key(), Hex(json.at("kex_pub")));
        CHECK_EQ(identity.agreement_key(), record.agreement_key());
        CHECK_EQ(identity.signing_key(), Hex(json.at("sign_pub")));
    }
};

DeviceMessage Open(std::string_view bytes, const Device& device, const Device& peer, std::uint64_t now) {
    return Envelope::Authenticate(
               bytes, device.identity.id(), [&](const DeviceId& id) { return id == peer.record.id() ? std::optional(peer.record) : std::nullopt; }, static_cast<double>(now))
        .Open(device.identity);
}

Bytes Padded(Bytes data, const Json& entry) {
    if (entry.contains("pad_to")) data.resize(entry.at("pad_to").get<std::size_t>(), '\0');
    return data;
}

Bytes NewId() { return TheCrypto().Random(16); }
DeviceId NewDevice() { return DeviceIdentity::Create().id(); }
std::string Times(std::string_view text, int count) {
    std::string out;
    for (int index = 0; index < count; ++index) out += text;
    return out;
}
const RecordLookup kNobody = [](const DeviceId&) { return std::nullopt; };
std::string Text(const Json& entry, const char* name) { return entry.at(name).get<std::string>(); }
} // namespace

// Crypto

/// Published examples, so that an adapter is right by itself and not only like the other one.
TEST(crypto, KnownAnswers) {
    const Crypto& crypto = TheCrypto();
    CHECK_EQ(crypto.Sha256("abc"), Hex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    CHECK_EQ(crypto.HmacSha256("Jefe", "what do ya want for nothing?"), Hex("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));
    // A key longer than a block of the hash (RFC 4231, case 6).
    CHECK_EQ(crypto.HmacSha256(Bytes(131, '\xaa'), "Test Using Larger Than Block-Size Key - Hash Key First"), Hex("60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"));
    // RFC 5869, case 3: no salt and no info.
    CHECK_EQ(crypto.HkdfSha256(Bytes(22, '\x0b'), "", 42), Hex("8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d9d201395faa4b61a96c8"));
    // RFC 8032, tests 1 and 2.
    const Bytes seed = Hex("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60");
    CHECK_EQ(crypto.SigningPublicKey(seed), Hex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a"));
    CHECK_EQ(crypto.Sign(seed, ""), Hex("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"));
    CHECK(crypto.Verify(crypto.SigningPublicKey(seed), "", crypto.Sign(seed, "")));
    CHECK(!crypto.Verify(crypto.SigningPublicKey(seed), "x", crypto.Sign(seed, "")));
    CHECK(!crypto.Verify(crypto.SigningPublicKey(seed), "", crypto.Sign(seed, "").substr(1)));
    CHECK(!crypto.Verify("", "", crypto.Sign(seed, "")));
    // RFC 7748, section 6.1.
    const Bytes alice = Hex("77076d0a7318a57d3c16c17251b26645be4a8bda2c4a2a7f2a8f6e9d7ba7e9a8");
    const Bytes bob = Hex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
    CHECK(crypto.Agree(alice, crypto.AgreementPublicKey(bob)) == crypto.Agree(bob, crypto.AgreementPublicKey(alice)));
    CHECK_EQ(crypto.AgreementPublicKey(bob), Hex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f"));
    // RFC 8439, section 2.8.2.
    const Bytes key = Hex("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f"), nonce = Hex("070000004041424344454647"), associated = Hex("50515253c0c1c2c3c4c5c6c7");
    const std::string plaintext = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
    const Bytes sealed = crypto.Seal(key, nonce, associated, plaintext);
    CHECK_EQ(sealed.substr(0, 16), Hex("d31a8d34648e60db7b86afbc53ef7ec2"));
    CHECK_EQ(sealed.substr(sealed.size() - 16), Hex("1ae10b594f09e26a7e902ecbd0600691"));
    CHECK(crypto.Open(key, nonce, associated, sealed) == plaintext);
    CHECK(!crypto.Open(key, nonce, "", sealed));
    CHECK(!crypto.Open(key, nonce, associated, sealed.substr(1)));
    CHECK(!crypto.Open(key, nonce, associated, "short"));
    CHECK(crypto.Open(key, nonce, "", crypto.Seal(key, nonce, "", "")) == Bytes());
    CHECK_EQ(crypto.Random(0).size(), 0u);
    CHECK(crypto.Random(32) != crypto.Random(32));
}

// Identity

TEST(protocol, IdentityVector) {
    const Json vector = Vectors("identity");
    const DeviceRecord record(Hex(vector.at("signed_record")));
    CHECK_EQ(record.id().text(), Text(vector, "device_id"));
    CHECK_EQ(record.name(), "测试 iPhone");
    CHECK_EQ(record.sequence(), 7u);
    CHECK_EQ(record.inbox_relay(), "wss://relay.example/v1");
    const Bytes signed_bytes = record.signed_bytes();
    for (std::size_t index = 0; index < signed_bytes.size(); ++index) {
        Bytes changed = signed_bytes;
        changed[index] = static_cast<char>(changed[index] ^ 1);
        CHECK_REFUSED(DeviceRecord(changed));
    }
    CHECK_REFUSED(DeviceRecord(signed_bytes + '\0'));
    CHECK_REFUSED(DeviceRecord(signed_bytes.substr(0, signed_bytes.size() - 1)));
    CHECK_REFUSED(DeviceRecord(Bytes()));
}

TEST(protocol, RecordsThisDeviceSigns) {
    const auto identity = DeviceIdentity::Create();
    const DeviceRecord record(identity, Platform::MacOs, "书房的 Mac", 2);
    CHECK(DeviceRecord(record.signed_bytes()) == record);
    CHECK(record.id() == identity.id());
    const DeviceRecord later(identity, Platform::MacOs, "新名字", 3);
    CHECK(later.CanReplace(record));
    CHECK(!record.CanReplace(later));
    const DeviceIdentity other(identity.signing_seed(), TheCrypto().Random(32));
    CHECK_MSG(!DeviceRecord(other, Platform::MacOs, "a", 9).CanReplace(record), "a device's keys never change");
    for (const std::string& name : {std::string(), std::string(129, 'a'), std::string("a\nb"), std::string("a\0", 2), std::string("a\xff")})
        CHECK_REFUSED(DeviceRecord(identity, Platform::Ios, name, 1));
    CHECK_REFUSED(DeviceRecord(identity, Platform::Ios, "a", static_cast<std::uint64_t>(INT64_MAX) + 1));
}

TEST(protocol, DisplayNamesFitARecord) {
    CHECK_EQ(DisplayName("  我的\x07手机\n", "iPhone"), "我的手机");
    CHECK_EQ(DisplayName("\n\t", "iPhone"), "iPhone");
    const std::string family = "👨\u200D👩\u200D👧";
    CHECK_EQ(DisplayName(Times(family, 40), "x"), Times(family, 128 / 18));
    CHECK_EQ(DisplayName(std::string("名字\xff\xfe"), "x"), "名字");
}

TEST(protocol, ANameCannotRearrangeTheQuestion) {
    const auto identity = DeviceIdentity::Create();
    const std::string name = "我的\u202EenohPi\u2066 \u2028👨\u200D👩\u200D👧";
    const DeviceRecord record(identity, Platform::Ios, name, 1);
    CHECK_EQ(record.name(), name);
    CHECK_EQ(record.ShownName(), "我的enohPi 👨\u200D👩\u200D👧");
    CHECK_EQ(DeviceRecord(identity, Platform::Ios, "\u202E", 1).ShownName(), "ios");
    CHECK_REFUSED(DeviceRecord(identity, Platform::Ios, "a\nb", 1));
}

TEST(protocol, CharactersAsAPersonCountsThem) {
    CHECK_EQ(CharacterCount(""), 0u);
    CHECK_EQ(CharacterCount("你好，Mac"), 6u);
    CHECK_EQ(CharacterCount("👨\u200D👩\u200D👧"), 1u);
    CHECK_EQ(CharacterCount("👍🏽👍"), 2u);
    CHECK_EQ(CharacterCount("🇨🇳🇯🇵🇫"), 3u);
    CHECK_EQ(CharacterCount("e\u0301a\r\nb"), 4u);
    CHECK_EQ(CharacterCount("한국\u1112\u1161\u11ab"), 3u);
    CHECK_EQ(CharacterCount("❤\uFE0F1\uFE0F\u20E3"), 2u);
    CHECK_EQ(CharacterCount("a\u200Db"), 2u);
    CHECK_EQ(PrefixBytes("e\u0301e\u0301", 5), "e\u0301");
    CHECK_EQ(PrefixBytes("字字", 2), "");
    CHECK_EQ(Trimmed("\u3000 a b\u00A0\n"), "a b");
    CHECK_EQ(Trimmed(" \n"), "");
    for (const char* bad : {"\x80", "\xC0\x80", "\xE0\x80\x80", "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xF0\x9F\x91", "\xF5\x80\x80\x80"}) CHECK(!IsUtf8(bad));
    CHECK(IsUtf8("字é👨a"));
    CHECK(IsUtf8(std::string_view("a\0b", 3)));
}

TEST(protocol, DeviceIdsHaveOneSpellingAndHideWhenPrinted) {
    const DeviceId id = NewDevice();
    std::string upper = id.text();
    for (char& c : upper) c = static_cast<char>(c >= 'a' && c <= 'z' ? c - 32 : c);
    CHECK(DeviceId::FromText(id.text()) == id);
    CHECK_EQ(id.text().size(), 26u);
    CHECK(!DeviceId::FromText(upper));
    CHECK(!DeviceId::FromText(id.text().substr(1)));
    CHECK(!DeviceId::FromText(id.text() + "a"));
    // The last character carries three bits of data and two that must be zero.
    CHECK_EQ(DeviceId::FromBytes(Bytes(16, '\0'))->text(), std::string(26, 'a'));
    CHECK(!DeviceId::FromText(std::string(25, 'a') + "b"));
    CHECK_EQ(id.Short(), id.text().substr(0, 4) + "…");
}

TEST(protocol, Base64HasOneSpelling) {
    CHECK(Base64Decode("_-8") == Bytes("\xFF\xEF"));
    for (const char* bad : {"_-9", "_-8=", "/+8", "_-8\n", " _-8", "A", "Aé", "AAAAA"}) CHECK_MSG(!Base64Decode(bad), bad);
    CHECK(!Base64Decode(std::string_view("AA\0A", 4)));
    for (std::size_t count = 0; count < 40; ++count) {
        const Bytes data = TheCrypto().Random(count);
        CHECK(Base64Decode(Base64Encode(data)) == data);
    }
}

TEST(protocol, Addresses) {
    const auto url = Url::Parse("https://User@Example.test:8443/a/b?x=1&y=%E5%AD%97&x=2&z#f");
    REQUIRE(url);
    CHECK(url->has_user);
    CHECK_EQ(url->Origin(), "https://example.test:8443");
    CHECK_EQ(url->path, "/a/b");
    CHECK_EQ(url->QueryItems().size(), 3u);
    CHECK_EQ(url->QueryItems()[1].second, "字");
    CHECK_EQ(url->QueryItems()[0].second, "1");
    CHECK_EQ(Url::Parse("http://[::1]:80")->host, "::1");
    CHECK_EQ(Url::Parse("http://[::1]:80")->Origin(), "http://[::1]:80");
    CHECK_EQ(Url::Parse("xsime://sign-in?code=a")->host, "sign-in");
    for (const char* bad : {"", "example.test", "://x", "https://a b", "https://字.test", "https://a:99999", "https://a:x", "https://[::1", "1https://a", "https://a/%zz"})
        CHECK_MSG(!Url::Parse(bad), bad);
    CHECK_EQ(PercentEncode("xsime://sign-in 字"), "xsime%3A%2F%2Fsign-in%20%E5%AD%97");
}

TEST(protocol, Times) {
    CHECK(ParseTime("1970-01-01T00:00:00Z") == 0.0);
    CHECK(ParseTime("2026-12-24T19:49:00.500Z") == 1798141740.5);
    CHECK(ParseTime("2026-12-25T03:49:00+08:00") == 1798141740.0);
    CHECK(ParseTime("2028-02-29T00:00:00Z").has_value());
    for (const char* bad : {"", "2026-12-24", "2026-02-29T00:00:00Z", "2026-13-01T00:00:00Z", "2026-12-24T19:49:00", "2026-12-24T19:49:00Zx", "2026-12-24T19:49:00.Z"})
        CHECK_MSG(!ParseTime(bad), bad);
    CHECK_EQ(FormatTime(1798141740.5), "2026-12-24T19:49:00.500Z");
    for (const double time : {0.0, 951782400.0, 1709164800.0, 4102444799.0, 253402300799.0}) CHECK(ParseTime(FormatTime(time)) == time);
}

// Envelopes

namespace {
void CheckContent(const DeviceMessage& message, const Json& content, const std::string& name) {
    switch (message.kind) {
    case DeviceMessage::Kind::Text:
        CHECK_EQ_MSG(Text(content, "kind"), "text", name);
        CHECK_EQ_MSG(message.title, Text(content, "title"), name);
        CHECK_EQ_MSG(message.text, Text(content, "text"), name);
        break;
    case DeviceMessage::Kind::Receipt:
        CHECK_EQ_MSG(message.about, Hex(content.at("message_id")), name);
        CHECK_MSG(message.receipt == (content.at("status") == 1 ? DeviceReceipt::Accepted() : DeviceReceipt::Rejected(DeviceReceipt::Reason::TooLarge)), name);
        break;
    case DeviceMessage::Kind::Hello: CHECK_EQ_MSG(Text(content, "kind"), "hello", name); break;
    case DeviceMessage::Kind::DeviceRemoved:
        CHECK_EQ_MSG(message.device->bytes(), Hex(content.at("device")), name);
        CHECK_EQ_MSG(message.rotates, content.at("rotates").get<bool>(), name);
        break;
    case DeviceMessage::Kind::SyncKeyRequest: CHECK_EQ_MSG(message.about, Hex(content.at("key_id")), name); break;
    case DeviceMessage::Kind::SyncKey:
        CHECK_MSG(message.grant->key == SettingsSyncKey(2, Hex(content.at("adk"))), name);
        CHECK_MSG(message.grant->versions == (std::vector<DeviceSyncKeyGrant::Version>{{"settings", "shared", 41}}), name);
        CHECK_EQ_MSG(message.grant->removed.size(), content.at("removed").size(), name);
        for (std::size_t index = 0; index < message.grant->removed.size(); ++index) CHECK_EQ_MSG(message.grant->removed[index].bytes(), Hex(content.at("removed")[index]), name);
        break;
    case DeviceMessage::Kind::ClipboardRequest:
    case DeviceMessage::Kind::ClipboardResponse: CHECK_MSG(false, name + ": these have vectors of their own, see clipboard_tests.cpp"); break;
    }
}
} // namespace

TEST(protocol, EnvelopeVectors) {
    const Json vectors = Vectors("envelope");
    const Device mac(vectors.at("mac")), phone(vectors.at("phone"));
    const auto now = vectors.at("now").get<std::uint64_t>();
    CHECK(!vectors.at("valid").empty() && !vectors.at("invalid").empty());
    for (const auto& entry : vectors.at("valid")) {
        const std::string name = Text(entry, "name");
        const Bytes plaintext = Hex(entry.at("plaintext")), expected = Hex(entry.at("envelope")), ephemeral = Hex(entry.at("eph_priv"));
        const Bytes shared = AgreedSecret(ephemeral, mac.record.agreement_key());
        CHECK_EQ_MSG(shared, Hex(entry.at("shared")), name);
        CHECK_EQ_MSG(Envelope::Key(shared, std::string_view(expected).substr(0, 100), mac.record.agreement_key()), Hex(entry.at("key")), name);
        const auto sealed = Envelope::Seal(plaintext, phone.identity, mac.record, Hex(entry.at("id")), entry.at("created_at"), entry.at("expires_at"), ephemeral);
        // Unlike Apple's, these signatures are the same every time, so all of it has to fit.
        CHECK_EQ_MSG(sealed.bytes, expected, name);
        const DeviceMessage message = Open(expected, mac, phone, now);
        CheckContent(message, entry.at("content"), name);
        CHECK_EQ_MSG(message.Encode(), plaintext, name);
    }
    Bytes counted;
    for (int index = 0; index < 16; ++index) counted.push_back(static_cast<char>(index));
    for (const auto& entry : vectors.at("ignored_receipts")) CHECK_MSG(Open(Hex(entry.at("envelope")), mac, phone, now) == DeviceMessage::Receipt(counted, {}), Text(entry, "name"));
    for (const auto& entry : vectors.at("accepted_at_the_limit"))
        CHECK_MSG(Open(Hex(entry.at("envelope")), mac, phone, entry.at("now")) == DeviceMessage::Text("", "x"), Text(entry, "name"));
    for (const auto& entry : vectors.at("invalid"))
        CHECK_EQ_MSG(REFUSAL(Open(Padded(Hex(entry.at("envelope")), entry), mac, phone, entry.at("now"))), Text(entry, "error"), Text(entry, "name"));
}

TEST(protocol, LongestText) {
    const Json vectors = Vectors("envelope");
    const Device mac(vectors.at("mac")), phone(vectors.at("phone"));
    const Json& entry = vectors.at("longest_text");
    const std::string title(512, 't'), text = Times("字", 21'845) + "a";
    const auto sealed = Envelope::Seal(DeviceMessage::Text(title, text).Encode(), phone.identity, mac.record, Hex(entry.at("id")), entry.at("created_at"),
                                       entry.at("expires_at"), Hex(entry.at("eph_priv")));
    const std::string_view unsigned_part = std::string_view(sealed.bytes).substr(0, sealed.bytes.size() - 64);
    CHECK_EQ(unsigned_part.size(), entry.at("unsigned_length").get<std::size_t>());
    CHECK_EQ(TheCrypto().Sha256(unsigned_part), Hex(entry.at("unsigned_sha256")));
    CHECK(Open(sealed.bytes, mac, phone, vectors.at("now")) == DeviceMessage::Text(title, text));
    CHECK_REFUSED(DeviceMessage::Text("", text + "a").Encode());
    CHECK_REFUSED(DeviceMessage::Text(title + "t", "a").Encode());
    CHECK_REFUSED(DeviceMessage::Text("", "").Encode());
    CHECK_REFUSED(DeviceMessage::Text("", "\xff").Encode());
    // One byte more on the wire, properly encrypted and signed, is refused as well.
    ByteWriter longer(Bytes("\1\0\0\0", 4));
    longer.Integer(std::uint32_t{65'537});
    longer.Raw(std::string(65'537, 'a'));
    longer.Fill(DeviceMessage::kBlock);
    CHECK_EQ(REFUSAL(DeviceMessage::Decode(longer.data())), "bad_content");
}

/// Whoever carries an envelope sees its size and how long it is good for.
TEST(protocol, NeitherSizeNorLifetimeGivesTheKindAway) {
    const auto from = DeviceIdentity::Create(), to = DeviceIdentity::Create();
    const Bytes id = NewId();
    const double now = Now();
    const DeviceRecord recipient(to, Platform::MacOs, "Mac", 1);
    for (const auto& message : {DeviceMessage::Text("", "好"), DeviceMessage::Text("标题", Times("字", 70)), DeviceMessage::Receipt(id, DeviceReceipt::Accepted()),
                                DeviceMessage::Receipt(id, DeviceReceipt::Rejected(DeviceReceipt::Reason::Uncertain)), DeviceMessage::Hello(),
                                DeviceMessage::DeviceRemoved(from.id(), true), DeviceMessage::SyncKeyRequest(id),
                                DeviceMessage::SyncKey({SettingsSyncKey(1), {{"settings", "shared", 3}}, {}})}) {
        const auto sealed = Envelope::Seal(message, from, recipient, now);
        CHECK_EQ(sealed.bytes.size(), 436u);
        CHECK_EQ(sealed.expires_at, Seconds(now) + 7 * 86'400);
    }
    CHECK_EQ(Envelope::Seal(DeviceMessage::Text("", std::string(249, 'a')), from, recipient, now).bytes.size(), 436u + 256u);
}

TEST(protocol, EveryChangedByteOfAnEnvelopeIsRefused) {
    const Json vectors = Vectors("envelope");
    const Device mac(vectors.at("mac")), phone(vectors.at("phone"));
    const auto now = Seconds(Now());
    const auto sealed = Envelope::Seal(DeviceMessage::Text("a", "b"), phone.identity, mac.record, static_cast<double>(now));
    CHECK(Open(sealed.bytes, mac, phone, now) == DeviceMessage::Text("a", "b"));
    for (std::size_t index = 0; index < sealed.bytes.size(); ++index) {
        for (const int mask : {1, 0x80}) {
            Bytes changed = sealed.bytes;
            changed[index] = static_cast<char>(changed[index] ^ mask);
            CHECK_REFUSED(Open(changed, mac, phone, now));
        }
        CHECK_REFUSED(Open(std::string_view(sealed.bytes).substr(0, index), mac, phone, now));
    }
}

TEST(protocol, EveryEnvelopeHasItsOwnKeyAndId) {
    const Json vectors = Vectors("envelope");
    const Device mac(vectors.at("mac")), phone(vectors.at("phone"));
    std::set<Bytes> keys, ids, contents;
    for (int index = 0; index < 200; ++index) {
        const Bytes bytes = Envelope::Seal(DeviceMessage::Text("", "same"), phone.identity, mac.record, Now()).bytes;
        keys.insert(bytes.substr(68, 32));
        ids.insert(bytes.substr(4, 16));
        contents.insert(bytes.substr(100, bytes.size() - 164));
    }
    CHECK_EQ(keys.size(), 200u);
    CHECK_EQ(ids.size(), 200u);
    CHECK_EQ(contents.size(), 200u);
}

TEST(protocol, SealingToALowOrderKeyIsRefused) {
    const Json vectors = Vectors("envelope");
    const Device phone(vectors.at("phone"));
    for (const char* key : {"0000000000000000000000000000000000000000000000000000000000000000", "0100000000000000000000000000000000000000000000000000000000000000",
                            "e0eb7a7c3b41b8ae1656e3faf19fc46ada098deb9c32b1fd866205165f49b800", "5f9c95bca3508c24b1d0b1559c83ef5b04445cc4581c8e86d8224eddd09f1157",
                            "ecffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f", "edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
                            "eeffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f"}) {
        CHECK_EQ_MSG(REFUSAL(AgreedSecret(phone.identity.agreement_seed(), Hex(key))), "bad_key", key);
        CHECK_EQ_MSG(REFUSAL(CheckAgreementKey(Hex(key))), "bad_key", key);
    }
    CHECK_EQ(REFUSAL(CheckAgreementKey(phone.record.agreement_key())), "accepted");
}

TEST(protocol, ReceiptsAndKeyGrantsAreStrict) {
    const Bytes id(16, '\0');
    const auto receipt = [&](int status, int reason) {
        ByteWriter writer(Bytes(1, '\2') + id + static_cast<char>(status) + static_cast<char>(reason));
        writer.Fill(DeviceMessage::kBlock);
        return DeviceMessage::Decode(writer.data());
    };
    CHECK(receipt(1, 0) == DeviceMessage::Receipt(id, DeviceReceipt::Accepted()));
    CHECK(receipt(2, 5) == DeviceMessage::Receipt(id, DeviceReceipt::Rejected(DeviceReceipt::Reason::Uncertain)));
    CHECK_MSG(receipt(2, 200) == DeviceMessage::Receipt(id, DeviceReceipt::Rejected(DeviceReceipt::Reason::Other)), "a reason that is not known is still a no");
    for (const auto& [status, reason] : {std::pair(0, 0), std::pair(3, 0), std::pair(4, 7)}) CHECK(receipt(status, reason) == DeviceMessage::Receipt(id, {}));
    CHECK_REFUSED(DeviceMessage::Receipt(id, {}).Encode());
    CHECK_EQ(REFUSAL(DeviceMessage::Decode("")), "bad_content");
    std::vector<DeviceId> devices;
    for (int index = 0; index < 201; ++index) devices.push_back(*DeviceId::FromBytes(NewId()));
    DeviceSyncKeyGrant grant{SettingsSyncKey(1), {}, {devices.begin(), devices.begin() + 200}};
    CHECK(DeviceMessage::Decode(DeviceMessage::SyncKey(grant).Encode()) == DeviceMessage::SyncKey(grant));
    grant.removed = devices;
    CHECK_REFUSED(DeviceMessage::SyncKey(grant).Encode());
}

/// Bytes changed, cut off, added, or not from here at all. Nothing of that may be taken for
/// genuine, or be read as something that is written differently, or end the program.
TEST(protocol, DamagedInput) {
    const auto a = DeviceIdentity::Create(), b = DeviceIdentity::Create();
    const double now = Now();
    const DeviceRecord of_a(a, Platform::MacOs, "测试 Mac", 1), of_b(b, Platform::Ios, "测试 iPhone", 1);
    const SettingsSyncKey key(1);
    const PairingCode code(a.id());
    const Bytes envelope = Envelope::Seal(DeviceMessage::Text("t", "正文"), a, of_b, now).bytes;
    const std::vector<Bytes> messages{DeviceMessage::Text("标题", "正文 text").Encode(), DeviceMessage::Receipt(Bytes(16, '\0'), DeviceReceipt::Accepted()).Encode(),
                                      DeviceMessage::Hello().Encode(), DeviceMessage::DeviceRemoved(a.id(), true).Encode(), DeviceMessage::SyncKeyRequest(key.Id()).Encode(),
                                      DeviceMessage::SyncKey({key, {{"settings", "shared", 3}}, {a.id(), b.id()}}).Encode()};
    const Bytes request = PairingMessage::Make(PairingMessage::Kind::Request, PairingMessage::Reason::None, code, b, of_b, a.id(), std::nullopt, now).bytes();
    const Bytes document = SettingsSyncDocument({{"a", SettingValue::Flag(true), 5, a.id()}, {"b", SettingValue::Text("zh>en"), 6, b.id()}}).Encode();
    const Bytes object = settings_object::Seal(document, key, 1);
    DeviceReplayLog log(0);
    for (int index = 0; index < 5; ++index) log.Record(TheCrypto().Random(16), 1'000, index % 2 == 0 ? std::optional(DeviceReceipt::Accepted()) : std::nullopt, true, 10);
    (void)log.Refuses(a.id(), 10);
    CHECK(DeviceReplayLog::Decode(log.Encode()) == log);

    std::mt19937 generator(std::random_device{}());
    const auto any = [&](std::size_t from, std::size_t to) { return std::uniform_int_distribution<std::size_t>(from, to)(generator); };
    const auto byte = [&] { return static_cast<char>(any(0, 255)); };
    const auto damaged = [&](Bytes bytes) {
        switch (any(0, 9)) {
        case 0: bytes.resize(bytes.size() - any(1, bytes.size())); break;
        case 1:
            for (std::size_t count = any(1, 40); count > 0; --count) bytes.push_back(byte());
            break;
        case 2: bytes.insert(bytes.begin() + static_cast<std::ptrdiff_t>(any(0, bytes.size())), byte()); break;
        case 3:
            bytes.resize(any(0, 399));
            for (char& one : bytes) one = byte();
            break;
        case 4: {
            // Lengths and counts at their largest.
            const std::size_t start = any(0, bytes.size() - 1), end = std::min(bytes.size(), start + any(1, 8));
            for (std::size_t index = start; index < end; ++index) bytes[index] = '\xFF';
            break;
        }
        default:
            for (std::size_t count = any(1, 6); count > 0; --count) bytes[any(0, bytes.size() - 1)] = byte();
        }
        return bytes;
    };
    for (std::size_t round = 0; round < 3000; ++round) {
        const Bytes message = damaged(messages[round % messages.size()]);
        try {
            const DeviceMessage read = DeviceMessage::Decode(message);
            const bool is_vague = read.kind == DeviceMessage::Kind::Receipt
                                  && (read.receipt.status == DeviceReceipt::Status::Ignored || read.receipt.reason == DeviceReceipt::Reason::Other);
            if (!is_vague) CHECK_MSG(read.Encode() == message, "read as something else than it says");
        } catch (const ProtocolError&) {
        }
        const Bytes changed = damaged(document);
        try {
            CHECK(SettingsSyncDocument::Decode(changed).Encode() == changed);
        } catch (const ProtocolError&) {
        }
        (void)REFUSAL(DeviceReplayLog::Decode(damaged(log.Encode())));
        (void)REFUSAL(PairingCode::Scanned(damaged(code.text())));
        (void)DeviceId::FromText(damaged(a.id().text()));
        try {
            CHECK(SettingsSyncKey::IsGeneration(settings_object::ReadHead(damaged(object)).generation));
        } catch (const ProtocolError&) {
        }
        if (round % 5 != 0) continue;
        const Bytes sealed = damaged(envelope), record = damaged(of_a.signed_bytes()), asked = damaged(request), stored = damaged(object);
        if (sealed != envelope) CHECK_REFUSED(Envelope::Authenticate(sealed, b.id(), [&](const DeviceId&) { return of_a; }, now));
        if (record != of_a.signed_bytes()) CHECK_REFUSED(DeviceRecord(record));
        if (asked != request) CHECK_REFUSED(PairingMessage(asked).Verified(code));
        if (stored != object) CHECK_REFUSED(settings_object::Open(stored, key, 1));
    }
}

// Pairing

TEST(protocol, PairingVectors) {
    const Json vectors = Vectors("pairing");
    const Device mac(vectors.at("mac")), phone(vectors.at("phone"));
    const double now = vectors.at("now").get<double>();
    const PairingCode code(mac.identity.id(), Hex(vectors.at("secret")));
    CHECK_EQ(code.text(), Text(vectors, "qr"));
    CHECK(PairingCode::Scanned(code.text()) == code);
    CHECK_EQ(code.Session(), Hex(vectors.at("session")));
    CHECK_EQ(code.MacKey(), Hex(vectors.at("mac_key")));
    for (const auto& entry : vectors.at("invalid_qr")) CHECK_EQ_MSG(REFUSAL(PairingCode::Scanned(Text(entry, "qr"))), Text(entry, "error"), Text(entry, "name"));

    const Bytes request = Hex(vectors.at("request"));
    PairingHost host(mac.identity, mac.record, code);
    const PairingGuest guest(code, request, phone.identity.id());
    CHECK(!vectors.at("invalid").empty());
    for (const auto& entry : vectors.at("invalid")) {
        const Bytes message = Hex(entry.at("message"));
        const std::string name = Text(entry, "name"), error = Text(entry, "error");
        if (Text(entry, "receiver") == "mac") {
            const auto event = host.Receive(message, kNobody, {}, now);
            CHECK_MSG(event.kind == PairingHost::Event::Kind::Ignored, name);
            CHECK_EQ_MSG(std::string(Name(event.fault)), error, name);
            CHECK_MSG(host.IsOpen(), "an invalid message must not use up the code: " + name);
        } else {
            const auto event = guest.Receive(message, kNobody);
            CHECK_MSG(event.kind == PairingGuest::Event::Kind::Ignored, name);
            CHECK_EQ_MSG(std::string(Name(event.fault)), error, name);
        }
    }
    const auto asked = host.Receive(request, kNobody, {}, now);
    CHECK(asked.kind == PairingHost::Event::Kind::Ask);
    CHECK_EQ(asked.name, "测试 iPhone");
    CHECK(asked.platform == Platform::Ios);
    CHECK(!host.IsOpen());
    const auto accepted = guest.Receive(Hex(vectors.at("accept")), kNobody);
    CHECK(accepted.kind == PairingGuest::Event::Kind::Accepted && accepted.record == mac.record);
    for (const auto& entry : vectors.at("decline")) {
        const auto declined = guest.Receive(Hex(entry.at("message")), kNobody);
        CHECK(declined.kind == PairingGuest::Event::Kind::Declined);
        CHECK_EQ(static_cast<int>(declined.reason), entry.at("counts_as").get<int>());
    }
}

namespace {
/// A computer that shows a code and phones that scan it, without anything between them.
struct Pairing {
    DeviceIdentity mac = DeviceIdentity::Create(), phone = DeviceIdentity::Create();
    DeviceRecord mac_record{mac, Platform::MacOs, "Mac", 1}, phone_record{phone, Platform::Ios, "手机", 1};
    double now = Now();
    Instant start = ContinuousClock::now();
    PairingHost host{mac, mac_record, std::nullopt, start};

    PairingGuest Guest() const { return PairingGuest(host.code().text(), phone, phone_record, now, start); }
    RecordLookup KnowsMac() const {
        return [record = mac_record](const DeviceId&) { return record; };
    }
    Instant After(double seconds) const { return start + Span(seconds); }
};
using HostEvent = PairingHost::Event::Kind;
using GuestEvent = PairingGuest::Event::Kind;
using Reason = PairingMessage::Reason;
} // namespace

/// The phone listens for that as long as the code would have been good, and no longer.
TEST(protocol, APairingCanBeTakenBackForFiveMinutes) {
    Pairing pairing;
    const auto guest = pairing.Guest();
    (void)pairing.host.Receive(guest.request(), kNobody, {}, pairing.now, pairing.start);
    const Bytes yes = pairing.host.Allow(pairing.now).second;
    CHECK(pairing.host.Allowed() == pairing.phone.id());
    const auto paired = guest.Accepted(pairing.After(200));
    const auto [device, no] = pairing.host.Decline(Reason::CodeSeen, pairing.now);
    CHECK(device == pairing.phone.id());
    CHECK(!pairing.host.Allowed());
    const auto heard = paired.Receive(no, pairing.KnowsMac(), pairing.After(499));
    CHECK(heard.kind == GuestEvent::Declined && heard.reason == Reason::CodeSeen);
    const auto late = paired.Receive(no, pairing.KnowsMac(), pairing.After(500));
    CHECK(late.kind == GuestEvent::Ignored && late.fault == Fault::Expired);
    // Whoever missed it asks again, and no longer gets the yes.
    const auto again = pairing.host.Receive(guest.request(), kNobody, {}, pairing.now, pairing.start);
    CHECK(again.kind == HostEvent::Answer && again.answer == no && again.device == pairing.phone.id());
    CHECK(yes != no);
    CHECK_REFUSED(pairing.host.Decline(Reason::Declined, pairing.now));
    CHECK_REFUSED(pairing.host.Allow(pairing.now));
}

TEST(protocol, ACodeExpires) {
    Pairing pairing;
    const auto guest = pairing.Guest();
    auto event = pairing.host.Receive(guest.request(), kNobody, {}, pairing.now, pairing.After(300));
    CHECK(event.kind == HostEvent::Ignored && event.fault == Fault::Expired);
    event = pairing.host.Receive(guest.request(), kNobody, {}, pairing.now, pairing.After(299));
    CHECK(event.kind == HostEvent::Ask && event.name == "手机" && event.platform == Platform::Ios);
    const auto [device, answer] = pairing.host.Allow(pairing.now);
    CHECK(device == pairing.phone_record);
    CHECK(guest.Receive(answer, kNobody, pairing.After(300)).fault == Fault::Expired);
    CHECK(guest.Receive(answer, kNobody, pairing.After(299)).record == pairing.mac_record);
    // The same request gets the same answer, another one from the same phone gets none.
    event = pairing.host.Receive(guest.request(), kNobody, {}, pairing.now, pairing.start);
    CHECK(event.kind == HostEvent::Answer && event.answer == answer && event.device == pairing.phone.id());
    const PairingGuest other(pairing.host.code().text(), pairing.phone, pairing.phone_record, pairing.now + 1);
    event = pairing.host.Receive(other.request(), kNobody, {}, pairing.now, pairing.start);
    CHECK(event.kind == HostEvent::Ignored && event.fault == Fault::Replayed);
}

/// Two came with one code: both get a no, and the same no when they ask again.
TEST(protocol, BothWhoCameWithOneCodeAreRefused) {
    for (const bool allows : {false, true}) {
        Pairing pairing;
        const auto second = DeviceIdentity::Create();
        const std::vector<PairingGuest> guests{pairing.Guest(),
                                               PairingGuest(pairing.host.code().text(), second, DeviceRecord(second, Platform::Ios, "手机", 1), pairing.now)};
        (void)pairing.host.Receive(guests[0].request(), kNobody, {}, pairing.now);
        if (allows) (void)pairing.host.Allow(pairing.now);
        const auto event = pairing.host.Receive(guests[1].request(), kNobody, {}, pairing.now);
        REQUIRE(event.kind == HostEvent::Conflict && event.refusals.size() == 2);
        CHECK(event.device == (allows ? std::optional(pairing.phone.id()) : std::nullopt));
        CHECK(event.refusals[0].device == pairing.phone.id() && event.refusals[1].device == second.id());
        for (std::size_t index = 0; index < 2; ++index) {
            const auto heard = guests[index].Receive(event.refusals[index].answer, kNobody);
            CHECK(heard.kind == GuestEvent::Declined && heard.reason == Reason::CodeSeen);
            const auto again = pairing.host.Receive(guests[index].request(), kNobody, {}, pairing.now);
            CHECK(again.kind == HostEvent::Answer && again.answer == event.refusals[index].answer && again.device == event.refusals[index].device);
        }
        CHECK(!pairing.host.Allowed());
        CHECK_REFUSED(pairing.host.Allow(pairing.now));
    }
}

TEST(protocol, APairedDeviceCannotComeBackWithOtherKeys) {
    Pairing pairing;
    const DeviceRecord stored(pairing.phone, Platform::Ios, "手机", 5);
    const DeviceIdentity changed(pairing.phone.signing_seed(), TheCrypto().Random(32));
    for (const auto& [identity, sequence] : {std::pair(changed, 9), std::pair(pairing.phone, 4)}) {
        const PairingGuest guest(pairing.host.code().text(), identity, DeviceRecord(identity, Platform::Ios, "手机", static_cast<std::uint64_t>(sequence)), pairing.now);
        const auto event = pairing.host.Receive(guest.request(), [&](const DeviceId&) { return stored; }, {}, pairing.now);
        CHECK(event.kind == HostEvent::Ignored && event.fault == Fault::BadRecord);
    }
}

TEST(protocol, ARemovedPhoneThatDoesNotKnowIsToldWhenItScans) {
    // A service that lets the removed device register again.
    Pairing pairing;
    const auto guest = pairing.Guest();
    const auto event = pairing.host.Receive(guest.request(), kNobody, {pairing.phone.id()}, pairing.now);
    REQUIRE(event.kind == HostEvent::Answer && event.refused == Reason::Removed);
    const auto heard = guest.Receive(event.answer, kNobody);
    CHECK(heard.kind == GuestEvent::Declined && heard.reason == Reason::Removed);
    CHECK_REFUSED(pairing.host.Allow(pairing.now));
}

// Settings sync

namespace {
std::vector<SettingsSyncItem> Items(const Json& json) {
    std::vector<SettingsSyncItem> items;
    for (const auto& item : json)
        items.emplace_back(Text(item, "name"), item.at("modified_at").get<std::uint64_t>(), *DeviceId::FromBytes(Hex(item.at("device"))), item.at("type").get<std::uint8_t>(),
                           Hex(item.at("value")));
    return items;
}
} // namespace

TEST(protocol, SettingsSyncVectors) {
    const Json vectors = Vectors("settings-sync");
    const SettingsSyncKey key(vectors.at("generation").get<std::uint32_t>(), Hex(vectors.at("adk")));
    CHECK_EQ(key.Id(), Hex(vectors.at("key_id")));
    CHECK_EQ(key.ClassKey("settings"), Hex(vectors.at("class_key")));
    CHECK_EQ(key.ClassKey("phrases"), Hex(vectors.at("other_class_key").at("key")));
    const Bytes nonce = Hex(vectors.at("nonce"));
    for (const auto& entry : vectors.at("valid")) {
        const Bytes plaintext = Hex(entry.at("plaintext")), object = Hex(entry.at("object"));
        const auto version = entry.at("version").get<std::uint64_t>();
        CHECK_EQ(settings_object::Seal(plaintext, key, version, "settings", "shared", nonce), object);
        CHECK_EQ(settings_object::Open(object, key, version), plaintext);
        const auto document = SettingsSyncDocument::Decode(plaintext);
        CHECK(document.items() == Items(entry.at("items")));
        CHECK_EQ(document.Encode(), plaintext);
    }
    CHECK(!vectors.at("invalid").empty());
    for (const auto& entry : vectors.at("invalid"))
        CHECK_EQ_MSG(REFUSAL(SettingsSyncDocument::Decode(settings_object::Open(Padded(Hex(entry.at("object")), entry), key, entry.at("version").get<std::uint64_t>()))),
                     Text(entry, "error"), Text(entry, "name"));
    for (const auto& entry : vectors.at("merge")) {
        const SettingsSyncDocument left(Items(entry.at("left"))), right(Items(entry.at("right")));
        CHECK_MSG(left.Merged(right).items() == Items(entry.at("result")), Text(entry, "name"));
        CHECK_MSG(right.Merged(left).items() == Items(entry.at("result")), Text(entry, "name") + " the other way round");
    }
}

TEST(protocol, MergingInAnyOrderGivesTheSameSettings) {
    std::mt19937 generator(std::random_device{}());
    const auto any = [&](std::size_t count) { return std::uniform_int_distribution<std::size_t>(0, count - 1)(generator); };
    const std::vector<DeviceId> devices{NewDevice(), NewDevice(), NewDevice()};
    const std::vector<SettingValue> values{SettingValue::Standard(), SettingValue::Flag(true), SettingValue::Flag(false), SettingValue::Text("a"), SettingValue::Text("b")};
    const auto document = [&] {
        std::vector<SettingsSyncItem> items;
        for (int index = 0; index < 6; ++index)
            if (any(2) == 0) items.emplace_back("s" + std::to_string(index), values[any(values.size())], any(3), devices[any(3)]);
        return SettingsSyncDocument(items);
    };
    for (int round = 0; round < 500; ++round) {
        const auto a = document(), b = document(), c = document();
        CHECK(a.Merged(b) == b.Merged(a));
        CHECK(a.Merged(b).Merged(c) == a.Merged(b.Merged(c)));
        CHECK(a.Merged(a) == a);
        CHECK(a.Merged(b).Merged(b) == a.Merged(b));
        CHECK(SettingsSyncDocument::Decode(a.Encode()) == a);
    }
}

TEST(protocol, AChangeMadeHereReplacesOneFromAClockThatRunsAhead) {
    const DeviceId me = NewDevice(), ahead = NewDevice();
    const std::string speak = synced_settings::kSpeakTranslation;
    const SettingsSyncDocument document({{speak, SettingValue::Flag(true), 9'000'000, ahead}});
    CHECK_MSG(document.Recording({{speak, SettingValue::Flag(true)}}, me, 5) == document, "nothing changed");
    const auto changed = document.Recording({{speak, SettingValue::Flag(false)}}, me, 5);
    CHECK_EQ(changed.Find(speak)->modified_at(), 9'000'001u);
    CHECK(document.Merged(changed).Find(speak)->Setting() == SettingValue::Flag(false));
    CHECK_MSG(document.Recording({{speak, SettingValue::Standard()}}, me, 5).Find(speak)->type() == 0, "a removal is a change");

    // As far ahead as a time can be. There is no later one, and nothing may run over.
    const SettingsSyncDocument last({{speak, SettingValue::Flag(true), SettingsSyncItem::kMaximumTime, ahead}});
    CHECK_EQ(last.Recording({{speak, SettingValue::Flag(false)}}, me, UINT64_MAX).Find(speak)->modified_at(), SettingsSyncItem::kMaximumTime);
    CHECK_REFUSED(SettingsSyncItem("a", SettingValue::Flag(true), SettingsSyncItem::kMaximumTime + 1, me));
}

TEST(protocol, NumbersThatNobodyCountsUpToAreRefused) {
    for (const std::uint32_t generation : {0u, 0x80000000u, 0xFFFFFFFFu}) CHECK_REFUSED(SettingsSyncKey(generation));
    const SettingsSyncKey key(0x7FFFFFFFu);
    const Bytes plaintext("\1\0\0", 3);
    CHECK_EQ(REFUSAL(settings_object::Seal(plaintext, key, INT64_MAX)), "accepted");
    CHECK_REFUSED(settings_object::Seal(plaintext, key, static_cast<std::uint64_t>(INT64_MAX) + 1));
    DeviceVault::Sync sync;
    CHECK(sync.CanFollow(1'001'000) && !sync.CanFollow(1'001'001));
    sync.key = SettingsSyncKey(2'000'000);
    CHECK(sync.CanFollow(2'001'000) && !sync.CanFollow(2'001'001));
    sync.key = key;
    CHECK_MSG(sync.CanFollow(INT32_MAX), "nothing runs over here either");
}

TEST(protocol, JoiningKeepsWhatIsThere) {
    const DeviceId me = NewDevice(), other = NewDevice();
    const SettingsSyncDocument document({{"b", SettingValue::Flag(true), 1, other}});
    const auto joined = document.Joined({{"a", SettingValue::Text("mine")}, {"b", SettingValue::Flag(false)}, {"c", SettingValue::Standard()}}, me, 10);
    REQUIRE(joined.items().size() == 2);
    CHECK_EQ(joined.items()[0].name(), "a");
    CHECK(*joined.Find("b") == *document.Find("b"));
}

TEST(protocol, DocumentLimits) {
    const DeviceId me = NewDevice();
    const auto items = [&](int count, std::size_t bytes = 1) {
        std::vector<SettingsSyncItem> all;
        for (int index = 0; index < count; ++index) all.emplace_back("x/" + std::to_string(index), 1, me, std::uint8_t{2}, Bytes(bytes, 'a'));
        return all;
    };
    CHECK_EQ(REFUSAL(SettingsSyncDocument(items(1000)).Encode()), "accepted");
    CHECK_REFUSED(SettingsSyncDocument(items(1001)).Encode());
    CHECK_REFUSED(SettingsSyncDocument(items(100, 4096)).Encode());
    auto twice = items(2);
    twice.push_back(twice.front());
    CHECK_REFUSED(SettingsSyncDocument(twice));
    CHECK_REFUSED(SettingsSyncItem("x", 1, me, std::uint8_t{2}, Bytes(4097, 'a')));
    ByteWriter writer(Bytes(1, '\1'));
    writer.Integer(std::uint16_t{1001});
    for (int index = 0; index < 1001; ++index) {
        char name[8];
        std::snprintf(name, sizeof name, "%04d", index);
        writer.String(name);
        writer.Integer(std::uint64_t{1});
        writer.Raw(me.bytes());
        writer.Integer(std::uint8_t{1});
        writer.Integer(std::uint32_t{1});
        writer.Raw("\1");
    }
    CHECK_EQ(REFUSAL(SettingsSyncDocument::Decode(writer.data())), "bad_content");
}

TEST(protocol, OnlyKnownSettingsAndValuesAreApplied) {
    using synced_settings::Accepts;
    const std::string languages = synced_settings::kTranslationLanguages, speak = synced_settings::kSpeakTranslation;
    CHECK(Accepts(SettingValue::Flag(true), "habit/wubi86/full_shape"));
    CHECK(Accepts(SettingValue::Standard(), "habit/lingxi_wubi/ascii_punct"));
    CHECK(!Accepts(SettingValue::Flag(true), "habit/wubi86/ascii_mode"));
    CHECK(!Accepts(SettingValue::Flag(true), "ai/key"));
    CHECK(!Accepts(SettingValue::Text("x"), speak));
    CHECK(!Accepts(SettingValue::Text("x"), "habit/wubi86/full_shape"));
    CHECK(!Accepts(SettingValue::Flag(true), languages));
    CHECK(Accepts(SettingValue::Text("zh-Hans>en"), languages));
    for (const char* bad : {"en>en", "en", "en>", ">en", "a>b>c", "en>zh-Hans>ja", "zh Hans>en", "zh/Hans>en", "x>en", "en> zh", "en>中文"})
        CHECK_MSG(!Accepts(SettingValue::Text(bad), languages), bad);
    CHECK_EQ(synced_settings::Names().size(), 12u);
    std::size_t listed = 0;
    for (const auto& group : synced_settings::Groups()) listed += group.names.size();
    CHECK_EQ(listed, 12u);
    for (const auto& name : synced_settings::Names()) CHECK(Accepts(SettingValue::Standard(), name));
    const SettingValues chosen = synced_settings::WithoutDefaults({{languages, SettingValue::Text("zh-Hans>en")}, {speak, SettingValue::Flag(true)}, {"other", SettingValue::Flag(true)}});
    CHECK(chosen == (SettingValues{{languages, SettingValue::Standard()}, {speak, SettingValue::Flag(true)}}));
    CHECK(synced_settings::WithDefaults(chosen).at(languages) == SettingValue::Text("zh-Hans>en"));
}

TEST(protocol, OlderOrForkedObjectsAreRefused) {
    const auto seen = SettingsSyncMark::Of("\1", 2, 7);
    CHECK_EQ(REFUSAL(seen.Check(seen)), "accepted");
    CHECK_EQ(REFUSAL(seen.Check(SettingsSyncMark::Of("\2", 2, 8))), "accepted");
    CHECK_EQ_MSG(REFUSAL(seen.Check(SettingsSyncMark::Of("\2", 3, 1))), "accepted", "a new key starts a new order");
    CHECK_EQ(REFUSAL(seen.Check(SettingsSyncMark::Of("\1", 2, 6))), "rolled_back");
    CHECK_EQ(REFUSAL(seen.Check(SettingsSyncMark::Of("\1", 1, 99))), "rolled_back");
    CHECK_EQ(REFUSAL(seen.Check(SettingsSyncMark::Of("\2", 2, 7))), "inconsistent");
    const SettingsSyncMark told{2, 7, std::nullopt};
    CHECK_EQ_MSG(REFUSAL(told.Check(seen)), "accepted", "a version we were only told about");
    CHECK(told.Raised(seen) == seen && seen.Raised(told) == seen);
}
