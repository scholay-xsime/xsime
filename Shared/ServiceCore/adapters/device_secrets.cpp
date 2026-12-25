#include "platform.hpp"

namespace xsime::service::platform {
namespace {

class DeviceSecrets final : public DeviceSecretStore {
  public:
    explicit DeviceSecrets(std::shared_ptr<ServiceSecretStore> store) : store_(std::move(store)) {}
    std::optional<Bytes> Read() override { return store_->Read(kKey); }
    void Write(const Bytes& data) override { store_->Write(kKey, data); }
    void Delete() override { store_->Delete(kKey); }
    void AskAgain() override { store_->AskAgain(); }

  private:
    static constexpr const char* kKey = "device-keys";
    const std::shared_ptr<ServiceSecretStore> store_;
};

} // namespace

std::shared_ptr<DeviceSecretStore> MakeDeviceSecretStore(std::shared_ptr<ServiceSecretStore> store) { return std::make_shared<DeviceSecrets>(std::move(store)); }

} // namespace xsime::service::platform
