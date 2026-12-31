#pragma once
// The inside of `DeviceLink`. Not for others.
//
// It follows a Swift actor. One lock, `mutex_`, is held by whoever is at work in here, except
// while waiting: for the service, the app, another process or another thread. Every such wait
// goes through `Outside` or `changed_`, and whatever was read before it may be different after.
#include "device_link.hpp"
#include "device_pairing.hpp"
#include "service_error.hpp"
#include "visits.hpp"
#include <condition_variable>
#include <deque>
#include <list>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace xsime::service {

class DeviceLinkBody {
  public:
    using PairingKind = DevicePairingState::Kind;
    using FailureKind = DevicePairingFailure::Kind;
    using Kind = DeviceOutbox::Kind;
    using ErrorKind = CloudError::Kind;

    DeviceLinkBody(std::shared_ptr<DeviceCloud> cloud, DeviceStorage storage, Platform platform, std::string name, std::shared_ptr<DeviceTextInbox> inbox,
                   std::shared_ptr<SyncedSettingsSource> settings, double pace, WallClock now, std::shared_ptr<DeviceClipboardSource> clipboard);
    ~DeviceLinkBody() { Close(); }

    void Close();
    void Observe(std::function<void(const DeviceLinkState&)> handler);
    /// The state as it was published last. Never waits for `mutex_`.
    DeviceLinkState Shown() const {
        const std::lock_guard<std::mutex> lock(notices_mutex_);
        return shown_;
    }
    /// Runs something short with the lock held: now, or as soon as the lock is free. For a thread
    /// that must not wait. It comes before every call that is made after it.
    void Soon(std::function<void()> work);

    /// A call from outside: it holds the lock, and `Close` waits for it.
    class Call {
      public:
        explicit Call(DeviceLinkBody& body) : visit_(body.visits_), lock_(body.mutex_) { body.RunErrands(); }

      private:
        const Visits::Visit visit_;
        const std::lock_guard<std::mutex> lock_;
    };

    // All that follow are called with the lock held.

    /// The user has asked for what follows.
    void AskAgain() { storage_.secrets()->AskAgain(); }
    void Start();
    void Stop();
    void Look();
    void Refresh();
    void AccountChanged();
    void SignedOut();
    void LoadDevices();
    void Rename(const std::string& name);
    void Remove(const DeviceId& device);
    void ShowCode();
    void AllowPairing();
    void DeclinePairing() { Refuse({}); }
    void Scan(const std::string& text);
    void ClosePairing();
    DeviceTransfer Send(const std::string& text, const DeviceId& to, const std::string& title);
    void Fetch();
    std::vector<DeviceClipboardItem> RequestClipboard(const DeviceId& computer, std::size_t limit, double wait);
    void SetSync(bool is_on);
    void ResetSync();
    void ClearSync();
    void SettingsChanged();
    void SyncNow();
    bool IsAtWork() const { return is_fetching_ || flushing_ || is_syncing_; }

    std::mutex mutex_;
    DeviceLinkState state_;

  private:
    // Waiting and threads

    /// Does what `Soon` was given and has not been done. With the lock held.
    void RunErrands();
    /// Does what has to wait without the lock.
    template <typename Work> auto Outside(Work&& work) {
        struct Away {
            std::mutex& mutex;
            explicit Away(std::mutex& mutex) : mutex(mutex) { mutex.unlock(); }
            ~Away() { mutex.lock(); }
        } away(mutex_);
        return work();
    }
    /// Runs work with the lock held on a thread that `Close` waits for.
    void Spawn(std::function<void()> work);
    /// Waits, without the lock, by a clock that also counts while the device sleeps. False when it was called off.
    bool SleepUntil(Instant at, const CancelToken& cancel);
    double Minute() const { return pace_ * 30; }
    WallTime Time() const { return now_(); }
    std::uint64_t Clock() const { return Seconds(now_()); }

    // State

