#pragma once
// What a device keeps: its keys and whom it trusts in the system's store for secrets, the
// rest in files.
#include "cancel.hpp"
#include "clock.hpp"
#include "device_envelope.hpp"
#include "device_identity.hpp"
#include "file_lock.hpp"
#include "settings_sync.hpp"
#include <exception>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace xsime::service {

class StorageError : public std::exception {
  public:
    enum class Kind {
        /// The store or a file cannot be used now, as while the user's keys are locked.
        Unavailable,
        /// Written by a newer version of the app.
        Newer,
    };
    explicit StorageError(Kind kind) : kind(kind) {}
    Kind kind;
    const char* what() const noexcept override { return kind == Kind::Newer ? "newer data" : "storage unavailable"; }
};

/// One secret item: the device's keys, the devices it trusts and the sync key. Called from any
/// thread, one call at a time. Throws when the store does not answer.
class DeviceSecretStore {
  public:
    virtual ~DeviceSecretStore() = default;
    virtual std::optional<Bytes> Read() = 0;
    virtual void Write(const Bytes& data) = 0;
    virtual void Delete() = 0;
    /// See `ServiceSecretStore::AskAgain`.
    virtual void AskAgain() {}
};

/// For tests and previews. Nothing is stored.
class MemoryDeviceSecretStore final : public DeviceSecretStore {
  public:
    std::optional<Bytes> Read() override {
        const std::lock_guard<std::mutex> lock(mutex_);
        return data_;
    }
    void Write(const Bytes& data) override {
        const std::lock_guard<std::mutex> lock(mutex_);
        data_ = data;
    }
    void Delete() override {
        const std::lock_guard<std::mutex> lock(mutex_);
        data_.reset();
    }

  private:
    std::mutex mutex_;
    std::optional<Bytes> data_;
};

/// The secret item. Who is trusted is kept here and not in a file, because it decides who can
/// read what this device sends.
class DeviceVault {
  public:
    struct Peer {
        DeviceId id;
        /// The peer's signed record, as checked when it was paired or last renewed.
        Bytes record;
        WallTime paired_at;
        /// Whether anything new and valid has arrived from it since. A computer sends nothing before.
        bool confirmed;
        /// On a phone: the computer has not been heard of since it was told hello, so it is told again.
        bool needs_hello;
        friend bool operator==(const Peer& a, const Peer& b) {
            return a.id == b.id && a.record == b.record && a.paired_at == b.paired_at && a.confirmed == b.confirmed && a.needs_hello == b.needs_hello;
        }
    };

    /// Somebody who still has to hear that a device was removed. Kept until the answer to that
    /// is here, however long the other one is away.
    struct Notice {
        DeviceId removed, recipient;
        /// Whether a device has taken on to replace the sync key.
        bool rotates;
        friend bool operator==(const Notice& a, const Notice& b) { return a.removed == b.removed && a.recipient == b.recipient && a.rotates == b.rotates; }
    };

    struct Sync {
        /// Off keeps the key: whoever turns sync on again must not need another device for it.
        bool enabled = false;
        std::optional<SettingsSyncKey> key = {};
        /// A key made here that no object is known to use yet.
        std::optional<SettingsSyncKey> pending = {};
        /// Other keys the object may turn out to use: those other devices sent, and those made
        /// here before `pending`.
        std::vector<SettingsSyncKey> offered = {};
        /// The name of the key the object uses, while this device does not have it.
        std::optional<Bytes> wanted = {};
        std::optional<SettingsSyncMark> mark = {};
        /// Devices that were removed and may know the key, and from when on this device replaces
        /// it. Until then the one who removed them may do that. The key is handed to nobody
        /// while there are any.
        std::map<DeviceId, WallTime> exposed = {};
        /// The highest turn of the key from before the service was emptied on the user's word.
        std::uint32_t past = 0;

