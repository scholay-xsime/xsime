#pragma once
// Keeps a sign-in to the machine it was made on.
#include "service_account.hpp"
#include <memory>
#include <mutex>

namespace xsime::service {

/// A store for secrets that travels with the user's folder is found again on another machine: in
/// a copied home folder, a restored backup, a cloned disk. The sign-in in it goes on being used on
/// the old one. A refresh token is good once, so the first request of the copy would end the
/// sign-in on both. A copy is therefore deleted before anything reads it. The service is not
/// told: where it was made, the sign-in is still good.
///
/// Every process uses one over the same `base`. Follows `MacServiceStore` of the macOS app.
class MachineBoundStore final : public ServiceSecretStore {
  public:
    /// `machine` as `platform::MachineId` gives it. While it is empty nobody can tell whether what
    /// is stored is this machine's own, so it is neither used nor deleted: everything throws.
    MachineBoundStore(std::shared_ptr<ServiceSecretStore> base, Bytes machine) : base_(std::move(base)), machine_(std::move(machine)) {}

    std::optional<Bytes> Read(const std::string& key) override;
    void Write(const std::string& key, const Bytes& data) override;
    void Delete(const std::string& key) override;
    void AskAgain() override { base_->AskAgain(); }

  private:
    void Check();

    const std::shared_ptr<ServiceSecretStore> base_;
    const Bytes machine_;
    std::mutex mutex_;
    /// Once is enough: a process does not move to another machine.
    bool is_checked_ = false;
};

} // namespace xsime::service
