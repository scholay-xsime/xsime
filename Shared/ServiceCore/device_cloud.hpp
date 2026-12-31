#pragma once
// What the devices of an account need from its service, kept apart from how it is reached.
// Nothing the service says decides whom a device trusts.
#include "cancel.hpp"
#include "clock.hpp"
#include "device_identity.hpp"
#include <exception>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace xsime::service {

/// What went wrong at the account's service, in the terms the devices act on.
class CloudError : public std::exception {
  public:
    enum class Kind {
        /// Nobody is signed in, or the service has ended the sign-in.
        SignedOut,
        /// The service cannot be reached right now.
        Offline,
        /// Too many requests, or the service is full: try again in a while.
        Busy,
        /// This site does not offer the service.
        Unavailable,
        /// For members only.
        Membership,
        /// The service does not know which device this sign-in runs on.
        NotRegistered,
        /// The account removed this device. It can only come back as a new one.
        DeviceRemoved,
        /// This sign-in belongs to another device: the user has to sign in again.
        DeviceBound,
        /// The service holds a record of this device with the number `sequence`, and wants a higher one.
        StaleRecord,
        UnknownRecipient,
        RecipientFull,
        TooLarge,
        /// By the service's clock, what was to be sent had expired already.
        Expired,
        /// The account's storage was emptied since it was read.
        EpochChanged,
        /// Something this version does not know, by the service's own `code`.
        Other,
    };

    CloudError(Kind kind, std::string code = {}, std::uint64_t sequence = 0) : kind(kind), code(std::move(code)), sequence(sequence) {}
    static CloudError Other(std::string code) { return {Kind::Other, std::move(code)}; }
    static CloudError StaleRecord(std::uint64_t sequence) { return {Kind::StaleRecord, {}, sequence}; }

    Kind kind;
    std::string code;
    std::uint64_t sequence;

    const char* what() const noexcept override { return code.empty() ? "device service" : code.c_str(); }
    friend bool operator==(const CloudError& a, const CloudError& b) { return a.kind == b.kind && a.code == b.code && a.sequence == b.sequence; }
    friend bool operator!=(const CloudError& a, const CloudError& b) { return !(a == b); }
};

/// The names of the memberships' entitlements that matter here.
inline constexpr char kRelayEntitlement[] = "relay";
inline constexpr char kSyncEntitlement[] = "sync";

struct CloudDeviceList {
    struct Device {
        /// The signed record as the device registered it. To be checked like any other.
        Bytes record;
        std::optional<WallTime> last_seen;
        bool is_current = false;
    };
    /// The service's own name for the account, the same on all its devices.
    std::string account;
    std::vector<Device> devices;
};

struct CloudInbox {
    struct Item {
        /// What acknowledges the item. Means nothing else.
        std::string receipt;
        Bytes bytes;
    };
    std::vector<Item> items;
    bool more = false;
};

/// The current state of one object in storage. No `bytes` when there is none.
struct CloudObject {
    std::int64_t epoch = 0;
    std::uint64_t version = 0;
    std::optional<Bytes> bytes = {};
};

/// Either the version it was written as, or what somebody else wrote first.
struct CloudWrite {
    std::uint64_t version = 0;
    std::optional<CloudObject> conflict = {};
};

enum class CloudEvent {
    /// The connection stands: from here on nothing is missed.
    Ready,
    Relay,
    Storage,
    Devices,
    /// The last one: the same sign-in has another connection now.
    Replaced,
};

/// Every method blocks until the service has answered, may be called from any thread, and throws
/// `CloudError`, or `CancelledError` soon after `cancel` was called off.
class DeviceCloud {
  public:
    virtual ~DeviceCloud() = default;

    /// The entitlements of the signed-in account, or nothing while nobody is signed in. Sends nothing.
    /// Throws when it cannot be told now: that is not the same as signed out.
    virtual std::optional<std::set<std::string>> Entitlements() = 0;
    /// Whether the sign-in took the place of one that could not be read, and nobody has looked since
    /// whether the keys of this device were lost with that one. It stays so until `KeysAreSettled`,
    /// also when the program ends in between.
    virtual bool MayKeysBeLost() { return false; }
    virtual void KeysAreSettled() {}
    /// Gives up this device's sign-in, here and at the service.
    virtual void SignOut() = 0;
    virtual void Register(const Bytes& record, const CancelToken& cancel) = 0;
    virtual CloudDeviceList Devices(const CancelToken& cancel) = 0;
    virtual void Remove(const DeviceId& device, const CancelToken& cancel) = 0;
    /// The same id for the same recipient stores nothing twice. Without a time the service keeps
    /// it for as long as it keeps anything, by its own clock.
    virtual void Send(const Bytes& bytes, const Bytes& id, const DeviceId& to, std::optional<WallTime> expires_at, const CancelToken& cancel) = 0;
    /// Oldest first, at most a page of them. Items stay until they are acknowledged. `after`,
    /// the receipt of an item seen before, asks for what lies behind it.
    virtual CloudInbox Inbox(const std::optional<std::string>& after, const CancelToken& cancel) = 0;
    virtual void Acknowledge(const std::vector<std::string>& receipts, const CancelToken& cancel) = 0;
    virtual CloudObject Object(const std::string& class_name, const std::string& object, const CancelToken& cancel) = 0;
    /// Writes over `current`, if that is still what is there. The new version is one higher.
    virtual CloudWrite Write(const Bytes& bytes, const std::string& class_name, const std::string& object, const CloudObject& current, const CancelToken& cancel) = 0;
    /// Deletes every object the account has stored, if nobody did since `epoch`.
    virtual void Clear(std::int64_t epoch, const CancelToken& cancel) = 0;
    /// Says that something waits, never what. Returns when the connection ends, or when `event`
    /// returns false. There is one per sign-in: a second one ends the first.
    virtual void Events(const std::function<bool(CloudEvent)>& event, const CancelToken& cancel) = 0;
};

} // namespace xsime::service