    void Publish(const std::function<void(DeviceLinkState&)>& change = {});
    void ShowTransfers(const DeviceOutbox& outbox);
    std::string ShownName(const DeviceId& device) const;
    DeviceTransfer Transfer(const DeviceOutbox::Entry& entry, std::string name) const;
    /// Notes what went wrong outside a pairing or a sync, for the devices screen.
    void Note(const std::exception_ptr& error);
    void NoteCurrent() { Note(std::current_exception()); }
    void SetProblem(std::optional<DeviceLinkProblem> problem);

    // Stored state

    /// Runs one step with what is stored, alone among all processes that share it. A step cannot
    /// wait for anything, neither the service nor the app nor the user.
    template <typename Step> auto Alone(Step&& step) {
        const auto lock = Outside([&] { return storage_.Lock(closing_.token()); });
        return step();
    }
    /// Runs one change to what is stored. The vault given is as it is now; the change keeps its
    /// own with `Keep`.
    template <typename Change> auto Locked(Change&& change) {
        return Alone([&] {
            vault_ = storage_.Vault();
            if (!vault_) throw CloudError(ErrorKind::NotRegistered);
            const DeviceVault stored = *vault_;
            return change(stored);
        });
    }
    /// The same, for a change to nothing but the vault. Returns what is stored then.
    template <typename Change> DeviceVault ChangeVault(Change&& change) {
        return Locked([&](const DeviceVault& stored) {
            DeviceVault next = stored;
            change(next);
            Keep(next);
            return next;
        });
    }
    void Keep(const DeviceVault& next);
    /// The stored keys, made now if this is not a device yet.
    DeviceVault OwnVault();
    DeviceRecord OwnRecord(const DeviceVault& vault) const { return {vault.Identity(), platform_, vault.name, vault.sequence}; }
    /// Forgets keys, trusted devices, sync key and what is under way. The next use makes a new device.
    void Forget();
    /// The user has replaced a sign-in that did not open by a new one. Keys that the system does not
    /// decrypt either would keep this from ever being a device again, so they are given up, with
    /// the devices this one trusted. Keys that open stay.
    void SettleKeys();
    /// The two halves of `Forget`: what is stored, while `Alone`, and what is shown.
    void Erase();
    void ShowForgotten();

    // Life

    void Round();
    bool IsPairing() const;
    /// Opens or closes the connection to match what there is to wait for.
    void ReconsiderConnection();
    void Listen(const CancelToken& cancel);
    void Take(CloudEvent event);
    /// Looks again by itself after this long, for as long as the app runs. There is one such look
    /// at a time, the soonest.
    void Wake(double seconds);
    /// Tries once more in about a minute what failed while the connection stands: no event of the
    /// service would prompt it.
    void RetryLater(const std::exception_ptr& error);

    // This device at the service

    /// Makes sure the service knows which device this sign-in runs on. Whoever asks while that is
    /// under way waits for it: two at once would refuse each other's record.
    DeviceVault Register();
    DeviceVault RegisterNow();
    void Announce(const std::string& name);
    void TakeList(const CloudDeviceList& list);

    // Removing

    /// What removing means on this device, whoever asked for it. `replacing_key_from`: from when on
    /// the sync key is replaced here, or nothing if that device cannot know it.
    void Drop(const DeviceId& device, std::optional<WallTime> replacing_key_from, DeviceVault& vault);
    /// Takes over from another device that one was removed, and passes it on to the others. They
    /// may not know the one this comes from.
    void Learn(const DeviceId& device, const DeviceId& source, bool rotates, std::optional<WallTime> replacing_key_from, DeviceVault& vault);
    void DropMail(const DeviceId& device);

    // Pairing

