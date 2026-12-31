#pragma once
// An account's service in memory: for tests, previews and working on the pages without a
// server. It keeps the rules of the real one that the devices rely on.
#include "device_cloud.hpp"
#include "settings_sync.hpp"
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>

namespace xsime::service {

class MemoryDeviceCloud : public std::enable_shared_from_this<MemoryDeviceCloud> {
  public:
    struct Stored {
        DeviceRecord record;
        int session;
        WallTime last_seen;
    };
    struct Waiting {
        std::int64_t receipt;
        Bytes id;
        DeviceId from;
        Bytes bytes;
        WallTime expires_at;
    };
    struct Object {
        std::uint64_t version;
        Bytes bytes;
    };

    /// Starts a sign-in, as one device's connection. Two devices on one of these are two devices of
    /// one account and work with each other for real, down to the encryption.
    std::shared_ptr<DeviceCloud> SignIn();

    // What a page has to be shown with.
    void SetMember(bool is_member);
    void SetOffline(bool is_offline);
    /// A service that does not have these routes yet.
    void SetUnavailable(bool is_unavailable);
    /// How far the service's clock is ahead of the real time. For a device it is as if its own
    /// were that far behind.
    void SetClock(double ahead);
    /// Ends every sign-in, as when the user signs out everywhere.
    void EndSignIns();

    // For tests.
    void SetAccount(std::string account);
    void SetInboxPage(std::size_t size);
    /// Loses the answer of the next write after storing it.
    void LoseNextWriteAnswer();
    /// What a service that turns against its users could do.
    void ReplaceObject(const std::string& name, std::uint64_t version, Bytes bytes);
    void EmptyStorage();
    /// What the Center does when its database comes back from a crash: nothing that waited is there any more.
    void LoseWaiting();
    void Inject(const Bytes& bytes, const DeviceId& to, const DeviceId& from);
    void EndSession(int session);
    std::map<DeviceId, Stored> devices() const;
    std::set<DeviceId> removed() const;
    std::map<DeviceId, std::vector<Waiting>> waiting() const;
    std::size_t WaitingFor(const DeviceId& device) const;
    std::map<std::string, Object> objects() const;
    /// Everything that was ever sent, for tests that look at what the service sees or play it back.
    std::vector<Bytes> sent() const;
    std::vector<Bytes> written() const;
    std::size_t ListenerCount() const;

  private:
    friend class MemoryDeviceConnection;
    struct Listener {
        std::deque<CloudEvent> events;
        bool has_ended = false;
        std::optional<CloudError> error;
    };
    struct Session {
        std::optional<DeviceId> device;
        bool ended = false;
        std::vector<std::shared_ptr<Listener>> listeners;
    };

    // Called with the lock held.
    WallTime NowThere() const { return Now() + ahead_; }
    Session& Enter(int id, const CancelToken& cancel);
    DeviceId DeviceOf(const Session& session) const;
    void End(int id);
    void Close(Session& session, std::optional<CloudError> error);
    void Notify(CloudEvent event, const std::optional<DeviceId>& device = std::nullopt);
    void Empty();

    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::string account_ = "memory-account";
    bool is_member_ = true, is_offline_ = false, is_unavailable_ = false, loses_next_write_answer_ = false;
    std::size_t inbox_limit_ = 200, inbox_page_ = 50;
    double ahead_ = 0;
    std::map<DeviceId, Stored> devices_;
    std::set<DeviceId> removed_;
    std::map<DeviceId, std::vector<Waiting>> waiting_;
    std::map<std::string, Object> objects_;
    std::int64_t epoch_ = 1, receipts_ = 0;
    std::vector<Bytes> sent_, written_;
    std::map<int, Session> sessions_;
};

/// One sign-in at the service in memory.
class MemoryDeviceConnection final : public DeviceCloud {
  public:
    explicit MemoryDeviceConnection(std::shared_ptr<MemoryDeviceCloud> cloud, int session) : session(session), cloud_(std::move(cloud)) {}
    const int session;

    std::optional<std::set<std::string>> Entitlements() override;
    void SignOut() override;
    void Register(const Bytes& record, const CancelToken& cancel) override;
    CloudDeviceList Devices(const CancelToken& cancel) override;
    void Remove(const DeviceId& device, const CancelToken& cancel) override;
    void Send(const Bytes& bytes, const Bytes& id, const DeviceId& to, std::optional<WallTime> expires_at, const CancelToken& cancel) override;
    CloudInbox Inbox(const std::optional<std::string>& after, const CancelToken& cancel) override;
    void Acknowledge(const std::vector<std::string>& receipts, const CancelToken& cancel) override;
    CloudObject Object(const std::string& class_name, const std::string& object, const CancelToken& cancel) override;
    CloudWrite Write(const Bytes& bytes, const std::string& class_name, const std::string& object, const CloudObject& current, const CancelToken& cancel) override;
    void Clear(std::int64_t epoch, const CancelToken& cancel) override;
    void Events(const std::function<bool(CloudEvent)>& event, const CancelToken& cancel) override;

  private:
    std::shared_ptr<MemoryDeviceCloud> cloud_;
};

} // namespace xsime::service
