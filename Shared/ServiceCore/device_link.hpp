#pragma once
// One device's part in its account: pairing, sending and receiving text, settings sync.
// The rules are docs/protocols/pairing.md, envelope.md and settings-sync.md. Follows
// `DeviceLink` in RimesCore.
#include "clock.hpp"
#include "device_cloud.hpp"
#include "device_storage.hpp"
#include "settings_sync.hpp"
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace xsime::service {

// What the screens show

/// A device of the account as this one knows it. Its name is its own claim.
struct LinkedDevice {
    enum class Status {
        Paired,
        /// Allowed here, but nothing has arrived from it yet. Nothing is sent to it before.
        Waiting,
        /// Paired, but not signed in to the account at the moment.
        Away,
        /// In the account, and not paired with this device.
        Unpaired,
    };
    DeviceId id;
    std::string name;
    Platform platform;
    Status status;
    std::optional<WallTime> paired_at = {}, last_seen = {};

    friend bool operator==(const LinkedDevice& a, const LinkedDevice& b) {
        return a.id == b.id && a.name == b.name && a.platform == b.platform && a.status == b.status && a.paired_at == b.paired_at && a.last_seen == b.last_seen;
    }
};

struct DevicePairingFailure {
    enum class Kind {
        /// The other side said no.
        Declined,
        Expired,
        /// The two clocks are more than ten minutes apart.
        ClocksDiffer,
        /// The computer had removed this phone. The phone is signed out now and has to sign in anew.
        RemovedBefore,
        /// This phone had removed the computer. It is the computer that has to sign in anew.
        ComputerRemovedBefore,
        /// Two devices used one code: somebody else saw it. Neither is trusted.
        CodeSeenElsewhere,
        /// What was scanned is not a pairing code.
        NotACode,
        /// The code is from a newer version of the app.
        NeedsUpdate,
        /// The computer is not signed in to the same account.
        OtherAccount,
        Storage,
        /// `error` says what.
        Service,
    };
    Kind kind;
    std::optional<CloudError> error = {};
    friend bool operator==(const DevicePairingFailure& a, const DevicePairingFailure& b) { return a.kind == b.kind && a.error == b.error; }
};

struct DevicePairingState {
    enum class Kind {
        Idle,
        /// On the computer: show `code` as a QR code until `until`. Never log it: it lets a phone in.
        Showing,
        /// On the computer: a phone has scanned the code. Its `name` is its own claim.
        Asking,
        /// On the computer: allowed, and the phone has not answered yet.
        Confirming,
        /// On the phone: waiting for somebody to allow it on the computer.
        Waiting,
        /// With `name`.
        Paired,
        /// For the reason in `failure`.
        Failed,
    };
    Kind kind = Kind::Idle;
    std::string code = {};
    WallTime until = 0;
    std::string name = {};
    std::optional<Platform> platform = {};
    std::optional<DevicePairingFailure> failure = {};

    static DevicePairingState Showing(std::string code, WallTime until) { return {Kind::Showing, std::move(code), until}; }
    static DevicePairingState Asking(std::string name, Platform platform) { return {Kind::Asking, {}, 0, std::move(name), platform}; }
    static DevicePairingState Confirming(std::string name) { return {Kind::Confirming, {}, 0, std::move(name)}; }
    static DevicePairingState Paired(std::string name) { return {Kind::Paired, {}, 0, std::move(name)}; }
    static DevicePairingState Failed(DevicePairingFailure failure) { return {Kind::Failed, {}, 0, {}, {}, std::move(failure)}; }
    static DevicePairingState Failed(DevicePairingFailure::Kind kind) { return Failed(DevicePairingFailure{kind}); }

    friend bool operator==(const DevicePairingState& a, const DevicePairingState& b) {
        return a.kind == b.kind && a.code == b.code && a.until == b.until && a.name == b.name && a.platform == b.platform && a.failure == b.failure;
    }
};

/// One text sent from here, by how far it got. The text itself is not kept.
struct DeviceTransfer {
    enum class State {
        /// Not at the service yet; tried again until it expires.
        Waiting,
        /// At the service, until the other device fetches it.
        Sent,
        /// The other device has it, to be confirmed there.
        Delivered,
        TooLong,
        Blocked,
        /// The other device needs an update.
        Unsupported,
        /// The other device did not take it: it had lost its record of what it has had, and
        /// cannot tell whether this was in it. In ten minutes it can.
        Uncertain,
        Refused,
        /// Nobody fetched it in seven days.
        Expired,
        /// Not sent, for the reason in `failure`.
        Failed,
    };
    std::string id;
    DeviceId device;
    std::string device_name;
    WallTime created_at;
    State state;
    std::optional<TransferFailure> failure = {};

    friend bool operator==(const DeviceTransfer& a, const DeviceTransfer& b) {
        return a.id == b.id && a.device == b.device && a.device_name == b.device_name && a.created_at == b.created_at && a.state == b.state && a.failure == b.failure;
    }
};

struct SettingsSyncProblem {
    enum class Kind {
        /// What the service holds is older than what this device has seen, or gone. Nothing here
        /// was changed. Resetting puts this device's settings in its place.
        RolledBack,
        NeedsUpdate,
        Unreadable,
        /// The settings could not be changed here; they are as they were.
        CouldNotApply,
        Membership,
        Storage,
        /// `error` says what.
        Service,
    };
    Kind kind;
    std::optional<CloudError> error = {};
    friend bool operator==(const SettingsSyncProblem& a, const SettingsSyncProblem& b) { return a.kind == b.kind && a.error == b.error; }
};

struct SettingsSyncState {
    enum class Kind {
        Off,
        Working,
        /// Since `at`.
        UpToDate,
        /// Other devices have the key and have been asked. One of them has to be running.
        WaitingForKey,
        /// For the reason in `problem`.
        Failed,
    };
    Kind kind = Kind::Off;
    WallTime at = 0;
    std::optional<SettingsSyncProblem> problem = {};
    static SettingsSyncState Failed(SettingsSyncProblem problem) { return {Kind::Failed, 0, std::move(problem)}; }
    static SettingsSyncState Failed(SettingsSyncProblem::Kind kind) { return Failed(SettingsSyncProblem{kind}); }
    friend bool operator==(const SettingsSyncState& a, const SettingsSyncState& b) { return a.kind == b.kind && a.at == b.at && a.problem == b.problem; }
};

struct DeviceLinkProblem {
    enum class Kind {
        /// Something waits at the service that by this device's clock has expired or is not yet
        /// written. It is taken in once the clocks of the two devices agree.
        Clock,
        /// This device's clock is days behind the service's. What the other devices have to hear
        /// from it goes out once the clock is right.
        ClockBehind,
        Storage,
        /// A newer version of the app wrote what is stored here.
        NewerData,
        /// `error` says what.
        Service,
    };
    Kind kind;
    std::optional<CloudError> error = {};
    friend bool operator==(const DeviceLinkProblem& a, const DeviceLinkProblem& b) { return a.kind == b.kind && a.error == b.error; }
};

struct DeviceLinkState {
    /// False until the first look at what is stored.
    bool is_loaded = false;
    bool is_signed_in = false;
    /// Whether the account may send to its devices, and whether it may sync. Members only.
    /// Receiving, listing and removing devices need neither.
    bool can_send = false, can_sync = false;
    /// The name other devices see for this one.
    std::string name = {};
    /// The devices this one trusts, the latest first.
    std::vector<LinkedDevice> devices = {};
    /// The account's other devices, not paired with this one.
    std::vector<LinkedDevice> unpaired = {};
    DevicePairingState pairing = {};
    /// Texts sent from here in the last days, the latest first.
    std::vector<DeviceTransfer> transfers = {};
    SettingsSyncState sync = {};
    std::optional<DeviceLinkProblem> problem = {};
    /// Rises with every change, so that a late one can be told apart.
    std::uint64_t revision = 0;

    /// The devices a text can be sent to now. One that signed out and came back is a new device.
    /// The old one, which nothing reaches any more, is not offered beside it under the same name.
    std::vector<LinkedDevice> Recipients() const;
    std::vector<LinkedDevice> Phones() const;
    std::vector<LinkedDevice> Computers() const;

    friend bool operator==(const DeviceLinkState& a, const DeviceLinkState& b) {
        return a.is_loaded == b.is_loaded && a.is_signed_in == b.is_signed_in && a.can_send == b.can_send && a.can_sync == b.can_sync && a.name == b.name
               && a.devices == b.devices && a.unpaired == b.unpaired && a.pairing == b.pairing && a.transfers == b.transfers && a.sync == b.sync
               && a.problem == b.problem && a.revision == b.revision;
    }
};

// What the apps provide

/// A text from another device, already decrypted and checked. Never to be logged.
struct ReceivedDeviceText {
    /// The same for the same message, should it arrive again after a crash.
    std::string id;
    std::string text, title;
    DeviceId device;
    std::string device_name;
    Platform platform;
    WallTime sent_at;
};

enum class DeviceInboxAnswer {
    /// It is on disk, waiting for the user.
    Accepted,
    TooLarge,
    /// The user does not want anything from this device.
    Blocked,
    /// There is no room, or it cannot be written now. The text stays at the service.
    Later,
};

/// Where received texts go on this device.
class DeviceTextInbox {
  public:
    virtual ~DeviceTextInbox() = default;
    /// Stores a text for the user to look at. It has to be on disk before this answers
    /// `Accepted`. A text must never be typed, or put into the buffer, without the user. One
    /// with an `id` that is there already was stored before: answer `Accepted`. Called from any
    /// thread, one call at a time for each `DeviceLink`.
    virtual DeviceInboxAnswer Receive(const ReceivedDeviceText& text) = 0;
};

class DeviceSendError : public std::exception {
  public:
    enum class Kind {
        Empty,
        TooLong,
        NotPaired,
        /// The phone has not confirmed the pairing yet.
        NotConfirmed,
        Membership,
        SignedOut,
        Storage,
    };
    explicit DeviceSendError(Kind kind) : kind(kind) {}
    Kind kind;
    const char* what() const noexcept override { return "device send"; }
};

/// Runs this device's part. One per process; the app and its keyboard may both have one over
/// the same storage. Nothing here runs unless the user is signed in and uses it.
///
/// Every method may be called from any thread. Those that ask the service block until it has
/// answered, so none belongs on a thread that draws or types; `State`, `Observe`, `Stop` and
/// `SettingsChanged` return at once, also while the system asks for the password of a keyring. Only `Send` and `ClearSync` throw: how the others went is
/// in the state.
class DeviceLink {
  public:
    static constexpr std::size_t kMaximumCharacters = 20'000;
    /// How long a device that has taken on to replace the sync key has for it, before the others do.
    static constexpr double kReplacementTime = 86'400;

    /// `name` is this device's own, for the others to see. Without an `inbox` received texts
    /// stay at the service; without `settings` nothing syncs.
    ///
    /// `pace`: seconds between two looks at the inbox while a pairing is open, and before the
    /// first new attempt after a connection broke. Everything else that waits is counted in
    /// minutes of thirty of these, so that a test need not take that long.
    ///
    /// `clipboard`: on a computer, what lets its phones ask for the clipboard's text. Without one
    /// every such request is answered with `NotPaired`.
    DeviceLink(std::shared_ptr<DeviceCloud> cloud, DeviceStorage storage, Platform platform, std::string name, std::shared_ptr<DeviceTextInbox> inbox,
               std::shared_ptr<SyncedSettingsSource> settings, double pace = 2, WallClock now = Now, std::shared_ptr<DeviceClipboardSource> clipboard = {});
    /// Closes. Not from an observer.
    ~DeviceLink();
    DeviceLink(const DeviceLink&) = delete;
    DeviceLink& operator=(const DeviceLink&) = delete;

    /// Ends whatever is under way and waits for it, also for calls of other threads, for a process
    /// that is about to end. What is not finished is on disk, and goes on the next time. Nothing
    /// works after that.
    void Close();

    // State

    DeviceLinkState State() const;
    /// Calls the handler with the state now and after every change, in order, on a thread of its
    /// own and without any lock. A handler that takes its time only holds up the next one.
    void Observe(std::function<void(const DeviceLinkState&)> handler);

    // Life

    /// Reads what is stored and, while there is something to wait for (a paired device, an open
    /// pairing, settings sync), keeps a connection to the service. For an app that keeps running.
    void Start();
    /// Closes the connection, for an app that goes to the background.
    void Stop();
    /// Reads what is stored, without asking the service anything.
    void Look();
    /// One round: takes in what waits, sends what is left to send, syncs. For a keyboard, or an
    /// app that was just opened. Does nothing for a device that was never used for this.
    void Refresh();
    /// The user signed in, or the account changed at the service.
    void AccountChanged();
    /// The user signed out, or deleted the account: this stops being one of its devices. Call it
    /// for the user's own choice only. A sign-in the service has ended keeps everything, and
    /// signing in to the same account again goes on from there.
    void SignedOut();

    // This device and the others

    /// Asks the service for the account's devices, and makes this one of them.
    void LoadDevices();
    /// Changes the name other devices see. An empty one goes back to the system's.
    void Rename(const std::string& name);
    /// Stops trusting a device, for good. That holds here at once; telling the service and the
    /// other devices, and replacing the sync key, is made up for later when it fails now.
    void Remove(const DeviceId& device);

    // Pairing

    /// On the computer: makes a code and shows it for five minutes.
    void ShowCode();
    /// On the computer: the user confirms that the phone asking is their own.
    void AllowPairing();
    void DeclinePairing();
    /// On the phone: takes what the camera read, asks the computer, and waits for the answer.
    void Scan(const std::string& text);
    /// Closes the pairing screen. One that is under way is given up, and a phone that is asking
    /// is told no; a finished one stands.
    void ClosePairing();

    // Text

    /// Seals a text for a paired device and sends it, now or as soon as the service can be
    /// reached. Only call this for something the user chose to send. Throws `DeviceSendError`.
    DeviceTransfer Send(const std::string& text, const DeviceId& to, const std::string& title = {});
    /// There is room for received texts again.
    void InboxHasRoom();

    // The computer's clipboard

    /// On a phone: asks a paired computer for the text of its clipboard, once, and waits up to
    /// `wait` seconds for the answer. Only call this when the user has tapped for it: never when a
    /// page appears, on a timer or to try again. The request is sent once and kept nowhere, and
    /// what comes back is not stored here. An empty list: the computer has no text to give.
    /// Throws `DeviceClipboardError`; `device_link_text::Clipboard` words it. While one request to
    /// a computer is under way a second one to the same computer ends with `Pending`.
    std::vector<DeviceClipboardItem> RequestClipboard(const DeviceId& computer, std::size_t limit = device_clipboard::kMaximumItems,
                                                      double wait = device_clipboard::kWait);

    // Settings sync

    /// Turns settings sync on or off on this device. Turned on, the device takes over what the
    /// others have and adds only what nobody has set yet.
    void SetSync(bool is_on);
    /// Puts this device's settings in place of what the service holds, under a new key. For when
    /// no device can hand over the key, or the service lost what it had. Ask first.
    void ResetSync();
    /// Turns sync off here and deletes what the service holds of it, for every device. No device
    /// loses a setting. Ask first. Throws `CloudError` or `StorageError` when it could not.
    void ClearSync();
    /// A setting that syncs was changed on this device. Several changes in a row are synced once.
    void SettingsChanged();
    void SyncNow();

    /// Whether a fetch, a round of sending or a sync is under way. For tests.
    bool IsAtWork() const;

  private:
    std::unique_ptr<class DeviceLinkBody> body_;
};

} // namespace xsime::service