        /// The highest turn of the key this device knows of. One made here for a fresh start comes after it.
        std::uint32_t Generation() const;
        /// Whether a turn of the key that nobody has vouched for can be right. The number goes up
        /// by one at a time. Without a bound a single wrong one would use up all there are.
        bool CanFollow(std::uint32_t generation) const { return generation <= std::max<std::uint32_t>(Generation(), 1'000'000) + 1'000; }
        bool NeedsNewKey(WallTime now) const;
        /// Whether this device sees to it that the key is replaced, now or later.
        bool IsReplacingKey() const { return enabled && !exposed.empty(); }
        void Offer(const SettingsSyncKey& next);

        friend bool operator==(const Sync& a, const Sync& b) {
            return a.enabled == b.enabled && a.key == b.key && a.pending == b.pending && a.offered == b.offered && a.wanted == b.wanted && a.mark == b.mark
                   && a.exposed == b.exposed && a.past == b.past;
        }
    };

    static constexpr int kVersion = 1;
    static constexpr std::size_t kMaximumPeers = 50, kMaximumRemoved = 200, kMaximumNotices = 200, kMaximumOffers = 8;

    DeviceVault(const DeviceIdentity& identity, std::optional<Bytes> host, std::string name)
        : host(std::move(host)), name(std::move(name)), signing_seed_(identity.signing_seed()), agreement_seed_(identity.agreement_seed()) {}

    /// Which machine the keys were made on, where the store does not see to that itself.
    std::optional<Bytes> host;
    /// The service's name for the account the devices belong to.
    std::optional<std::string> account;
    std::uint64_t sequence = 1;
    /// The name in the latest record.
    std::string name;
    /// The name the user chose, if any.
    std::optional<std::string> chosen_name;
    /// Removed here, and the service has not been told yet.
    std::vector<DeviceId> removals_to_report;
    std::optional<Sync> sync;

    const std::vector<Peer>& peers() const { return peers_; }
    /// Devices that may not come back, the latest last.
    const std::vector<DeviceId>& removed() const { return removed_; }
    const std::vector<Notice>& notices() const { return notices_; }

    DeviceIdentity Identity() const { return {signing_seed_, agreement_seed_}; }
    const Peer* FindPeer(const DeviceId& device) const;
    bool IsRemoved(const DeviceId& device) const;
    /// The checked record of a device this one trusts.
    std::optional<DeviceRecord> RecordOf(const DeviceId& device) const;
    RecordLookup Records() const {
        return [this](const DeviceId& device) { return RecordOf(device); };
    }

    /// Trusts a device from now on. A phone knows that the computer trusts it, and says hello; a
    /// computer waits for that.
    void Add(const DeviceRecord& record, bool confirmed, WallTime now);
    /// Something new and valid has arrived from a device.
    void HearFrom(const DeviceId& device);
    /// Takes a newer record of a trusted device, if it is one.
    void Renew(const DeviceRecord& record);
    /// Stops trusting a device, for good. `replacing_key_from`: from when on this device replaces
    /// the sync key, or nothing if that device cannot know the one in use.
    void Remove(const DeviceId& device, std::optional<WallTime> replacing_key_from);
    /// Takes back that a device is trusted, as if it had never been: it may be paired again.
    void Revoke(const DeviceId& device, WallTime now);
    /// Everybody this device trusts, except the one it has it from, is to hear of a removal.
    void Announce(const DeviceId& removed, bool rotates, const std::optional<DeviceId>& except = std::nullopt);
    /// The recipient has answered.
    void Settle(const DeviceId& removed, const DeviceId& recipient);

    Bytes Encode() const;
    /// Throws `StorageError`.
    static DeviceVault Decode(std::string_view data);

    friend bool operator==(const DeviceVault& a, const DeviceVault& b) {
        return a.host == b.host && a.account == b.account && a.sequence == b.sequence && a.name == b.name && a.chosen_name == b.chosen_name
               && a.removals_to_report == b.removals_to_report && a.sync == b.sync && a.signing_seed_ == b.signing_seed_ && a.agreement_seed_ == b.agreement_seed_
               && a.peers_ == b.peers_ && a.removed_ == b.removed_ && a.notices_ == b.notices_;
    }
    friend bool operator!=(const DeviceVault& a, const DeviceVault& b) { return !(a == b); }

  private:
    void Forget(const DeviceId& device);
    void Expose(const DeviceId& device, WallTime from);

