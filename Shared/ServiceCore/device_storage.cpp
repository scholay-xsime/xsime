#include "device_storage.hpp"
#include "device_cloud.hpp"
#include "json_reading.hpp"
#include "private_file.hpp"
#include "service_error.hpp"
#include <algorithm>
#include <limits>

namespace xsime::service {
using json::Json;

namespace {

constexpr char kSeenFile[] = "seen-v1", kOutboxFile[] = "outbox-v1.json", kBaseFile[] = "settings-v1", kLockFile[] = "lock";
constexpr char kLogMarker[] = "XSR";

[[noreturn]] void Unavailable() { throw StorageError(StorageError::Kind::Unavailable); }

/// Runs work with files and the store for secrets, whose failures all mean the same here.
template <typename Work> auto Reaching(Work&& work) {
    try {
        return work();
    } catch (const StorageError&) {
        throw;
    } catch (const std::exception&) {
        Unavailable();
    }
}

template <typename T, typename Test> void EraseIf(std::vector<T>& values, Test&& test) {
    values.erase(std::remove_if(values.begin(), values.end(), std::forward<Test>(test)), values.end());
}
template <typename T> void KeepLast(std::vector<T>& values, std::size_t count) {
    if (values.size() > count) values.erase(values.begin(), values.end() - static_cast<std::ptrdiff_t>(count));
}

// Reading what was stored here. Whatever is missing or makes no sense ends the reading.

struct Unreadable {};

template <typename T> T Need(std::optional<T> value) {
    if (!value) throw Unreadable{};
    return *std::move(value);
}
std::string TextIn(const Json& json, const char* name) { return Need(json::Text(json, name)); }
Bytes BytesIn(const Json& json, const char* name) { return Need(Base64Decode(TextIn(json, name))); }
bool FlagIn(const Json& json, const char* name) { return Need(json::Flag(json, name)); }
double NumberIn(const Json& json, const char* name) { return Need(json::Number(json, name)); }
template <typename T> T CountIn(const Json& json, const char* name) {
    const auto count = Need(json::Whole(json, name));
    if (count < 0 || static_cast<std::uint64_t>(count) > std::numeric_limits<T>::max()) throw Unreadable{};
    return static_cast<T>(count);
}
DeviceId Device(const Json& value) { return Need(DeviceId::FromText(Need(json::Text(value)))); }
DeviceId DeviceIn(const Json& json, const char* name) { return Device(json::At(json, name)); }
const Json& ListIn(const Json& json, const char* name) {
    const Json& list = json::At(json, name);
    if (!list.is_array()) throw Unreadable{};
    return list;
}
bool Has(const Json& json, const char* name) { return !json::At(json, name).is_null(); }

Json KeyJson(const SettingsSyncKey& key) { return {{"generation", key.generation()}, {"secret", Base64Encode(key.secret())}}; }
SettingsSyncKey Key(const Json& json) { return {CountIn<std::uint32_t>(json, "generation"), BytesIn(json, "secret")}; }

Json SyncJson(const DeviceVault::Sync& sync) {
    Json out{{"enabled", sync.enabled}, {"offered", Json::array()}, {"exposed", Json::object()}, {"past", sync.past}};
    if (sync.key) out["key"] = KeyJson(*sync.key);
    if (sync.pending) out["pending"] = KeyJson(*sync.pending);
    for (const auto& key : sync.offered) out["offered"].push_back(KeyJson(key));
    if (sync.wanted) out["wanted"] = Base64Encode(*sync.wanted);
    if (sync.mark) {
        out["mark"] = Json{{"generation", sync.mark->generation}, {"version", sync.mark->version}};
        if (sync.mark->digest) out["mark"]["digest"] = Base64Encode(*sync.mark->digest);
    }
    for (const auto& [device, date] : sync.exposed) out["exposed"][device.text()] = date;
    return out;
}

DeviceVault::Sync SyncIn(const Json& json) {
    DeviceVault::Sync sync;
    sync.enabled = FlagIn(json, "enabled");
    if (Has(json, "key")) sync.key = Key(json::At(json, "key"));
    if (Has(json, "pending")) sync.pending = Key(json::At(json, "pending"));
    for (const auto& key : ListIn(json, "offered")) sync.offered.push_back(Key(key));
    if (Has(json, "wanted")) sync.wanted = BytesIn(json, "wanted");
    if (const Json& mark = json::At(json, "mark"); !mark.is_null()) {
        sync.mark = SettingsSyncMark{CountIn<std::uint32_t>(mark, "generation"), CountIn<std::uint64_t>(mark, "version"), {}};
        if (Has(mark, "digest")) sync.mark->digest = BytesIn(mark, "digest");
    }
    const Json& exposed = json::At(json, "exposed");
    if (!exposed.is_object()) throw Unreadable{};
    for (const auto& [device, date] : exposed.items()) {
        if (!date.is_number()) throw Unreadable{};
        sync.exposed.emplace(Need(DeviceId::FromText(device)), date.get<double>());
    }
    sync.past = CountIn<std::uint32_t>(json, "past");
    return sync;
}

} // namespace

// The vault

std::uint32_t DeviceVault::Sync::Generation() const {
    std::uint32_t highest = std::max(past, mark ? mark->generation : 0);
    if (key) highest = std::max(highest, key->generation());
    if (pending) highest = std::max(highest, pending->generation());
    for (const auto& one : offered) highest = std::max(highest, one.generation());
    return highest;
}

bool DeviceVault::Sync::NeedsNewKey(WallTime now) const {
    return std::any_of(exposed.begin(), exposed.end(), [&](const auto& one) { return one.second <= now; });
}

void DeviceVault::Sync::Offer(const SettingsSyncKey& next) {
    offered.push_back(next);
    KeepLast(offered, kMaximumOffers);
}

const DeviceVault::Peer* DeviceVault::FindPeer(const DeviceId& device) const {
    const auto found = std::find_if(peers_.begin(), peers_.end(), [&](const auto& peer) { return peer.id == device; });
    return found == peers_.end() ? nullptr : &*found;
}

bool DeviceVault::IsRemoved(const DeviceId& device) const { return std::find(removed_.begin(), removed_.end(), device) != removed_.end(); }

std::optional<DeviceRecord> DeviceVault::RecordOf(const DeviceId& device) const {
    const Peer* peer = FindPeer(device);
    if (!peer) return std::nullopt;
    try {
        DeviceRecord record(peer->record);
        if (record.id() == device) return record;
    } catch (const ProtocolError&) {
    }
    return std::nullopt;
}

void DeviceVault::Add(const DeviceRecord& record, bool confirmed, WallTime now) {
    EraseIf(peers_, [&](const auto& peer) { return peer.id == record.id(); });
    if (peers_.size() >= kMaximumPeers) throw CloudError::Other("too_many_devices");
    peers_.push_back({record.id(), record.signed_bytes(), now, confirmed, confirmed});
}

void DeviceVault::HearFrom(const DeviceId& device) {
    for (auto& peer : peers_)
        if (peer.id == device) peer.confirmed = true, peer.needs_hello = false;
}

void DeviceVault::Renew(const DeviceRecord& record) {
    const auto stored = RecordOf(record.id());
    if (!stored || !record.CanReplace(*stored) || record.sequence() <= stored->sequence()) return;
    for (auto& peer : peers_)
        if (peer.id == record.id()) peer.record = record.signed_bytes();
}

void DeviceVault::Remove(const DeviceId& device, std::optional<WallTime> replacing_key_from) {
    const DeviceId gone = device; // it may be one of those that are about to go
    Forget(gone);
    EraseIf(removed_, [&](const auto& one) { return one == gone; });
    removed_.push_back(gone);
    KeepLast(removed_, kMaximumRemoved);
    if (replacing_key_from) Expose(gone, *replacing_key_from);
}

void DeviceVault::Revoke(const DeviceId& device, WallTime now) {
    const DeviceId gone = device;
    // Nothing is sent to one that is not confirmed, no key either.
    const Peer* peer = FindPeer(gone);
    const bool may_know_key = peer && peer->confirmed;
    Forget(gone);
    if (may_know_key) Expose(gone, now);
}

void DeviceVault::Forget(const DeviceId& device) {
    EraseIf(peers_, [&](const auto& peer) { return peer.id == device; });
    EraseIf(notices_, [&](const auto& notice) { return notice.recipient == device; });
}

void DeviceVault::Expose(const DeviceId& device, WallTime from) {
    if (!sync || (!sync->key && sync->offered.empty())) return;
    auto& exposed = sync->exposed;
    const auto [place, is_new] = exposed.emplace(device, from);
    if (!is_new) place->second = std::min(place->second, from);
    // One is enough to have the key replaced.
    if (exposed.size() > kMaximumRemoved)
        exposed.erase(std::max_element(exposed.begin(), exposed.end(), [](const auto& a, const auto& b) { return a.second < b.second; }));
}

void DeviceVault::Announce(const DeviceId& removed, bool rotates, const std::optional<DeviceId>& except) {
    EraseIf(notices_, [&](const auto& notice) { return notice.removed == removed; });
    for (const auto& peer : peers_)
        if (peer.id != except) notices_.push_back({removed, peer.id, rotates});
    KeepLast(notices_, kMaximumNotices);
}

void DeviceVault::Settle(const DeviceId& removed, const DeviceId& recipient) {
    EraseIf(notices_, [&](const auto& notice) { return notice.removed == removed && notice.recipient == recipient; });
}

Bytes DeviceVault::Encode() const {
    Json out{{"version", kVersion},          {"signingSeed", Base64Encode(signing_seed_)}, {"agreementSeed", Base64Encode(agreement_seed_)},
             {"sequence", sequence},         {"name", name},                               {"peers", Json::array()},
             {"removed", Json::array()},     {"notices", Json::array()},                   {"removalsToReport", Json::array()}};
    if (host) out["host"] = Base64Encode(*host);
    if (account) out["account"] = *account;
    if (chosen_name) out["chosenName"] = *chosen_name;
    for (const auto& peer : peers_)
        out["peers"].push_back({{"id", peer.id.text()}, {"record", Base64Encode(peer.record)}, {"pairedAt", peer.paired_at}, {"confirmed", peer.confirmed}, {"needsHello", peer.needs_hello}});
    for (const auto& device : removed_) out["removed"].push_back(device.text());
    for (const auto& notice : notices_) out["notices"].push_back({{"removed", notice.removed.text()}, {"recipient", notice.recipient.text()}, {"rotates", notice.rotates}});
    for (const auto& device : removals_to_report) out["removalsToReport"].push_back(device.text());
    if (sync) out["sync"] = SyncJson(*sync);
    return json::Write(out);
}

DeviceVault DeviceVault::Decode(std::string_view data) {
    const Json stored = json::Object(data);
    const auto version = json::Whole(stored, "version");
    if (!version) Unavailable();
    if (*version > kVersion) throw StorageError(StorageError::Kind::Newer);
    try {
        DeviceVault vault(DeviceIdentity(BytesIn(stored, "signingSeed"), BytesIn(stored, "agreementSeed")), std::nullopt, TextIn(stored, "name"));
        if (Has(stored, "host")) vault.host = BytesIn(stored, "host");
        if (Has(stored, "account")) vault.account = TextIn(stored, "account");
        if (Has(stored, "chosenName")) vault.chosen_name = TextIn(stored, "chosenName");
        vault.sequence = CountIn<std::uint64_t>(stored, "sequence");
        for (const auto& peer : ListIn(stored, "peers"))
            vault.peers_.push_back({DeviceIn(peer, "id"), BytesIn(peer, "record"), NumberIn(peer, "pairedAt"), FlagIn(peer, "confirmed"), FlagIn(peer, "needsHello")});
        for (const auto& device : ListIn(stored, "removed")) vault.removed_.push_back(Device(device));
        for (const auto& notice : ListIn(stored, "notices")) vault.notices_.push_back({DeviceIn(notice, "removed"), DeviceIn(notice, "recipient"), FlagIn(notice, "rotates")});
        for (const auto& device : ListIn(stored, "removalsToReport")) vault.removals_to_report.push_back(Device(device));
        if (Has(stored, "sync")) vault.sync = SyncIn(json::At(stored, "sync"));
        return vault;
    } catch (const Unreadable&) {
    } catch (const ProtocolError&) {
    }
    Unavailable();
}

// Seen messages

DeviceReplayLog DeviceReplayLog::Decode(std::string_view data) {
    ByteReader reader{Bytes(data)};
    if (reader.Raw(3) != kLogMarker) throw ProtocolError(Fault::Malformed);
    if (reader.Integer<std::uint8_t>() != 1) throw ProtocolError(Fault::UnsupportedVersion);
    DeviceReplayLog log(reader.Integer<std::uint64_t>());
    log.floor_ = reader.Integer<std::uint64_t>();
    for (auto count = reader.Integer<std::uint32_t>(); count > 0; --count) {
        Bytes id = reader.Raw(Envelope::kIdLength);
        Entry entry;
        entry.expiry = reader.Integer<std::uint64_t>();
        const auto status = reader.Integer<std::uint8_t>(), reason = reader.Integer<std::uint8_t>();
        if (status != 0) entry.receipt = DeviceReceipt::Read(status, reason);
        entry.answered_at = reader.Integer<std::uint64_t>();
        log.entries_[std::move(id)] = entry;
    }
    for (auto count = reader.Integer<std::uint16_t>(); count > 0; --count) {
        const auto device = DeviceId::FromBytes(reader.Raw(DeviceId::kLength));
        if (!device) throw ProtocolError(Fault::Malformed);
        log.refusals_[*device] = reader.Integer<std::uint64_t>();
    }
    reader.Finish();
    return log;
}

Bytes DeviceReplayLog::Encode() const {
    ByteWriter writer{Bytes(kLogMarker)};
    writer.Integer(std::uint8_t{1});
    writer.Integer(created_);
    writer.Integer(floor_);
    writer.Integer(static_cast<std::uint32_t>(entries_.size()));
    for (const auto& [id, entry] : entries_) {
        writer.Raw(id);
        writer.Integer(entry.expiry);
        writer.Integer(static_cast<std::uint8_t>(entry.receipt ? entry.receipt->status : DeviceReceipt::Status::Ignored));
        writer.Integer(static_cast<std::uint8_t>(entry.receipt ? entry.receipt->reason : DeviceReceipt::Reason::None));
        writer.Integer(entry.answered_at);
    }
    writer.Integer(static_cast<std::uint16_t>(refusals_.size()));
    for (const auto& [device, time] : refusals_) {
        writer.Raw(device.bytes());
        writer.Integer(time);
    }
    return writer.data();
}

const DeviceReplayLog::Entry* DeviceReplayLog::Find(const Bytes& id) const {
    const auto found = entries_.find(id);
    return found == entries_.end() ? nullptr : &found->second;
}

bool DeviceReplayLog::IsAnswered(const Bytes& id, std::uint64_t now) const {
    const Entry* entry = Find(id);
    return entry && IsRecent(entry->answered_at, now);
}

void DeviceReplayLog::Record(const Bytes& id, std::uint64_t expiry, const std::optional<DeviceReceipt>& receipt, bool answered, std::uint64_t now) {
    auto& entry = entries_[id];
    entry = {expiry, receipt, answered ? now : entry.answered_at};
    const auto drop = [&](std::map<Bytes, Entry>::iterator place) {
        floor_ = std::max(floor_, place->second.expiry);
        return entries_.erase(place);
    };
    for (auto place = entries_.begin(); place != entries_.end();) place = place->second.expiry + kMargin < now ? drop(place) : std::next(place);
    // The one that expires first makes room.
    while (entries_.size() > kMaximumEntries)
        drop(std::min_element(entries_.begin(), entries_.end(), [](const auto& a, const auto& b) { return a.second.expiry < b.second.expiry; }));
}

bool DeviceReplayLog::Refuses(const DeviceId& device, std::uint64_t now) {
    for (auto place = refusals_.begin(); place != refusals_.end();) place = IsRecent(place->second, now) ? std::next(place) : refusals_.erase(place);
    return refusals_.emplace(device, now).second;
}

bool DeviceReplayLog::FollowClock(std::uint64_t now) {
    if (created_ <= now + Envelope::kClockTolerance) return false;
    created_ = now;
    return true;
}

// The outbox

namespace {

using Kind = DeviceOutbox::Kind;
using State = DeviceOutbox::State;

constexpr const char* kKindNames[] = {"text", "removal", "hello", "keyRequest", "answer", "key"};
constexpr const char* kStateNames[] = {"waiting", "sent", "accepted", "rejected", "failed"};
constexpr const char* kFailureNames[] = {"recipientAway", "recipientFull", "tooLarge", "membership", "clockBehind"};

template <typename T, std::size_t count> T Named(const char* const (&names)[count], const std::string& name) {
    for (std::size_t index = 0; index < count; ++index)
        if (name == names[index]) return static_cast<T>(index);
    throw Unreadable{};
}

} // namespace

std::optional<DeviceMessage> DeviceOutbox::Kind::Message() const {
    switch (type) {
    case Type::Removal: return DeviceMessage::DeviceRemoved(*device, rotates);
    case Type::Hello: return DeviceMessage::Hello();
    case Type::KeyRequest: return DeviceMessage::SyncKeyRequest(about);
    case Type::Text:
    case Type::Answer:
    case Type::Key: break;
    }
    return std::nullopt;
}

WallTime DeviceOutbox::Entry::Due(double minute, bool is_fresh_start) const {
    if (!tried_at) return -std::numeric_limits<double>::infinity();
    constexpr double kWaits[] = {1, 10, 60, 360};
    constexpr int kCount = static_cast<int>(std::size(kWaits));
    return *tried_at + minute * (is_fresh_start ? 1 : tries <= kCount ? kWaits[std::max(tries, 1) - 1] : 720);
}

const DeviceOutbox::Entry* DeviceOutbox::Find(const Bytes& id) const {
    const auto found = std::find_if(entries_.begin(), entries_.end(), [&](const auto& entry) { return entry.id == id; });
    return found == entries_.end() ? nullptr : &*found;
}

void DeviceOutbox::Add(const SealedEnvelope& envelope, Kind kind, WallTime now) {
    entries_.push_back({envelope.id, envelope.recipient, std::move(kind), now, static_cast<WallTime>(envelope.expires_at), envelope.bytes});
}

bool DeviceOutbox::Contains(const Kind& kind, const DeviceId& device) const {
    return std::any_of(entries_.begin(), entries_.end(), [&](const auto& entry) { return entry.kind == kind && entry.recipient == device; });
}

std::vector<DeviceOutbox::Entry> DeviceOutbox::Due(WallTime now, double minute, bool is_fresh_start) const {
    std::vector<Entry> due;
    for (const bool wants_new : {true, false})
        for (const auto& entry : entries_)
            if (entry.IsNewText() == wants_new && entry.IsOpen() && now <= entry.expires_at
                && (entry.Due(minute, is_fresh_start) <= now || (entry.tried_at && *entry.tried_at > now)))
                due.push_back(entry);
    return due;
}

std::optional<WallTime> DeviceOutbox::NextDue(WallTime now, double minute) const {
    std::optional<WallTime> next;
    for (const auto& entry : entries_)
        if (entry.IsOpen() && now <= entry.expires_at) next = std::min(next.value_or(std::numeric_limits<double>::infinity()), entry.Due(minute, false));
    return next;
}

bool DeviceOutbox::IsClockBehind(WallTime now) const {
    return std::any_of(entries_.begin(), entries_.end(), [&](const auto& entry) { return entry.IsOpen() && entry.was_late && entry.expires_at > now; });
}

void DeviceOutbox::Tried(const Bytes& id, bool was_taken, std::optional<TransferFailure> failure, WallTime now) {
    const auto place = std::find_if(entries_.begin(), entries_.end(), [&](const auto& entry) { return entry.id == id; });
    // The answer to it may have been quicker than the service's own.
    if (place == entries_.end() || !place->IsOpen()) return;
    ++place->tries;
    place->tried_at = now;
    place->was_late = failure == TransferFailure::ClockBehind;
    const auto type = place->kind.type;
    if (type == Kind::Type::Answer || type == Kind::Type::Key) {
        if (was_taken) entries_.erase(place);
    } else if (was_taken) {
        place->state = {State::Type::Sent};
    } else if (failure && place->IsNewText()) {
        // The user decides. A text the service has had before is offered again all the same.
        place->state = {State::Type::Failed, DeviceReceipt::Reason::None, *failure};
        place->envelope.reset();
    }
}

std::optional<Kind> DeviceOutbox::Receive(const DeviceReceipt& receipt, const Bytes& message, const DeviceId& from) {
    const auto place = std::find_if(entries_.begin(), entries_.end(), [&](const auto& entry) { return entry.id == message && entry.recipient == from; });
    if (place == entries_.end() || receipt.status == DeviceReceipt::Status::Ignored) return std::nullopt;
    const Kind kind = place->kind;
    if (kind.type == Kind::Type::Text) {
        if (place->state.type == State::Type::Accepted || place->state.type == State::Type::Rejected) return std::nullopt;
        // Also for one that is not sent again, or that the service seemed to refuse: it has arrived.
        place->state = receipt.status == DeviceReceipt::Status::Accepted ? State{State::Type::Accepted} : State{State::Type::Rejected, receipt.reason};
        place->envelope.reset();
        return kind;
    }
    if (kind.type != Kind::Type::Removal) return std::nullopt;
    entries_.erase(place);
    return kind;
}

void DeviceOutbox::Keep(const Standing& standing) {
    EraseIf(entries_, [&](const auto& entry) {
        switch (entry.kind.type) {
        case Kind::Type::Removal:
        case Kind::Type::Hello:
        case Kind::Type::KeyRequest:
            return std::none_of(standing.begin(), standing.end(), [&](const auto& one) { return one.first == entry.kind && one.second == entry.recipient; });
        case Kind::Type::Text:
        case Kind::Type::Answer:
        case Kind::Type::Key: break;
        }
        return false;
    });
}

void DeviceOutbox::RemoveAll(const DeviceId& device) {
    EraseIf(entries_, [&](const auto& entry) { return entry.recipient == device; });
}

void DeviceOutbox::RemoveKeys(const DeviceId& device) {
    EraseIf(entries_, [&](const auto& entry) { return entry.recipient == device && entry.kind.type == Kind::Type::Key; });
}

void DeviceOutbox::Prune(WallTime now) {
    const auto is_text = [](const Entry& entry) { return entry.kind.type == Kind::Type::Text; };
    EraseIf(entries_, [&](const auto& entry) {
        if (!is_text(entry)) return now > entry.expires_at;
        const bool is_under_way = entry.state.type == State::Type::Waiting || entry.state.type == State::Type::Sent;
        return now > (is_under_way ? entry.expires_at : entry.created_at) + 86'400;
    });
    const auto texts = static_cast<std::size_t>(std::count_if(entries_.begin(), entries_.end(), is_text)), others = entries_.size() - texts;
    std::size_t spare_texts = texts > kMaximumTexts ? texts - kMaximumTexts : 0, spare_others = others > kMaximumOthers ? others - kMaximumOthers : 0;
    // The oldest, which come first. A text the service has not had is not dropped.
    std::vector<Entry> kept;
    for (auto& entry : entries_) {
        auto& spare = is_text(entry) ? spare_texts : spare_others;
        if (spare > 0 && !entry.IsNewText()) --spare;
        else kept.push_back(std::move(entry));
    }
    entries_ = std::move(kept);
    std::size_t bytes = 0;
    for (auto entry = entries_.rbegin(); entry != entries_.rend(); ++entry) {
        bytes += entry->envelope ? entry->envelope->size() : 0;
        // The service had it: the oldest of these are the ones not sent again.
        if (bytes > kMaximumBytes && entry->state.type == State::Type::Sent) entry->envelope.reset();
    }
}

Bytes DeviceOutbox::Encode() const {
    Json out{{"entries", Json::array()}};
    for (const auto& entry : entries_) {
        Json json{{"id", Base64Encode(entry.id)},
                  {"recipient", entry.recipient.text()},
                  {"kind", kKindNames[static_cast<int>(entry.kind.type)]},
                  {"createdAt", entry.created_at},
                  {"expiresAt", entry.expires_at},
                  {"state", kStateNames[static_cast<int>(entry.state.type)]},
                  {"tries", entry.tries},
                  {"wasLate", entry.was_late}};
        if (entry.kind.device) json["device"] = entry.kind.device->text(), json["rotates"] = entry.kind.rotates;
        if (!entry.kind.about.empty()) json["about"] = Base64Encode(entry.kind.about);
        if (entry.state.type == State::Type::Rejected) json["reason"] = static_cast<int>(entry.state.reason);
        if (entry.state.type == State::Type::Failed) json["failure"] = kFailureNames[static_cast<int>(entry.state.failure)];
        if (entry.envelope) json["envelope"] = Base64Encode(*entry.envelope);
        if (entry.tried_at) json["triedAt"] = *entry.tried_at;
        out["entries"].push_back(std::move(json));
    }
    return json::Write(out);
}

std::optional<DeviceOutbox> DeviceOutbox::Decode(std::string_view data) {
    try {
        const Json stored = json::Object(data);
        DeviceOutbox outbox;
        for (const auto& json : ListIn(stored, "entries")) {
            Entry entry{BytesIn(json, "id"), DeviceIn(json, "recipient"), {Named<Kind::Type>(kKindNames, TextIn(json, "kind"))}, NumberIn(json, "createdAt"), NumberIn(json, "expiresAt"), {}};
            if (Has(json, "about")) entry.kind.about = BytesIn(json, "about");
            if (entry.kind.type == Kind::Type::Removal) entry.kind.device = DeviceIn(json, "device"), entry.kind.rotates = FlagIn(json, "rotates");
            entry.state.type = Named<State::Type>(kStateNames, TextIn(json, "state"));
            if (entry.state.type == State::Type::Rejected) entry.state.reason = static_cast<DeviceReceipt::Reason>(CountIn<std::uint8_t>(json, "reason"));
            if (entry.state.type == State::Type::Failed) entry.state.failure = Named<TransferFailure>(kFailureNames, TextIn(json, "failure"));
            if (Has(json, "envelope")) entry.envelope = BytesIn(json, "envelope");
            entry.tries = static_cast<int>(CountIn<std::uint16_t>(json, "tries"));
            if (Has(json, "triedAt")) entry.tried_at = NumberIn(json, "triedAt");
            entry.was_late = FlagIn(json, "wasLate");
            outbox.entries_.push_back(std::move(entry));
        }
        return outbox;
    } catch (const Unreadable&) {
        return std::nullopt;
    }
}

// The places

std::unique_ptr<FileLock> DeviceStorage::Lock(const CancelToken& cancel) const {
    // Whoever has no time left must not take it.
    cancel.ThrowIfCancelled();
    std::unique_ptr<FileLock> lock;
    bool is_held = Reaching([&] {
        MakePrivateFolder(directory_);
        lock = std::make_unique<FileLock>(directory_ / kLockFile);
        return lock->TryLock();
    });
    for (int attempts = 500; !is_held; --attempts) {
        if (attempts <= 0) Unavailable();
        if (!cancel.Sleep(0.02)) throw CancelledError();
        is_held = Reaching([&] { return lock->TryLock(); });
    }
    return lock;
}

std::optional<DeviceVault> DeviceStorage::Vault() const {
    auto stored = StoredVault();
    if (stored && stored->host != host_) stored.reset();
    return stored;
}

std::optional<DeviceVault> DeviceStorage::StoredVault() const {
    // A machine that cannot tell which one it is neither uses what is stored nor deletes it.
    if (host_ && host_->empty()) Unavailable();
    const auto data = Reaching([&] { return secrets_->Read(); });
    return data ? std::optional(DeviceVault::Decode(*data)) : std::nullopt;
}

bool DeviceStorage::AreKeysSealed() const {
    return Reaching([&] {
        try {
            (void)secrets_->Read();
            return false;
        } catch (const SealedError&) {
            return true;
        }
    });
}

bool DeviceStorage::NeedsRepair(std::uint64_t now) const {
    const auto stored = StoredVault();
    if (!stored) return false;
    if (stored->host != host_) return true;
    auto log = StoredLog();
    return !log || log->FollowClock(now);
}

void DeviceStorage::Repair(std::uint64_t now) const {
    const auto stored = StoredVault();
    if (!stored) return;
    if (stored->host != host_) return Erase();
    (void)ReplayLog(now);
}

void DeviceStorage::Begin(const DeviceVault& vault) const {
    Erase();
    Save(DeviceReplayLog(0));
    Save(vault);
}

void DeviceStorage::Save(const DeviceVault& vault) const {
    Reaching([&] { secrets_->Write(vault.Encode()); });
}

void DeviceStorage::Erase() const {
    Reaching([&] {
        secrets_->Delete();
        for (const char* name : {kSeenFile, kOutboxFile, kBaseFile}) RemoveFile(directory_ / name);
    });
}

std::optional<Bytes> DeviceStorage::Read(const char* name) const {
    return Reaching([&] { return ReadPrivateFile(directory_ / name); });
}

void DeviceStorage::Write(const char* name, std::string_view data) const {
    Reaching([&] { WritePrivateFile(directory_ / name, data); });
}

std::optional<DeviceReplayLog> DeviceStorage::StoredLog() const {
    const auto data = Read(kSeenFile);
    if (!data) return std::nullopt;
    try {
        return DeviceReplayLog::Decode(*data);
    } catch (const ProtocolError& error) {
        if (error.fault() == Fault::UnsupportedVersion) throw StorageError(StorageError::Kind::Newer);
        return std::nullopt;
    }
}

DeviceReplayLog DeviceStorage::ReplayLog(std::uint64_t now) const {
    const auto stored = StoredLog();
    auto log = stored.value_or(DeviceReplayLog(now));
    if (log.FollowClock(now) || !stored) Save(log);
    return log;
}

void DeviceStorage::Save(const DeviceReplayLog& log) const { Write(kSeenFile, log.Encode()); }

DeviceOutbox DeviceStorage::Outbox() const {
    const auto data = Read(kOutboxFile);
    return data ? DeviceOutbox::Decode(*data).value_or(DeviceOutbox()) : DeviceOutbox();
}

void DeviceStorage::Save(const DeviceOutbox& outbox) const { Write(kOutboxFile, outbox.Encode()); }

std::optional<SettingsSyncBase> DeviceStorage::SyncBase() const {
    const auto data = Read(kBaseFile);
    if (!data) return std::nullopt;
    try {
        return SettingsSyncBase::Decode(*data);
    } catch (const ProtocolError&) {
        return std::nullopt;
    }
}

void DeviceStorage::Save(const std::optional<SettingsSyncBase>& base, const DeviceId& device) const {
    if (base) Write(kBaseFile, base->Encode(device));
    else Reaching([&] { RemoveFile(directory_ / kBaseFile); });
}

} // namespace xsime::service
