#include "device_pairing.hpp"
#include "device_envelope.hpp"
#include <algorithm>

namespace xsime::service {
namespace {
constexpr std::string_view kMarker = "XSP";
constexpr std::string_view kSignaturePrefix("xsime-pair-sig-v1\0", 18);
constexpr std::size_t kDigestLength = 32;

[[noreturn]] void Refuse(Fault fault) { throw ProtocolError(fault); }
} // namespace

PairingCode PairingCode::Scanned(std::string_view text) {
    if (text.substr(0, kPrefix.size()) != kPrefix) Refuse(Fault::Malformed);
    const auto raw = Base64Decode(text.substr(kPrefix.size()));
    if (!raw || raw->size() != 1 + kSecretLength + DeviceId::kLength) Refuse(Fault::Malformed);
    ByteReader reader(*raw);
    if (reader.Integer<std::uint8_t>() != 1) Refuse(Fault::UnsupportedVersion);
    Bytes secret = reader.Raw(kSecretLength);
    return PairingCode(*DeviceId::FromBytes(reader.Raw(DeviceId::kLength)), std::move(secret));
}

std::string PairingCode::text() const { return std::string(kPrefix) + Base64Encode(Bytes(1, '\1') + secret_ + computer_.bytes()); }
Bytes PairingCode::Session() const { return TheCrypto().HkdfSha256(secret_, std::string_view("xsime-pair-session-v1\0", 22), 16); }
Bytes PairingCode::MacKey() const { return TheCrypto().HkdfSha256(secret_, std::string_view("xsime-pair-mac-v1\0", 18), Crypto::kKeyLength); }

PairingMessage::PairingMessage(Bytes received) : bytes_(std::move(received)) {
    if (bytes_.size() > kMaximumLength) Refuse(Fault::Malformed);
    ByteReader reader(bytes_);
    if (reader.Raw(3) != kMarker) Refuse(Fault::Malformed);
    if (reader.Integer<std::uint8_t>() != 1) Refuse(Fault::UnsupportedVersion);
    const auto kind = reader.Integer<std::uint8_t>(), reason = reader.Integer<std::uint8_t>();
    session_ = reader.Raw(16);
    from_ = DeviceId::FromBytes(reader.Raw(DeviceId::kLength));
    to_ = DeviceId::FromBytes(reader.Raw(DeviceId::kLength));
    sent_at_ = reader.Integer<std::uint64_t>();
    previous_ = reader.Raw(kDigestLength);
    record_ = reader.Raw(reader.Integer<std::uint16_t>());
    signed_ = bytes_.substr(0, bytes_.size() - reader.remaining());
    signature_ = reader.Raw(Crypto::kSignatureLength);
    mac_ = reader.Raw(kDigestLength);
    reader.Finish();
    if (kind < 1 || kind > 3) Refuse(Fault::Malformed);
    kind_ = static_cast<Kind>(kind);
    if ((kind_ == Kind::Decline) != (reason != 0)) Refuse(Fault::Malformed);
    if (kind_ == Kind::Request && previous_ != Bytes(kDigestLength, '\0')) Refuse(Fault::Malformed);
    // A reason from a newer version is still a no. To wait for another answer would be in vain.
    if (kind_ == Kind::Decline) reason_ = reason <= static_cast<std::uint8_t>(Reason::CodeSeen) ? static_cast<Reason>(reason) : Reason::Declined;
}

PairingMessage PairingMessage::Make(Kind kind, Reason reason, const PairingCode& code, const DeviceIdentity& from, const DeviceRecord& record, const DeviceId& to,
                                    const std::optional<Bytes>& answering, WallTime now) {
    ByteWriter writer{Bytes(kMarker)};
    writer.Integer(std::uint8_t{1});
    writer.Integer(static_cast<std::uint8_t>(kind));
    writer.Integer(static_cast<std::uint8_t>(reason));
    writer.Raw(code.Session());
    writer.Raw(from.id().bytes());
    writer.Raw(to.bytes());
    writer.Integer(Seconds(now));
    writer.Raw(answering ? TheCrypto().Sha256(*answering) : Bytes(kDigestLength, '\0'));
    writer.String(record.signed_bytes());
    writer.Raw(from.Sign(Bytes(kSignaturePrefix) + writer.data()));
    writer.Raw(TheCrypto().HmacSha256(code.MacKey(), writer.data()));
    return PairingMessage(writer.data());
}

DeviceRecord PairingMessage::Verified(const PairingCode& code) const {
    if (!Crypto::Equal(mac_, TheCrypto().HmacSha256(code.MacKey(), signed_ + signature_))) Refuse(Fault::BadMac);
    std::optional<DeviceRecord> record;
    try {
        record.emplace(record_);
    } catch (const ProtocolError&) {
        Refuse(Fault::BadRecord);
    }
    if (record->id() != *from_) Refuse(Fault::BadRecord);
    if (!TheCrypto().Verify(record->signing_key(), Bytes(kSignaturePrefix) + signed_, signature_)) Refuse(Fault::BadSignature);
    CheckAgreementKey(record->agreement_key());
    return *std::move(record);
}

PairingHost::PairingHost(DeviceIdentity identity, DeviceRecord record, std::optional<PairingCode> code, Instant started)
    : identity_(std::move(identity)), record_(std::move(record)), code_(code ? *std::move(code) : PairingCode(identity_.id())),
      deadline_(started + Span(PairingCode::kLifetime)) {}

PairingHost::Event PairingHost::Receive(const Bytes& data, const RecordLookup& stored, const std::set<DeviceId>& removed, WallTime now, Instant at) {
    const auto ignored = [](Fault fault) {
        Event event{Event::Kind::Ignored};
        event.fault = fault;
        return event;
    };
    const auto answer = [](const Answered& given, PairingMessage::Reason refused = PairingMessage::Reason::None) {
        Event event{Event::Kind::Answer};
        event.device = given.device;
        event.answer = given.answer;
        event.refused = refused;
        return event;
    };
    if (IsExpired(at)) return ignored(Fault::Expired);
    std::optional<PairingMessage> message;
    std::optional<DeviceRecord> sender;
    try {
        message.emplace(data);
        if (message->kind() != PairingMessage::Kind::Request) Refuse(Fault::Malformed);
        if (message->session() != code_.Session()) Refuse(Fault::WrongSession);
        if (message->to() != identity_.id() || message->from() == identity_.id()) Refuse(Fault::WrongDevice);
        sender = message->Verified(code_);
        const auto known = stored(sender->id());
        if (known && !sender->CanReplace(*known)) Refuse(Fault::BadRecord);
    } catch (const ProtocolError& error) {
        return ignored(error.fault());
    }

    switch (state_) {
    case State::Open: break;
    case State::Asked:
        if (request_ == message->bytes() || asker_->id() == sender->id()) return ignored(Fault::Replayed);
        return RefuseAll({{asker_->id(), request_}, {sender->id(), message->bytes()}}, std::nullopt, now);
    case State::Allowed:
    case State::Refused: {
        const Answered first = answered_.front();
        if (first.request == message->bytes()) return answer(first);
        if (first.device == sender->id()) return ignored(Fault::Replayed);
        return RefuseAll({{first.device, first.request}, {sender->id(), message->bytes()}}, Allowed(), now);
    }
    case State::Seen:
        for (const auto& one : answered_)
            if (one.request == message->bytes()) return answer(one);
        return ignored(Fault::Replayed);
    }

    state_ = State::Asked;
    asker_ = sender;
    request_ = message->bytes();
    const std::uint64_t clock = Seconds(now), sent = message->sent_at();
    std::optional<PairingMessage::Reason> refused;
    if ((sent > clock ? sent - clock : clock - sent) > Envelope::kClockTolerance)
        refused = PairingMessage::Reason::ClocksDiffer;
    else if (removed.count(sender->id()) != 0)
        refused = PairingMessage::Reason::Removed;
    if (refused) {
        (void)Decline(*refused, now);
        return answer(answered_.front(), *refused);
    }
    Event event{Event::Kind::Ask};
    event.name = sender->ShownName();
    event.platform = sender->platform();
    return event;
}

std::pair<DeviceRecord, Bytes> PairingHost::Allow(WallTime now) {
    if (state_ != State::Asked || IsExpired()) Refuse(Fault::Expired);
    const Bytes answer =
        PairingMessage::Make(PairingMessage::Kind::Accept, PairingMessage::Reason::None, code_, identity_, record_, asker_->id(), request_, now).bytes();
    state_ = State::Allowed;
    answered_ = {{asker_->id(), request_, answer}};
    return {*asker_, answer};
}

std::pair<DeviceId, Bytes> PairingHost::Decline(PairingMessage::Reason reason, WallTime now) {
    if (state_ != State::Asked && state_ != State::Allowed) Refuse(Fault::Expired);
    const Answered refusal = state_ == State::Asked ? Refusal(reason, asker_->id(), request_, now) : Refusal(reason, answered_.front().device, answered_.front().request, now);
    state_ = State::Refused;
    answered_ = {refusal};
    return {refusal.device, refusal.answer};
}

std::optional<DeviceId> PairingHost::Allowed() const {
    if (state_ != State::Allowed) return std::nullopt;
    return answered_.front().device;
}

PairingHost::Answered PairingHost::Refusal(PairingMessage::Reason reason, const DeviceId& device, const Bytes& request, WallTime now) const {
    return {device, request, PairingMessage::Make(PairingMessage::Kind::Decline, reason, code_, identity_, record_, device, request, now).bytes()};
}

PairingHost::Event PairingHost::RefuseAll(const std::vector<std::pair<DeviceId, Bytes>>& asked, std::optional<DeviceId> allowed, WallTime now) {
    std::vector<Answered> refusals;
    for (const auto& [device, request] : asked) refusals.push_back(Refusal(PairingMessage::Reason::CodeSeen, device, request, now));
    state_ = State::Seen;
    answered_ = refusals;
    Event event{Event::Kind::Conflict};
    event.device = std::move(allowed);
    event.refusals = std::move(refusals);
    return event;
}

namespace {
PairingCode CodeFor(std::string_view scanned, const DeviceId& me) {
    PairingCode code = PairingCode::Scanned(scanned);
    if (code.computer() == me) Refuse(Fault::WrongDevice);
    return code;
}
} // namespace

PairingGuest::PairingGuest(std::string_view scanned, const DeviceIdentity& identity, const DeviceRecord& record, WallTime now, Instant started)
    : code_(CodeFor(scanned, identity.id())), me_(identity.id()),
      request_(PairingMessage::Make(PairingMessage::Kind::Request, PairingMessage::Reason::None, code_, identity, record, code_.computer(), std::nullopt, now).bytes()),
      deadline_(started + Span(PairingCode::kLifetime)) {}

PairingGuest::PairingGuest(PairingCode code, Bytes request, DeviceId me, Instant started)
    : code_(std::move(code)), me_(std::move(me)), request_(std::move(request)), deadline_(started + Span(PairingCode::kLifetime)) {}

PairingGuest PairingGuest::Accepted(Instant at) const {
    PairingGuest next = *this;
    next.deadline_ = at + Span(PairingCode::kLifetime);
    return next;
}

PairingGuest::Event PairingGuest::Receive(const Bytes& data, const RecordLookup& stored, Instant at) const {
    Event event{Event::Kind::Ignored};
    if (IsExpired(at)) {
        event.fault = Fault::Expired;
        return event;
    }
    try {
        const PairingMessage message(data);
        if (message.kind() == PairingMessage::Kind::Request) Refuse(Fault::Malformed);
        if (message.session() != code_.Session()) Refuse(Fault::WrongSession);
        if (message.from() != code_.computer() || message.to() != me_) Refuse(Fault::WrongDevice);
        if (message.previous() != TheCrypto().Sha256(request_)) Refuse(Fault::WrongSession);
        DeviceRecord record = message.Verified(code_);
        const auto known = stored(record.id());
        if (known && !record.CanReplace(*known)) Refuse(Fault::BadRecord);
        event.reason = message.reason();
        event.kind = message.reason() == PairingMessage::Reason::None ? Event::Kind::Accepted : Event::Kind::Declined;
        event.record = std::move(record);
    } catch (const ProtocolError& error) {
        event.fault = error.fault();
    }
    return event;
}

} // namespace xsime::service