    Bytes signing_seed_, agreement_seed_;
    std::vector<Peer> peers_;
    std::vector<DeviceId> removed_;
    std::vector<Notice> notices_;
};

/// The envelopes this device has already dealt with, shared by its processes and kept across
/// restarts, each with what was answered: a sender that missed the answer sends the same bytes
/// again, and must get the same answer without the user getting the text twice.
class DeviceReplayLog {
  public:
    struct Entry {
        std::uint64_t expiry = 0;
        /// What the sender was told, if it was told how it went.
        std::optional<DeviceReceipt> receipt = {};
        /// When this device last answered. 0 if it has not.
        std::uint64_t answered_at = 0;
        friend bool operator==(const Entry& a, const Entry& b) { return a.expiry == b.expiry && a.receipt == b.receipt && a.answered_at == b.answered_at; }
    };

    static constexpr std::size_t kMaximumEntries = 20'000;
    /// How long an entry outlives its envelope.
    static constexpr std::uint64_t kMargin = 86'400;
    /// How long one answer has to do.
    static constexpr std::uint64_t kAnswerInterval = 3'600;

    explicit DeviceReplayLog(std::uint64_t created) : created_(created) {}
    /// Throws `ProtocolError`.
    static DeviceReplayLog Decode(std::string_view data);
    Bytes Encode() const;

    /// When the log was started anew because the one before was gone. A text that is not newer
    /// may have been here. 0 for the log made together with the keys, before which nothing can have been.
    std::uint64_t created() const { return created_; }
    const std::map<Bytes, Entry>& entries() const { return entries_; }
    const Entry* Find(const Bytes& id) const;

    /// Whether an envelope that has no entry may have had one.
    bool HasDropped(std::uint64_t expiry) const { return expiry <= floor_; }
    /// Whether a text made at this time would be in the log if it had been here before.
    bool Covers(std::uint64_t created_at) const { return created_ == 0 || created_at > created_ + Envelope::kClockTolerance; }
    /// Whether the answer to an envelope is still good. A time still to come is from a clock that has been put right since.
    bool IsAnswered(const Bytes& id, std::uint64_t now) const;

    void Record(const Bytes& id, std::uint64_t expiry, const std::optional<DeviceReceipt>& receipt, bool answered, std::uint64_t now);
    /// Whether to tell a device that this one is too old for its message, and notes that it is
    /// told. Nobody can say here what the message was. If it was the same from the other side,
    /// two versions would go on refusing each other for ever.
    bool Refuses(const DeviceId& device, std::uint64_t now);
    /// A log started while the clock ran ahead would call every text older than itself. Returns whether it was one.
    bool FollowClock(std::uint64_t now);

    friend bool operator==(const DeviceReplayLog& a, const DeviceReplayLog& b) {
        return a.created_ == b.created_ && a.floor_ == b.floor_ && a.entries_ == b.entries_ && a.refusals_ == b.refusals_;
    }

  private:
    static bool IsRecent(std::uint64_t time, std::uint64_t now) { return time <= now && now - time < kAnswerInterval; }

    std::uint64_t created_ = 0;
    /// The latest expiry of any entry that was cleared away.
    std::uint64_t floor_ = 0;
    std::map<Bytes, Entry> entries_;
    /// When each device was last told that this one is too old for its messages.
    std::map<DeviceId, std::uint64_t> refusals_;
};

enum class TransferFailure {
    /// The other device is not signed in to the account.
    RecipientAway,
    /// Too much is waiting for the other device already.
    RecipientFull,
    TooLarge,
    Membership,
    /// This device's clock is days behind, so that a text has expired before it is sent.
    ClockBehind,
};

/// What this device has sent or still has to send. Only sealed bytes are kept, never a text.
///
/// That the service took an envelope does not mean that it arrives: what waits there can be lost.
/// So whatever has an answer is kept until that is here, and the same bytes are sent again.
class DeviceOutbox {
  public:
    struct Kind {
        enum class Type {
            /// Shown to the user. Answered with a receipt.
            Text,
            /// That `device` was removed. Answered with a receipt.
            Removal,
            /// Answered with hello, or anything else from the computer.
            Hello,
            /// The wish for the key with the name `about`. Answered with the key.
            KeyRequest,
            /// The answer to the message with the number `about`. Should it get lost, the message comes again.
            Answer,
            /// A new sync key for a device that has not asked. Should it get lost, the device will ask.
            Key,
        };
        Type type;
        std::optional<DeviceId> device = {};
        bool rotates = false;
        Bytes about = {};

