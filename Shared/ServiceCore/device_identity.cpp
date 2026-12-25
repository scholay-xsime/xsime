#include "device_identity.hpp"
#include "text.hpp"
#include "url.hpp"

namespace xsime::service {
namespace {
constexpr char kBase32[] = "abcdefghijklmnopqrstuvwxyz234567";
constexpr std::string_view kSignaturePrefix("xsime-device-record-v1\0", 23);

bool IsValidRelay(const std::string& relay) {
    if (relay.empty()) return true;
    if (relay.size() > 512) return false;
    const auto url = Url::Parse(relay);
    return url && (url->scheme == "https" || url->scheme == "wss") && !url->host.empty() && !url->has_user;
}

Bytes RecordBody(const DeviceIdentity& identity, Platform platform, std::string_view name, std::uint64_t sequence) {
    ByteWriter writer;
    writer.Integer(std::uint8_t{1});
    writer.Raw(identity.signing_key());
    writer.Raw(identity.agreement_key());
    writer.Integer(sequence);
    writer.String(Name(platform));
    writer.String(name);
    writer.String("");
    return writer.data() + identity.Sign(Bytes(kSignaturePrefix) + writer.data());
}

Bytes Checked(Bytes seed) {
    if (seed.size() != Crypto::kKeyLength) throw ProtocolError(Fault::BadKey);
    return seed;
}
} // namespace

std::optional<DeviceId> DeviceId::FromBytes(std::string_view bytes) {
    if (bytes.size() != kLength) return std::nullopt;
    return DeviceId(Bytes(bytes));
}

DeviceId DeviceId::OfSigningKey(std::string_view signing_key) { return DeviceId(TheCrypto().Sha256(signing_key).substr(0, kLength)); }

std::optional<DeviceId> DeviceId::FromText(std::string_view text) {
    if (text.size() != 26) return std::nullopt;
    Bytes out;
    std::uint32_t buffer = 0;
    int bits = 0;
    for (const char character : text) {
        const auto value = std::string_view(kBase32, 32).find(character);
        if (value == std::string_view::npos) return std::nullopt;
        buffer = buffer << 5 | static_cast<std::uint32_t>(value);
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>(static_cast<std::uint8_t>(buffer >> bits)));
        }
    }
    // 26 characters hold two bits more than the 16 bytes; they must be zero.
    if ((buffer & ((1u << bits) - 1)) != 0) return std::nullopt;
    return FromBytes(out);
}

std::string DeviceId::text() const {
    std::string out;
    std::uint32_t buffer = 0;
    int bits = 0;
    for (const char byte : bytes_) {
        buffer = buffer << 8 | static_cast<std::uint8_t>(byte);
        bits += 8;
        while (bits >= 5) {
            bits -= 5;
            out.push_back(kBase32[buffer >> bits & 31]);
        }
    }
    if (bits > 0) out.push_back(kBase32[buffer << (5 - bits) & 31]);
    return out;
}

const char* Name(Platform platform) {
    switch (platform) {
    case Platform::MacOs: return "macos";
    case Platform::Ios: return "ios";
    case Platform::Android: return "android";
    case Platform::Windows: return "windows";
    case Platform::Linux: return "linux";
    }
    return "";
}

std::optional<Platform> PlatformNamed(std::string_view name) {
    for (const Platform platform : {Platform::MacOs, Platform::Ios, Platform::Android, Platform::Windows, Platform::Linux})
        if (name == Name(platform)) return platform;
    return std::nullopt;
}

DeviceIdentity DeviceIdentity::Create() { return DeviceIdentity(TheCrypto().Random(Crypto::kKeyLength), TheCrypto().Random(Crypto::kKeyLength)); }

DeviceIdentity::DeviceIdentity(Bytes signing_seed, Bytes agreement_seed)
    : signing_seed_(Checked(std::move(signing_seed))), agreement_seed_(Checked(std::move(agreement_seed))),
      signing_key_(TheCrypto().SigningPublicKey(signing_seed_)), agreement_key_(TheCrypto().AgreementPublicKey(agreement_seed_)),
      id_(DeviceId::OfSigningKey(signing_key_)) {}

DeviceRecord::DeviceRecord(Bytes signed_bytes) {
    if (signed_bytes.size() > kMaximumLength || signed_bytes.size() <= Crypto::kSignatureLength) throw ProtocolError(Fault::Malformed);
    const Bytes body = signed_bytes.substr(0, signed_bytes.size() - Crypto::kSignatureLength);
    ByteReader reader(body);
    if (reader.Integer<std::uint8_t>() != 1) throw ProtocolError(Fault::UnsupportedVersion);
    signing_key_ = reader.Raw(Crypto::kKeyLength);
    agreement_key_ = reader.Raw(Crypto::kKeyLength);
    sequence_ = reader.Integer<std::uint64_t>();
    const auto platform = PlatformNamed(reader.String());
    if (!platform) throw ProtocolError(Fault::Malformed);
    platform_ = *platform;
    name_ = reader.String();
    inbox_relay_ = reader.String();
    reader.Finish();
    if (sequence_ > kMaximumSequence || !IsValidName(name_) || !IsValidRelay(inbox_relay_)) throw ProtocolError(Fault::Malformed);
    if (!TheCrypto().Verify(signing_key_, Bytes(kSignaturePrefix) + body, std::string_view(signed_bytes).substr(body.size())))
        throw ProtocolError(Fault::BadSignature);
    signed_ = std::move(signed_bytes);
    id_ = DeviceId::OfSigningKey(signing_key_);
}

DeviceRecord::DeviceRecord(const DeviceIdentity& identity, Platform platform, std::string_view name, std::uint64_t sequence)
    : DeviceRecord(RecordBody(identity, platform, name, sequence)) {}

bool DeviceRecord::IsValidName(std::string_view name) { return !name.empty() && name.size() <= 128 && !HasControlCharacters(name); }

std::string DeviceRecord::ShownName() const { return DisplayName(name_, Name(platform_)); }

Bytes AgreedSecret(std::string_view private_key, std::string_view public_key) {
    auto secret = TheCrypto().Agree(private_key, public_key);
    if (!secret) throw ProtocolError(Fault::BadKey);
    return *std::move(secret);
}

void CheckAgreementKey(std::string_view public_key) { (void)AgreedSecret(TheCrypto().Random(Crypto::kKeyLength), public_key); }

} // namespace xsime::service