    void Refuse(const DevicePairingState& result);
    void EndPairing(const DevicePairingState& result);
    void EndPairing(FailureKind failure) { EndPairing(DevicePairingState::Failed(failure)); }
    void FailPairing(const std::exception_ptr& error);
    void DropUsedCodesLater();
    void DropExpiredCodes();
    /// Pairing messages are their own number: the same bytes are the same message. Each side keeps
    /// the code's time by itself. The service is not told when the message is over: by a clock that
    /// is days behind it would be before it is sent, and nobody would hear that it is the clock.
    void Deliver(const Bytes& message, const DeviceId& to);
    /// The same where a failure is made up for: the phone asks again and gets the same answer.
    void TryToDeliver(const Bytes& message, const DeviceId& to);
    /// Asks for what waits while a pairing is open, whether or not the connection works, and ends
    /// it when its time is up.
    void WatchPairing();
    bool WatchPairingOnce(int round);
    void ReceivePairing(const Bytes& data);
    /// Two devices came with one code, so one of them is not the user's. Whatever was allowed is
    /// undone, not removed: the one that was allowed may well be the user's own.
    void CodeWasSeen(const std::optional<DeviceId>& allowed, const std::vector<PairingHost::Answered>& refusals);
    /// The user has thought better of a phone that has not answered yet.
    void Withdraw(const DeviceId& device);
    /// Undoes a pairing as if it had never been. The device may be paired again, no other device
    /// hears of it, and in the account it stays.
    void TakeBack(const DeviceId& device);
    void Accept(const DeviceRecord& computer, const PairingGuest& guest);
    /// The computer says this phone was removed before. Its keys are of no use any more, and the
    /// service ties a sign-in to its keys. So the sign-in goes with them.
    void Leave();
    /// The phone has answered: the pairing on the screen is done.
    void FinishPairing(const DeviceId& device);

    // Sending

    /// Seals a message for a trusted device and puts it into the outbox. Returns its number, or
    /// nothing when there is no such device or the same answer waits there already. While `Alone`.
    std::optional<Bytes> Queue(const DeviceMessage& message, const Kind& kind, const DeviceId& to, const DeviceVault& vault);
    /// The outbox, with everything in it that has to be said until it is answered, and nothing of
    /// that kind that has been answered. What that is stands in the vault: an envelope expires, and
    /// the outbox may be gone. While `Alone`.
    DeviceOutbox StockedOutbox(const DeviceVault& stored);
    /// Sends what is left to send, and tells the service about removed devices.
    ///
    /// Whoever asks while it runs waits for it, so that a text just written down has been tried once
    /// this returns. Like `Fetch` and `SyncNow`, only `Close` calls it off: the other device would
    /// wait for something that was never sent.
    void Flush();
    /// False when it has to be tried again later.
    bool FlushOnce();
    /// Looks again when something has waited long enough for its answer, or for another device to
    /// replace the sync key.
    void PlanNextRound(bool is_member);
    /// Offers one envelope to the service. What stands in the way of all of them is thrown; what is
    /// wrong with this one must not hold back those behind it.
    void Offer(const DeviceOutbox::Entry& entry);

    // Receiving

    enum class Taken {
        /// There is nothing more to do with it.
        Done,
        /// The app has no room for it.
        Later,
        /// By this device's clock it has expired, or is not written yet. The service hands out
        /// nothing that has expired, so it is a clock that is wrong, and the message is good.
        WrongTime,
    };
    /// A phone's wish for the clipboard, as far as it can be judged while `Alone`.
    struct ClipboardWish {
        Bytes id;
        DeviceId phone;
        std::string phone_name;
        Platform platform;
        std::size_t max_items;
        /// Not made just now, or possibly here before.
        bool is_stale;
    };
    /// A request this device has made and still waits for.
    struct ClipboardAsk {
        Bytes id;
        std::optional<std::vector<DeviceClipboardItem>> items = {};
        std::optional<DeviceClipboardError::Kind> failure = {};
        bool IsOver() const { return items || failure; }
    };
    struct Reading {
        bool is_wrong_time = false, wants_sync = false;
        std::optional<ClipboardWish> clipboard = {};
        /// A new text. Nothing about it is written down before the app has it.
        std::optional<ReceivedDeviceText> text = {};
        std::optional<AuthenticEnvelope> envelope = {};
    };
    /// False when the service could not be asked.
    bool FetchAll();
    void FetchPages();
    /// Deals with one item. Only what is done with is acknowledged; the service keeps the rest.
    Taken TakeItem(const Bytes& bytes);
    /// Reads one envelope and does what it says, except that a new text goes to the app first.
    /// Everything but a text does the same when it is done twice, so an envelope that comes again is
    /// read again, unless it was answered a short while ago. While `Alone`.
    Reading Read(const Bytes& bytes, const DeviceVault& stored);

