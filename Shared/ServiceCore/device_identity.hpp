#pragma once
// Device keys and records: docs/protocols/identity.md.
#include "bytes.hpp"
#include "crypto.hpp"
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace xsime::service {

/// Which device: the first 16 bytes of SHA-256 over its signing key. `Short` is
/// what a log may show, so a whole identifier does not end up there by accident.
class DeviceId {
  public:
    static constexpr std::size_t kLength = 16;

    static std::optional<DeviceId> FromBytes(std::string_view bytes);
    static DeviceId OfSigningKey(std::string_view signing_key);
    /// The 26-character form used outside binary messages: lowercase base32 without padding.
    static std::optional<DeviceId> FromText(std::string_view text);

    const Bytes& bytes() const { return bytes_; }
    std::string text() const;
    std::string Short() const { return text().substr(0, 4) + "…"; }

    friend bool operator==(const DeviceId& a, const DeviceId& b) { return a.bytes_ == b.bytes_; }
    friend bool operator!=(const DeviceId& a, const DeviceId& b) { return !(a == b); }
    friend bool operator<(const DeviceId& a, const DeviceId& b) { return a.bytes_ < b.bytes_; }

  private:
    explicit DeviceId(Bytes bytes) : bytes_(std::move(bytes)) {}
    Bytes bytes_;
};

enum class Platform { MacOs, Ios, Android, Windows, Linux };

const char* Name(Platform platform);
std::optional<Platform> PlatformNamed(std::string_view name);
constexpr bool IsComputer(Platform platform) { return platform == Platform::MacOs || platform == Platform::Windows || platform == Platform::Linux; }

/// This device's two long-term keys. The private halves leave memory only for the
/// system's store of secrets.
class DeviceIdentity {
  public:
    /// New keys, which makes this a new device.
    static DeviceIdentity Create();
    /// From two seeds of 32 bytes; anything else is a bad key.
    DeviceIdentity(Bytes signing_seed, Bytes agreement_seed);

    const Bytes& signing_seed() const { return signing_seed_; }
    const Bytes& agreement_seed() const { return agreement_seed_; }
    const Bytes& signing_key() const { return signing_key_; }
    const Bytes& agreement_key() const { return agreement_key_; }
    const DeviceId& id() const { return id_; }

    Bytes Sign(std::string_view message) const { return TheCrypto().Sign(signing_seed_, message); }

  private:
    Bytes signing_seed_, agreement_seed_, signing_key_, agreement_key_;
    DeviceId id_;
};

/// A device's signed description of itself. One exists only after its signature was
/// checked, or because this device signed it.
class DeviceRecord {
  public:
    static constexpr std::size_t kMaximumLength = 900;
    static constexpr std::uint64_t kMaximumSequence = INT64_MAX;

    /// Reads a signed record. Unknown versions, trailing bytes and fields outside the
    /// document's limits are refused, then the signature is checked over the bytes as
    /// received.
    explicit DeviceRecord(Bytes signed_bytes);
    /// Signs a record for this device.
    DeviceRecord(const DeviceIdentity& identity, Platform platform, std::string_view name, std::uint64_t sequence);

    const Bytes& signing_key() const { return signing_key_; }
    const Bytes& agreement_key() const { return agreement_key_; }
    std::uint64_t sequence() const { return sequence_; }
    Platform platform() const { return platform_; }
    const std::string& name() const { return name_; }
    const std::string& inbox_relay() const { return inbox_relay_; }
    /// The record as signed: what is stored and sent.
    const Bytes& signed_bytes() const { return signed_; }
    const DeviceId& id() const { return *id_; }

    /// Whether this record may replace one stored for the same device: keys never
    /// change, and an older record never comes back.
    bool CanReplace(const DeviceRecord& stored) const {
        return signing_key_ == stored.signing_key_ && agreement_key_ == stored.agreement_key_ && sequence_ >= stored.sequence_;
    }

    /// The name as it may be shown. The other device wrote it, so nothing in it may
    /// rearrange the sentence around it.
    std::string ShownName() const;

    static bool IsValidName(std::string_view name);

    friend bool operator==(const DeviceRecord& a, const DeviceRecord& b) { return a.signed_ == b.signed_; }
    friend bool operator!=(const DeviceRecord& a, const DeviceRecord& b) { return !(a == b); }

  private:
    Bytes signing_key_, agreement_key_;
    std::uint64_t sequence_ = 0;
    Platform platform_ = Platform::Linux;
    std::string name_, inbox_relay_;
    Bytes signed_;
    std::optional<DeviceId> id_;
};

/// How a device's own list of paired devices is asked for a record.
using RecordLookup = std::function<std::optional<DeviceRecord>(const DeviceId&)>;

/// X25519 with the all-zero result refused as a bad key. A low-order public key
/// gives that result for every private key, so a key derived from it would be known
/// to everyone.
Bytes AgreedSecret(std::string_view private_key, std::string_view public_key);
/// Checks a key before it is stored: one low-order test is enough for all later uses.
void CheckAgreementKey(std::string_view public_key);

} // namespace xsime::service
