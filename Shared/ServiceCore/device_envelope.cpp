#include "device_envelope.hpp"
#include <algorithm>

namespace xsime::service {
namespace {
constexpr std::string_view kMarker = "XSE";
constexpr std::string_view kKeyInfo("xsime-envelope-v1\0", 18);
constexpr std::string_view kSignaturePrefix("xsime-envelope-sig-v1\0", 22);

[[noreturn]] void Refuse(Fault fault) { throw ProtocolError(fault); }
void Require(bool is_good) {
    if (!is_good) Refuse(Fault::BadContent);
}

Bytes FixedNonce() { return Bytes(Crypto::kNonceLength, '\0'); }
} // namespace

DeviceReceipt DeviceReceipt::Read(std::uint8_t status, std::uint8_t reason) {
    if (status == 1) {
        Require(reason == 0);
        return Accepted();
    }
    if (status == 2) {
        Require(reason != 0);
        return Rejected(reason <= static_cast<std::uint8_t>(Reason::Uncertain) ? static_cast<Reason>(reason) : Reason::Other);
    }
    return {};
}

DeviceMessage DeviceMessage::Text(std::string title, std::string text) {
    DeviceMessage message;
    message.kind = Kind::Text;
    message.title = std::move(title);
    message.text = std::move(text);
    return message;
}

DeviceMessage DeviceMessage::Receipt(Bytes about, DeviceReceipt receipt) {
    DeviceMessage message;
    message.kind = Kind::Receipt;
    message.about = std::move(about);
    message.receipt = receipt;
    return message;
}

DeviceMessage DeviceMessage::DeviceRemoved(DeviceId device, bool rotates) {
    DeviceMessage message;
    message.kind = Kind::DeviceRemoved;
    message.device = std::move(device);
    message.rotates = rotates;
    return message;
}

DeviceMessage DeviceMessage::SyncKeyRequest(Bytes key_id) {
    DeviceMessage message;
    message.kind = Kind::SyncKeyRequest;
    message.about = std::move(key_id);
    return message;
}

DeviceMessage DeviceMessage::SyncKey(DeviceSyncKeyGrant grant) {
    DeviceMessage message;
    message.kind = Kind::SyncKey;
    message.grant = std::move(grant);
    return message;
}

DeviceMessage DeviceMessage::ClipboardRequest(std::size_t max_items) {
    DeviceMessage message;
    message.kind = Kind::ClipboardRequest;
    message.max_items = static_cast<std::uint8_t>(std::min<std::size_t>(max_items, 255));
    return message;
}

DeviceMessage DeviceMessage::ClipboardResponse(DeviceClipboardAnswer answer) {
    DeviceMessage message;
    message.kind = Kind::ClipboardResponse;
    message.clipboard = std::move(answer);
    return message;
}

Bytes DeviceMessage::Encode() const {
    ByteWriter writer;
    writer.Integer(static_cast<std::uint8_t>(kind));
    switch (kind) {
    case Kind::Text:
        Require(title.size() <= kMaximumTitleBytes && !text.empty() && text.size() <= kMaximumTextBytes);
        // The other side reads both strictly, and would refuse what is no text.
        (void)ByteReader::Text(title);
        (void)ByteReader::Text(text);
        writer.Integer(std::uint8_t{0});
        writer.String(title);
        writer.Integer(static_cast<std::uint32_t>(text.size()));
        writer.Raw(text);
        break;
    case Kind::Receipt:
        Require(about.size() == Envelope::kIdLength && receipt.status != DeviceReceipt::Status::Ignored);
        writer.Raw(about);
        writer.Integer(static_cast<std::uint8_t>(receipt.status));
        writer.Integer(static_cast<std::uint8_t>(receipt.reason));
        break;
    case Kind::Hello: break;
    case Kind::DeviceRemoved:
        Require(device.has_value());
        writer.Raw(device->bytes());
        writer.Integer(static_cast<std::uint8_t>(rotates ? 1 : 0));
        break;
    case Kind::SyncKeyRequest:
        Require(about.size() == SettingsSyncKey::kIdLength);
        writer.Raw(about);
        break;
    case Kind::SyncKey:
        Require(grant && grant->versions.size() <= kMaximumGrantVersions && grant->removed.size() <= kMaximumRemovedDevices);
        writer.Integer(grant->key.generation());
        writer.Raw(grant->key.secret());
        writer.Integer(static_cast<std::uint8_t>(grant->versions.size()));
        for (const auto& version : grant->versions) {
            Require(settings_object::IsValidClass(version.class_name) && settings_object::IsValidObject(version.object));
            writer.String(version.class_name);
            writer.String(version.object);
            writer.Integer(version.version);
        }
        writer.Integer(static_cast<std::uint8_t>(grant->removed.size()));
        for (const auto& gone : grant->removed) writer.Raw(gone.bytes());
        break;
    case Kind::ClipboardRequest:
        Require(max_items >= 1 && max_items <= device_clipboard::kMaximumItems);
        writer.Integer(max_items);
        break;
    case Kind::ClipboardResponse:
        Require(clipboard && clipboard->request.size() == Envelope::kIdLength && clipboard->items.size() <= device_clipboard::kMaximumItems);
        // A refusal carries no text. `Other` is only ever read.
        Require(!clipboard->refusal || (clipboard->items.empty() && *clipboard->refusal != DeviceClipboardRefusal::Other));
        writer.Raw(clipboard->request);
        writer.Integer(static_cast<std::uint8_t>(clipboard->refusal ? static_cast<std::uint8_t>(*clipboard->refusal) : 0));
        writer.Integer(static_cast<std::uint8_t>(clipboard->items.size()));
        for (const auto& item : clipboard->items) {
            Require(!item.text.empty() && item.text.size() <= device_clipboard::kMaximumTextBytes);
            (void)ByteReader::Text(item.text);
            writer.Integer(item.copied_at);
            writer.Integer(static_cast<std::uint32_t>(item.text.size()));
            writer.Raw(item.text);
        }
        Require(writer.data().size() <= device_clipboard::kMaximumContentBytes);
        break;
    }
    writer.Fill(kBlock);
    return writer.data();
}

DeviceMessage DeviceMessage::Decode(std::string_view data) {
    try {
        Require(data.size() % kBlock == 0);
        ByteReader reader{Bytes(data)};
        DeviceMessage message;
        switch (reader.Integer<std::uint8_t>()) {
        case 1: {
            if (reader.Integer<std::uint8_t>() != 0) Refuse(Fault::UnsupportedContent);
            std::string title = reader.String();
            const auto count = reader.Integer<std::uint32_t>();
            Require(title.size() <= kMaximumTitleBytes && count >= 1 && count <= kMaximumTextBytes);
            message = Text(std::move(title), ByteReader::Text(reader.Raw(count)));
            break;
        }
        case 2: {
            Bytes about = reader.Raw(Envelope::kIdLength);
            const auto status = reader.Integer<std::uint8_t>(), reason = reader.Integer<std::uint8_t>();
            message = Receipt(std::move(about), DeviceReceipt::Read(status, reason));
            break;
        }
        case 3: message = Hello(); break;
        case 4: {
            const auto device = DeviceId::FromBytes(reader.Raw(DeviceId::kLength));
            const auto flag = reader.Integer<std::uint8_t>();
            Require(flag <= 1);
            message = DeviceRemoved(*device, flag == 1);
            break;
        }
        case 5: message = SyncKeyRequest(reader.Raw(SettingsSyncKey::kIdLength)); break;
        case 6: {
            const auto generation = reader.Integer<std::uint32_t>();
            DeviceSyncKeyGrant grant{SettingsSyncKey(generation, reader.Raw(SettingsSyncKey::kLength)), {}, {}};
            const auto versions = reader.Integer<std::uint8_t>();
            Require(versions <= kMaximumGrantVersions);
            for (int index = 0; index < versions; ++index) {
                DeviceSyncKeyGrant::Version version;
                version.class_name = reader.String();
                version.object = reader.String();
                version.version = reader.Integer<std::uint64_t>();
                Require(settings_object::IsValidClass(version.class_name) && settings_object::IsValidObject(version.object)
                        && version.version <= settings_object::kMaximumVersion);
                grant.versions.push_back(std::move(version));
            }
            const auto removed = reader.Integer<std::uint8_t>();
            Require(removed <= kMaximumRemovedDevices);
            for (int index = 0; index < removed; ++index) grant.removed.push_back(*DeviceId::FromBytes(reader.Raw(DeviceId::kLength)));
            message = SyncKey(std::move(grant));
            break;
        }
        case 7: {
            const auto count = reader.Integer<std::uint8_t>();
            Require(count >= 1 && count <= device_clipboard::kMaximumItems);
            message = ClipboardRequest(count);
            break;
        }
        case 8: {
            // More than an envelope holds is not what any device seals.
            Require(data.size() <= device_clipboard::kMaximumContentBytes);
            DeviceClipboardAnswer answer{reader.Raw(Envelope::kIdLength), {}, {}};
            const auto status = reader.Integer<std::uint8_t>(), count = reader.Integer<std::uint8_t>();
            Require(count <= device_clipboard::kMaximumItems && (status == 0 || count == 0));
            // A reason a later version gives is still a refusal.
            if (status != 0) answer.refusal = status <= static_cast<std::uint8_t>(DeviceClipboardRefusal::Unavailable) ? static_cast<DeviceClipboardRefusal>(status) : DeviceClipboardRefusal::Other;
            for (int index = 0; index < count; ++index) {
                DeviceClipboardItem item;
                item.copied_at = reader.Integer<std::uint64_t>();
                const auto length = reader.Integer<std::uint32_t>();
                Require(length >= 1 && length <= device_clipboard::kMaximumTextBytes);
                item.text = ByteReader::Text(reader.Raw(length));
                answer.items.push_back(std::move(item));
            }
            message = ClipboardResponse(std::move(answer));
            break;
        }
        default: Refuse(Fault::UnsupportedContent);
        }
        reader.FinishFilled(kBlock);
        return message;
    } catch (const ProtocolError& error) {
        if (error.fault() == Fault::Malformed) Refuse(Fault::BadContent);
        throw;
    }
}

bool AuthenticEnvelope::IsReadable() const { return version_ == Envelope::kVersion; }

Bytes AuthenticEnvelope::Decrypt(const DeviceIdentity& identity) const {
    if (!IsReadable()) Refuse(Fault::UnsupportedVersion);
    const Bytes shared = AgreedSecret(identity.agreement_seed(), ephemeral_key_);
    auto plaintext = TheCrypto().Open(Envelope::Key(shared, header_, identity.agreement_key()), FixedNonce(), header_, ciphertext_);
    if (!plaintext) Refuse(Fault::Undecryptable);
    return *std::move(plaintext);
}

SealedEnvelope Envelope::Seal(const DeviceMessage& message, const DeviceIdentity& from, const DeviceRecord& to, WallTime now) {
    const std::uint64_t created = Seconds(now);
    return Seal(message.Encode(), from, to, TheCrypto().Random(kIdLength), created, created + kLifetime, TheCrypto().Random(Crypto::kKeyLength));
}

SealedEnvelope Envelope::Seal(std::string_view plaintext, const DeviceIdentity& from, const DeviceRecord& to, const Bytes& id, std::uint64_t created_at,
                              std::uint64_t expires_at, const Bytes& ephemeral) {
    ByteWriter writer{Bytes(kMarker)};
    writer.Integer(kVersion);
    writer.Raw(id);
    writer.Raw(from.id().bytes());
    writer.Raw(to.id().bytes());
    writer.Integer(created_at);
    writer.Integer(expires_at);
    writer.Raw(TheCrypto().AgreementPublicKey(ephemeral));
    const Bytes& header = writer.data();
    if (header.size() != kHeaderLength) Refuse(Fault::Malformed);
    const Bytes shared = AgreedSecret(ephemeral, to.agreement_key());
    Bytes bytes = header + TheCrypto().Seal(Key(shared, header, to.agreement_key()), FixedNonce(), header, plaintext);
    bytes += from.Sign(Bytes(kSignaturePrefix) + bytes);
    Require(bytes.size() <= kMaximumLength);
    return {id, to.id(), expires_at, std::move(bytes)};
}

AuthenticEnvelope Envelope::Authenticate(std::string_view received, const DeviceId& recipient, const RecordLookup& sender, WallTime now) {
    if (received.size() < kMinimumLength || received.size() > kMaximumLength || received.substr(0, 3) != kMarker) Refuse(Fault::Malformed);
    const std::string_view header = received.substr(0, kHeaderLength);
    ByteReader reader(Bytes(header.substr(3)));
    const auto version = reader.Integer<std::uint8_t>();
    Bytes id = reader.Raw(kIdLength);
    const auto from = DeviceId::FromBytes(reader.Raw(DeviceId::kLength)), to = DeviceId::FromBytes(reader.Raw(DeviceId::kLength));
    const auto created_at = reader.Integer<std::uint64_t>(), expires_at = reader.Integer<std::uint64_t>();
    if (*to != recipient) Refuse(Fault::NotForMe);
    auto record = sender(*from);
    if (!record) Refuse(Fault::UnknownSender);
    const std::string_view body = received.substr(0, received.size() - Crypto::kSignatureLength);
    if (!TheCrypto().Verify(record->signing_key(), Bytes(kSignaturePrefix) + Bytes(body), received.substr(body.size()))) Refuse(Fault::BadSignature);

    if (expires_at <= created_at) Refuse(Fault::Malformed);
    const std::uint64_t clock = Seconds(now);
    if (created_at > clock + kClockTolerance) Refuse(Fault::FromFuture);
    const std::uint64_t expiry = std::min(expires_at, created_at + kLifetime);
    if (clock > expiry + kClockTolerance) Refuse(Fault::Expired);
    AuthenticEnvelope envelope(*std::move(record));
    envelope.id_ = std::move(id);
    envelope.created_at_ = created_at;
    envelope.expiry_ = expiry;
    envelope.version_ = version;
    envelope.header_ = Bytes(header);
    envelope.ephemeral_key_ = reader.Raw(Crypto::kKeyLength);
    envelope.ciphertext_ = Bytes(body.substr(kHeaderLength));
    return envelope;
}

Bytes Envelope::Key(std::string_view shared, std::string_view header, std::string_view recipient_key) {
    Bytes info(kKeyInfo);
    info.push_back(header[3]);
    info.append(header.substr(68, 32));
    info.append(recipient_key);
    info.append(header.substr(20, 32));
    return TheCrypto().HkdfSha256(shared, info, Crypto::kKeyLength);
}

} // namespace xsime::service