    // The computer's clipboard

    /// On the computer: answers a phone, once. The clipboard is read here and nowhere earlier.
    /// Not while `Alone`.
    void AnswerClipboard(const ClipboardWish& wish);
    /// On the phone: an answer has come. Only the one that is waited for counts, and only the first.
    void TakeClipboardAnswer(const DeviceId& from, const DeviceClipboardAnswer& answer);
    /// On the phone: a receipt for the request says that the computer did not understand it.
    void TakeClipboardReceipt(const DeviceId& from, const Bytes& about, const DeviceReceipt& receipt);

    // Settings sync

    /// What the service holds, as it was found.
    struct Found {
        CloudObject object;
        SettingsSyncKey key;
        SettingsSyncMark mark;
        SettingsSyncDocument document;
        /// The document with what was changed here.
        SettingsSyncDocument merged;
    };
    struct Step {
        enum class Kind {
            Done,
            NeedsKey,
            /// Apply `found` here, then go on with `Adopt`.
            Merge,
            /// Write `bytes`, which are under `key`.
            Write,
        };
        Kind kind;
        std::optional<Found> found = {};
        Bytes bytes = {};
        std::optional<SettingsSyncKey> key = {};
    };
    std::uint64_t Milliseconds() const;
    bool IsSyncOn() const { return vault_ && vault_->sync && vault_->sync->enabled; }
    bool SyncAll();
    CloudObject ReadObject();
    /// Reads, merges, applies, and writes only if there is something to add. Whoever wrote in
    /// between is read again first.
    SettingsSyncState SyncOnce(bool resetting);
    // While `Alone`:
    /// One look at the object.
    Step Merge(const CloudObject& object, const DeviceVault& stored, const SettingValues& values);
    /// The object has been taken over here. Notes that, and says what to write back.
    Step Adopt(const Found& found, const DeviceVault& stored, const SettingValues& values);
    /// A new start from this device's settings, over whatever is there.
    Step Replace(const CloudObject& object, const DeviceVault& stored, const SettingValues& values);
    /// Writes this device's settings, and nothing else, under a key made for it. It is never one
    /// from before: where the versions begin again at 1, an object from the first time would
    /// otherwise fit in the place of a new one.
    Step StartAfter(std::uint32_t generation, const CloudObject& object, DeviceVault::Sync sync, const DeviceVault& stored, const SettingValues& values);
    void Keep(const DeviceVault& stored, const DeviceVault::Sync& sync);
    /// The object at the service is known to use this key. A key that was made here to replace
    /// another is handed to the other devices now, and not a moment earlier.
    DeviceVault::Sync Use(const SettingsSyncKey& key, DeviceVault::Sync sync, const DeviceVault& stored);
    /// Hands the key to a device that asks for the one this device has, if sync is on here. Returns
    /// whether it did.
    bool AnswerKeyRequest(const Bytes& key_id, const Bytes& message, const DeviceId& from, const DeviceVault& vault);
    /// Takes a key another device sent. It counts only once the object at the service uses it. The
    /// devices the sender no longer trusts are removed here first, so that whoever has a new key also
    /// knows who must not get it. Returns whether to sync now.
    bool TakeKey(const DeviceSyncKeyGrant& grant, const DeviceId& sender, const DeviceId& me, DeviceVault& vault);
    /// Changes the settings here that the merged document says are different, or none of them.
    /// Returns this device's settings as they are then. Not while `Alone`.
    SettingValues Apply(const SettingsSyncDocument& merged, const SettingValues& values);

