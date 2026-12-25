#include "machine_store.hpp"

namespace xsime::service {
namespace {
constexpr const char* kMachineKey = "site-host";
/// What `ServiceAccount` keeps. The sign-in comes first.
constexpr const char* kAccountKeys[] = {ServiceAccount::kCredentialsKey, ServiceAccount::kEndingKey};
} // namespace

void MachineBoundStore::Check() {
    if (is_checked_) return;
    if (machine_.empty()) throw SystemError("this machine cannot be told from another", 0);
    // As text, which is all that some stores take.
    const Bytes machine = Base64Encode(machine_);
    const auto made = base_->Read(kMachineKey);
    if (made && *made != machine) {
        // The mark goes last. Should one of these fail, the rest is still known for a copy.
        for (const char* key : kAccountKeys) base_->Delete(key);
        base_->Delete(kMachineKey);
    } else if (!made && base_->Read(kAccountKeys[0])) {
        base_->Write(kMachineKey, machine);
    }
    is_checked_ = true;
}

std::optional<Bytes> MachineBoundStore::Read(const std::string& key) {
    const std::lock_guard<std::mutex> lock(mutex_);
    Check();
    return base_->Read(key);
}

void MachineBoundStore::Write(const std::string& key, const Bytes& data) {
    const std::lock_guard<std::mutex> lock(mutex_);
    try {
        Check();
    } catch (const SystemError&) {
        if (machine_.empty() || key != kAccountKeys[0]) throw;
        // Nothing here has been read yet, so this is a new sign-in and not the old one renewed. It
        // takes the place of one that does not open: the user would be locked out for good.
        for (const char* old : kAccountKeys) base_->Delete(old);
        base_->Delete(kMachineKey);
        is_checked_ = true;
    }
    // First, so that no sign-in is ever there without it.
    const Bytes machine = Base64Encode(machine_);
    if (base_->Read(kMachineKey) != machine) base_->Write(kMachineKey, machine);
    base_->Write(key, data);
}

void MachineBoundStore::Delete(const std::string& key) {
    const std::lock_guard<std::mutex> lock(mutex_);
    Check();
    base_->Delete(key);
    if (key == kAccountKeys[0]) base_->Delete(kMachineKey);
}

} // namespace xsime::service
