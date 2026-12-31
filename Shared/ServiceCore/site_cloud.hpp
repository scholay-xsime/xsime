#pragma once
// The devices' service as the site serves it. The contract is the Center's
// `rssd/SITE-SERVICES.md`: Devices, Notifications, The device relay, Storage.
#include "device_cloud.hpp"
#include "service_account.hpp"
#include <memory>

namespace xsime::service {

/// This device's part in the account that `account` is signed in to.
class SiteDeviceCloud final : public DeviceCloud {
  public:
    explicit SiteDeviceCloud(std::shared_ptr<ServiceAccount> account, WallClock now = Now) : account_(std::move(account)), now_(std::move(now)) {}

    std::optional<std::set<std::string>> Entitlements() override;
    bool MayKeysBeLost() override;
    void KeysAreSettled() override;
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

    static CloudError ErrorFor(int status, const std::string& code);

  private:
    std::string Call(const char* method, const std::string& path, const std::string& body, const CancelToken& cancel);

    std::shared_ptr<ServiceAccount> account_;
    WallClock now_;
};

} // namespace xsime::service