    const std::shared_ptr<DeviceCloud> cloud_;
    const DeviceStorage storage_;
    const Platform platform_;
    const std::string system_name_;
    const std::shared_ptr<DeviceTextInbox> inbox_;
    const std::shared_ptr<SyncedSettingsSource> settings_;
    const std::shared_ptr<DeviceClipboardSource> clipboard_;
    const double pace_;
    const WallClock now_;

    CancelSource closing_;
    /// Somebody else's work that others wait for has ended.
    std::condition_variable_any changed_;
    struct Worker {
        std::thread thread;
        std::shared_ptr<bool> has_ended;
    };
    std::list<Worker> workers_;
    bool is_closed_ = false;

    Visits visits_;
    std::mutex errands_mutex_;
    std::condition_variable errands_changed_;
    std::deque<std::function<void()>> errands_;
    bool errands_are_over_ = false;
    std::thread errander_;

    using Observer = std::shared_ptr<const std::function<void(const DeviceLinkState&)>>;
    /// Held for a moment only, also by those who must not wait.
    mutable std::mutex notices_mutex_;
    DeviceLinkState shown_;
    std::condition_variable notices_changed_;
    std::deque<std::pair<Observer, DeviceLinkState>> notices_;
    bool notices_are_over_ = false;
    std::vector<Observer> observers_;
    std::thread notifier_;

    /// What was last read or written. Another process may have changed the stored one since.
    std::optional<DeviceVault> vault_;
    std::optional<std::set<std::string>> entitlements_;
    /// Whether the service knows which device this sign-in runs on, as far as this process has seen.
    bool is_registered_ = false;
    struct Registering {
        bool is_done = false;
        std::optional<DeviceVault> vault;
        std::exception_ptr error;
    };
    std::shared_ptr<Registering> registering_;
    std::optional<std::map<DeviceId, LinkedDevice>> listed_;

    bool is_running_ = false;
    std::optional<CancelSource> connection_;
    /// Another process of this app has the connection. Two that took it back from each other would
    /// do so for ever: this one asks now and then, until there is a new reason to connect.
    bool is_replaced_ = false;
    /// Whether something cannot be sent because of this device's clock.
    bool is_clock_behind_ = false;
    bool is_fetching_ = false, fetch_again_ = false;
    /// The round of sending that is under way. True once it is over.
    std::shared_ptr<bool> flushing_;
    bool flush_again_ = false;
    /// Whatever has not been answered is sent again when the app starts, and when a connection stands anew.
    bool is_fresh_start_ = true;
    bool is_syncing_ = false, sync_again_ = false, wants_reset_ = false;
    std::optional<CancelSource> sync_delay_;
    /// The next look that nothing at the service will prompt.
    struct Alarm {
        Instant at;
        CancelSource source;
    };
    std::optional<Alarm> alarm_;

    std::optional<PairingHost> host_;
    /// When the user was asked about a phone.
    std::optional<Instant> asked_at_;
    /// Codes that have done their work. They are watched until their time is up, in case a second
    /// device turns up with one.
    std::vector<PairingHost> used_hosts_;
    std::optional<PairingGuest> guest_;
    /// On the phone: pairings that the computer can still take back, for that reason.
    std::vector<PairingGuest> used_guests_;
    std::optional<CancelSource> used_codes_;
    std::optional<DeviceId> pairing_device_;
    std::optional<CancelSource> pairing_watch_;

    /// The computers this phone is asking, each once at a time.
    std::map<DeviceId, std::shared_ptr<ClipboardAsk>> clipboard_asks_;
    /// When each phone last asked this computer and was not told to wait. In memory only.
    std::map<DeviceId, WallTime> clipboard_asked_at_;
};

} // namespace xsime::service
