#pragma once
// End-to-end encrypted, signed messages between paired devices: docs/protocols/envelope.md.
#include "clock.hpp"
#include "device_clipboard.hpp"
#include "device_identity.hpp"
#include "settings_sync.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace xsime::service {

/// What a receipt says about a text, or about the news that a device was removed.
struct DeviceReceipt {
    enum class Status : std::uint8_t {
        /// A status for later versions. Not acted on.
        Ignored = 0,
        Accepted = 1,
        Rejected = 2,
    };
    enum class Reason : std::uint8_t {
        None = 0,
        TooLarge = 1,
        Blocked,
        Unsupported,
        Invalid,
        /// The recipient lost its record of what it has had, and cannot tell whether
        /// this was in it.
        Uncertain,
        /// A reason a newer version gives.
        Other = 255,
    };

    Status status = Status::Ignored;
    Reason reason = Reason::None;

    static DeviceReceipt Accepted() { return {Status::Accepted, Reason::None}; }
    static DeviceReceipt Rejected(Reason reason) { return {Status::Rejected, reason}; }
    static DeviceReceipt Read(std::uint8_t status, std::uint8_t reason);

    friend bool operator==(const DeviceReceipt& a, const DeviceReceipt& b) { return a.status == b.status && a.reason == b.reason; }
    friend bool operator!=(const DeviceReceipt& a, const DeviceReceipt& b) { return !(a == b); }
};

/// The key of the account's synced settings, as one device hands it to another.
struct DeviceSyncKeyGrant {
    struct Version {
        std::string class_name, object;
        std::uint64_t version = 0;
        friend bool operator==(const Version& a, const Version& b) { return a.class_name == b.class_name && a.object == b.object && a.version == b.version; }
    };

    SettingsSyncKey key;
    /// The highest version of each object the sender has seen.
    std::vector<Version> versions;
    /// Devices the sender no longer trusts.
    std::vector<DeviceId> removed;

    friend bool operator==(const DeviceSyncKeyGrant& a, const DeviceSyncKeyGrant& b) { return a.key == b.key && a.versions == b.versions && a.removed == b.removed; }
};

/// The content of an envelope. The number of each kind is the one on the wire; a new
/// kind of message gets the next one here and in the document.
struct DeviceMessage {
    enum class Kind : std::uint8_t { Text = 1, Receipt, Hello, DeviceRemoved, SyncKeyRequest, SyncKey, ClipboardRequest, ClipboardResponse };

    static constexpr std::size_t kMaximumTitleBytes = 512;
    static constexpr std::size_t kMaximumTextBytes = 65'536;
    static constexpr std::size_t kMaximumGrantVersions = 32;
    static constexpr std::size_t kMaximumRemovedDevices = 200;
    /// Every content is filled up with zeros to a multiple of this, so that its length
    /// does not say what it is or, within one block, how long a text is.
    static constexpr std::size_t kBlock = 256;

    Kind kind = Kind::Hello;
    /// Text
    std::string title, text;
    /// Receipt: the message it is about. SyncKeyRequest: the key it asks for.
    Bytes about;
    DeviceReceipt receipt;
    /// DeviceRemoved
    std::optional<DeviceId> device;
    bool rotates = false;
    /// SyncKey
    std::optional<DeviceSyncKeyGrant> grant;
    /// ClipboardRequest: how many texts are wanted at most, 1 to 10. The request's number is the
    /// envelope's own.
    std::uint8_t max_items = 0;
    /// ClipboardResponse
    std::optional<DeviceClipboardAnswer> clipboard;

    static DeviceMessage Text(std::string title, std::string text);
    static DeviceMessage Receipt(Bytes message, DeviceReceipt receipt);
    static DeviceMessage Hello() { return {}; }
    static DeviceMessage DeviceRemoved(DeviceId device, bool rotates);
    static DeviceMessage SyncKeyRequest(Bytes key_id);
    static DeviceMessage SyncKey(DeviceSyncKeyGrant grant);
    static DeviceMessage ClipboardRequest(std::size_t max_items);
    static DeviceMessage ClipboardResponse(DeviceClipboardAnswer answer);

