#pragma once
// The account and the device, put together the way the Apple apps do: what an application makes
// once and its pages draw from.
#include "device_link.hpp"
#include "service_account_model.hpp"
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <memory>
#include <thread>

namespace xsime::service {

/// What a platform supplies.
struct UserServiceParts {
    std::shared_ptr<Transport> transport;
    /// For the sign-in. Bind it to the machine (`MachineBoundStore`) where the store can be copied.
    std::shared_ptr<ServiceSecretStore> secrets;
    std::shared_ptr<DeviceSecretStore> device_secrets;
    /// A folder of the user's for this alone, the same for every process.
    std::filesystem::path folder;
    Platform platform = Platform::Linux;
    /// The machine's name, for the account's owner to tell the devices apart.
    std::string device_name;
    /// See `DeviceStorage`. Nothing where the keys cannot be carried to another machine.
    std::optional<Bytes> machine = {};
    /// Where received texts go. Without one they stay at the service.
    std::shared_ptr<DeviceTextInbox> inbox = {};
    /// Without it nothing syncs.
    std::shared_ptr<SyncedSettingsSource> settings = {};
    /// The service to use whatever the user chose: a test's practice service. Without one it is
    /// the server the user set (服务器地址, kept in `folder`), or else the official service.
    std::optional<std::string> address = {};
    /// The official service's address: another only where a stand-in plays its part.
    std::string official = ServiceClient::kOfficialAddress;
    /// Where an address the user types may be plain HTTP: less than the rule allows on a
    /// platform that reaches other machines only by HTTPS.
    service_address::PlainHttp plain_http = service_address::PlainHttp::kOwnNetwork;
    double pace = 2;
    WallClock now = Now;
};

/// The user's account at the service on this machine, and this machine as one of the account's
/// devices. A program has one, and only one of its processes calls `Start`: the service takes one
/// connection from each sign-in. The others may use everything else.
///
/// Typing never waits for anything here: every method but `Observe`, `Stop` and the ones that
/// read a state may block for as long as a network takes.
class UserService {
  public:
    explicit UserService(UserServiceParts parts);
    ~UserService();
    UserService(const UserService&) = delete;
    UserService& operator=(const UserService&) = delete;

    /// For 犀术AI, and for what the pages do not show.
    ServiceAccount& account() { return *account_; }
    /// For the account page.
    ServiceAccountModel& page() { return *page_; }
    /// For the page 我的设备, sending a text, and settings sync.
    DeviceLink& devices() { return *devices_; }

    /// Calls the handler after every change of `page().state()` or `devices().State()`, on a
    /// thread of its own and without a lock: hand it on to the thread that draws, and read both
    /// states there. Several changes in a row may come as one. One handler; the next replaces it.
    void Observe(std::function<void()> handler);

    /// Whether this machine was ever one of the account's devices. Reads no secret.
    bool WasUsed() const;
    /// Goes on as one of the account's devices: keeps a connection while there is something to
    /// wait for. For the start of a program only when `WasUsed`; the pages call it by themselves.
    void Start();
    /// Closes the connection, for an app that goes to the background.
    void Stop();
    /// The account page has come into view: shows what is known at once and asks the service again.
    void ShowAccount() { Show(false); }
    /// The page 我的设备 has. When it goes, call `devices().ClosePairing()` while a pairing is
    /// `Showing` or `Asking`: a code that is not on the screen is void.
    void ShowDevices() { Show(true); }

    /// Gives up whatever is under way and waits for it, for a program that ends: also for the
    /// calls of other threads, which end with an error. A sign-in that waits for its page ends only
    /// when that does, so close the `SignInPage` first. Not from something this calls.
    void Close();

  private:
    /// What the account page and the service say of who is signed in, and as what.
    struct Known {
        bool is_loaded = false, is_signed_in = false;
        int sign_ins = 0;
        std::optional<ServiceMembership> membership;
    };
    void Show(bool devices);
    void Changed();
    void Tell();
    void Follow();
    Known Look() const;

    const std::filesystem::path devices_folder_;
    const std::shared_ptr<ServiceAccount> account_;
    std::unique_ptr<DeviceLink> devices_;
    std::unique_ptr<ServiceAccountModel> page_;
    CancelSource closing_;
    Visits visits_;

    std::mutex mutex_;
    std::condition_variable wake_;
    std::function<void()> handler_;
    /// Rises with every change. Each thread keeps how far it is.
    std::uint64_t changes_ = 0;
    bool is_closed_ = false;
    std::thread teller_, follower_;
};

} // namespace xsime::service