        static Kind Text() { return {Type::Text}; }
        static Kind Removal(DeviceId device, bool rotates) { return {Type::Removal, std::move(device), rotates}; }
        static Kind Hello() { return {Type::Hello}; }
        static Kind KeyRequest(Bytes key) { return {Type::KeyRequest, {}, false, std::move(key)}; }
        static Kind Answer(Bytes message) { return {Type::Answer, {}, false, std::move(message)}; }
        static Kind Key() { return {Type::Key}; }
        /// What it says, for those that are said again until they are answered.
        std::optional<DeviceMessage> Message() const;
        friend bool operator==(const Kind& a, const Kind& b) { return a.type == b.type && a.device == b.device && a.rotates == b.rotates && a.about == b.about; }
    };

    struct State {
        enum class Type {
            Waiting,
            /// The service has had it.
            Sent,
            Accepted,
            Rejected,
            Failed,
        };
        Type type = Type::Waiting;
        DeviceReceipt::Reason reason = DeviceReceipt::Reason::None;
        TransferFailure failure = TransferFailure::RecipientAway;
        friend bool operator==(const State& a, const State& b) { return a.type == b.type && a.reason == b.reason && a.failure == b.failure; }
    };

    struct Entry {
        Bytes id;
        DeviceId recipient;
        Kind kind;
        WallTime created_at, expires_at;
        /// The sealed bytes, for as long as they may have to be sent. Sending again sends these.
        std::optional<Bytes> envelope;
        State state = {};
        /// How often it was offered to the service, and when last.
        int tries = 0;
        std::optional<WallTime> tried_at = {};
        /// By the service's clock it was over already when it was last offered.
        bool was_late = false;

        bool IsOpen() const { return envelope && (state.type == State::Type::Waiting || state.type == State::Type::Sent); }
        /// A text the service has not had yet. How that goes is told to the user.
        bool IsNewText() const { return kind.type == Kind::Type::Text && state.type == State::Type::Waiting; }
        /// When to send it next. `minute` is that long, except in tests.
        WallTime Due(double minute, bool is_fresh_start) const;
        friend bool operator==(const Entry& a, const Entry& b) {
            return a.id == b.id && a.recipient == b.recipient && a.kind == b.kind && a.created_at == b.created_at && a.expires_at == b.expires_at && a.envelope == b.envelope
                   && a.state == b.state && a.tries == b.tries && a.tried_at == b.tried_at && a.was_late == b.was_late;
        }
    };
    using Standing = std::vector<std::pair<Kind, DeviceId>>;

    static constexpr std::size_t kMaximumTexts = 100, kMaximumOthers = 900;
    /// For all envelopes together. A keyboard has little memory.
    static constexpr std::size_t kMaximumBytes = 2'000'000;

    const std::vector<Entry>& entries() const { return entries_; }
    const Entry* Find(const Bytes& id) const;
    void Add(const SealedEnvelope& envelope, Kind kind, WallTime now);
    bool Contains(const Kind& kind, const DeviceId& device) const;
    /// What to offer to the service now. A time still to come is from a clock that has been put
    /// right since. New texts go first: all that is sent again may be more than the service takes
    /// in a minute.
    std::vector<Entry> Due(WallTime now, double minute, bool is_fresh_start) const;
    /// When there is something to offer again.
    std::optional<WallTime> NextDue(WallTime now, double minute) const;
    /// Whether something here cannot be sent because this device's clock is behind. The service's
    /// was past the end of it, and time does not run backwards: as long as this one is not there
    /// yet, it is this one that is wrong.
    bool IsClockBehind(WallTime now) const;
    /// Notes that an entry was offered to the service, whether it was taken, and if not, why, as
    /// far as that is something to tell the user.
    void Tried(const Bytes& id, bool was_taken, std::optional<TransferFailure> failure, WallTime now);
    /// Takes a receipt only for something sent to the very device it comes from. The first one
    /// stands. Returns what it was for.
    std::optional<Kind> Receive(const DeviceReceipt& receipt, const Bytes& message, const DeviceId& from);
    /// Drops what no longer has to be said until it is answered.
    void Keep(const Standing& standing);
    void RemoveAll(const DeviceId& device);
    void RemoveKeys(const DeviceId& device);
    /// Drops what has run out. Finished texts stay for a day so the user can see how they went.
    void Prune(WallTime now);