    /// Whether this is the content of a receipt, well formed or not. A receipt is never
    /// answered: two versions that do not understand each other would go on for ever.
    static bool IsReceipt(std::string_view content) { return !content.empty() && content[0] == static_cast<char>(Kind::Receipt); }

    Bytes Encode() const;
    /// Reads the content of an authenticated envelope. Every field is checked, and
    /// nothing may follow but the zeros that fill the last block.
    static DeviceMessage Decode(std::string_view data);

    friend bool operator==(const DeviceMessage& a, const DeviceMessage& b) {
        return a.kind == b.kind && a.title == b.title && a.text == b.text && a.about == b.about && a.receipt == b.receipt && a.device == b.device
               && a.rotates == b.rotates && a.grant == b.grant && a.max_items == b.max_items && a.clipboard == b.clipboard;
    }
};

/// A sealed envelope. These bytes are what is stored, sent and, when needed, sent
/// again; there is no way back from here to the text or the key.
struct SealedEnvelope {
    Bytes id;
    DeviceId recipient;
    std::uint64_t expires_at;
    Bytes bytes;
};

/// An envelope whose sender, recipient and time have been checked. Decryption is only
/// possible from here, so nothing unauthenticated ever reaches it.
class AuthenticEnvelope {
  public:
    const Bytes& id() const { return id_; }
    const DeviceRecord& sender() const { return sender_; }
    std::uint64_t created_at() const { return created_at_; }
    /// When it really expires: never later than seven days after it was made.
    std::uint64_t expiry() const { return expiry_; }
    /// Whether this version of the library can read it at all.
    bool IsReadable() const;

    /// Decrypts and reads the content. The caller must have checked `id` against the
    /// replay log.
    DeviceMessage Open(const DeviceIdentity& identity) const { return DeviceMessage::Decode(Decrypt(identity)); }
    /// The content as it was sealed, for a caller that has to know what it was meant to
    /// be even where it cannot be read.
    Bytes Decrypt(const DeviceIdentity& identity) const;

  private:
    friend struct Envelope;
    explicit AuthenticEnvelope(DeviceRecord sender) : sender_(std::move(sender)) {}
    Bytes id_;
    DeviceRecord sender_;
    std::uint64_t created_at_ = 0, expiry_ = 0;
    std::uint8_t version_ = 0;
    Bytes header_, ephemeral_key_, ciphertext_;
};

struct Envelope {
    static constexpr std::uint8_t kVersion = 1;
    static constexpr std::size_t kIdLength = 16;
    static constexpr std::size_t kHeaderLength = 100;
    static constexpr std::size_t kMinimumLength = kHeaderLength + 1 + Crypto::kTagLength + Crypto::kSignatureLength;
    static constexpr std::size_t kMaximumLength = 66'560;
    /// How long any message is worth delivering, in seconds. One length for all of them:
    /// with two, a clock that was wrong for a while could make the shorter ones look
    /// like replays.
    static constexpr std::uint64_t kLifetime = 7 * 86'400;
    static constexpr std::uint64_t kClockTolerance = 600;

    /// Seals a message for a paired device with a key used for nothing else. Sending the
    /// result again is fine; sealing the message again makes a different envelope.
    static SealedEnvelope Seal(const DeviceMessage& message, const DeviceIdentity& from, const DeviceRecord& to, WallTime now);
    /// The deterministic part, for the test vectors. An ephemeral key must never be used
    /// for two envelopes: the nonce is fixed.
    static SealedEnvelope Seal(std::string_view plaintext, const DeviceIdentity& from, const DeviceRecord& to, const Bytes& id, std::uint64_t created_at,
                               std::uint64_t expires_at, const Bytes& ephemeral);

    /// The checks that come before the replay log, in the order the document gives.
    /// `sender` looks a device up in this device's own list of paired devices, never in
    /// the service's.
    static AuthenticEnvelope Authenticate(std::string_view received, const DeviceId& recipient, const RecordLookup& sender, WallTime now);

    /// Binds the version, the ephemeral key, the recipient's key and both device IDs into
    /// the key.
    static Bytes Key(std::string_view shared, std::string_view header, std::string_view recipient_key);
};

} // namespace xsime::service