    Bytes Encode() const;
    /// Nothing for what cannot be read.
    static std::optional<DeviceOutbox> Decode(std::string_view data);

    friend bool operator==(const DeviceOutbox& a, const DeviceOutbox& b) { return a.entries_ == b.entries_; }
    friend bool operator!=(const DeviceOutbox& a, const DeviceOutbox& b) { return !(a == b); }

  private:
    std::vector<Entry> entries_;
};

/// Where one device keeps all this. All processes of the input method use the same places.
/// Everything here throws `StorageError`.
class DeviceStorage {
  public:
    /// `directory` belongs to this alone. `host` names the machine, on a system whose store for
    /// secrets can be carried to another one; one that is empty is a machine that cannot tell.
    DeviceStorage(std::shared_ptr<DeviceSecretStore> secrets, std::filesystem::path directory, std::optional<Bytes> host = std::nullopt)
        : secrets_(std::move(secrets)), directory_(std::move(directory)), host_(std::move(host)) {}

    const std::shared_ptr<DeviceSecretStore>& secrets() const { return secrets_; }
    const std::filesystem::path& directory() const { return directory_; }
    const std::optional<Bytes>& host() const { return host_; }

    /// A lock which holds between processes and between threads of one process. It is only ever
    /// held for a short piece of work on this device, never while waiting for anything.
    std::unique_ptr<FileLock> Lock(const CancelToken& cancel) const;

    /// The stored keys, or nothing when this is not a device yet. Keys that were made on another
    /// machine are not this one's: two machines must never be the same device.
    std::optional<DeviceVault> Vault() const;
    /// Whether there are keys that the system refuses to decrypt. This may pass, so it alone is no
    /// reason to give them up. Throws when they cannot be read at all.
    bool AreKeysSealed() const;
    /// Whether `Repair` has something to do.
    bool NeedsRepair(std::uint64_t now) const;
    /// Deletes keys that came here from another machine, and makes the record of seen messages
    /// good again. Only while holding the lock: another process may be making new ones.
    void Repair(std::uint64_t now) const;
    /// Stores the keys of a device made just now. Whatever an earlier one left behind goes first.
    void Begin(const DeviceVault& vault) const;
    void Save(const DeviceVault& vault) const;
    /// Forgets the device: keys, trusted devices, sync key and everything kept with them.
    void Erase() const;

    /// The record of seen messages. One that is gone is started anew and stored at once, before
    /// anything is judged by it: made again for every message, it would be younger than all of
    /// them. Only while holding the lock.
    DeviceReplayLog ReplayLog(std::uint64_t now) const;
    void Save(const DeviceReplayLog& log) const;
    /// An outbox that cannot be read is started anew: it holds nothing that is not lost by then.
    DeviceOutbox Outbox() const;
    void Save(const DeviceOutbox& outbox) const;
    /// What this device had at its last sync, or nothing when it has not joined yet.
    std::optional<SettingsSyncBase> SyncBase() const;
    void Save(const std::optional<SettingsSyncBase>& base, const DeviceId& device) const;

  private:
    std::optional<DeviceVault> StoredVault() const;
    /// Nothing when there is none, or none that can be made out. One that cannot be read now stops
    /// everything that depends on it: it does not count as gone.
    std::optional<DeviceReplayLog> StoredLog() const;
    std::optional<Bytes> Read(const char* name) const;
    void Write(const char* name, std::string_view data) const;

    std::shared_ptr<DeviceSecretStore> secrets_;
    std::filesystem::path directory_;
    std::optional<Bytes> host_;
};

} // namespace xsime::service
