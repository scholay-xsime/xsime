#include "user_service.hpp"
#include "private_file.hpp"
#include "site_cloud.hpp"

namespace xsime::service {
using Phase = ServiceAccountState::Phase;

namespace {
std::shared_ptr<ServiceAccount> MakeAccount(const UserServiceParts& parts) {
    // The lock is in it.
    MakePrivateFolder(parts.folder);
    ServiceAccountOptions options;
    options.refresh_lock = parts.folder / "account.lock";
    options.now = parts.now;
    return std::make_shared<ServiceAccount>(parts.secrets, parts.transport, options);
}

/// Where the address of the user's own server is kept. There is no such file for the official service.
std::filesystem::path AddressFile(const std::filesystem::path& folder) { return folder / "server-address"; }

/// The service a sign-in goes to. A file that cannot be read, or that holds no address, is the
/// official service: the page shows that, and the user sets the address again.
std::string Address(const UserServiceParts& parts) {
    if (parts.address) return *parts.address;
    try {
        if (const auto kept = ReadPrivateFile(AddressFile(parts.folder))) return service_address::Normalize(std::string(kept->begin(), kept->end()));
    } catch (const SystemError&) {
    } catch (const ServiceError&) {
    }
    return parts.official;
}
} // namespace

UserService::UserService(UserServiceParts parts)
    : devices_folder_(parts.folder / "devices"), account_(MakeAccount(parts)),
      devices_(std::make_unique<DeviceLink>(std::make_shared<SiteDeviceCloud>(account_, parts.now), DeviceStorage(parts.device_secrets, devices_folder_, parts.machine), parts.platform,
                                            parts.device_name, parts.inbox, parts.settings, parts.pace, parts.now)),
      page_(std::make_unique<ServiceAccountModel>(account_, Address(parts), parts.device_name,
                                                  ServiceAccountListener{[this] { Changed(); },
                                                                         // Signed out by the user, or the account is gone. What belonged to it here goes as well.
                                                                         [this] { devices_->SignedOut(); },
                                                                         [file = AddressFile(parts.folder)](const std::optional<std::string>& address) {
                                                                             if (address) WritePrivateFile(file, *address);
                                                                             else RemoveFile(file);
                                                                         }},
                                                  parts.now, parts.official, parts.plain_http)) {
    teller_ = std::thread([this] { Tell(); });
    follower_ = std::thread([this] { Follow(); });
    devices_->Observe([this](const DeviceLinkState&) { Changed(); });
}

UserService::~UserService() { Close(); }

void UserService::Close() {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (is_closed_) return;
        is_closed_ = true;
        wake_.notify_all();
    }
    closing_.Cancel();
    account_->CallOff();
    devices_->Close();
    follower_.join();
    teller_.join();
    // Threads of the program that are still in here. Each ends, now that everything is called off.
    page_->Close();
    visits_.WaitForOthers();
    account_->Close();
}

void UserService::Observe(std::function<void()> handler) {
    const std::lock_guard<std::mutex> lock(mutex_);
    handler_ = std::move(handler);
    ++changes_;
    wake_.notify_all();
}

void UserService::Changed() {
    const std::lock_guard<std::mutex> lock(mutex_);
    ++changes_;
    wake_.notify_all();
}

void UserService::Tell() {
    for (std::uint64_t told = 0;;) {
        std::function<void()> handler;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [&] { return is_closed_ || changes_ != told; });
            if (is_closed_) return;
            told = changes_;
            handler = handler_;
        }
        if (handler) handler();
    }
}

UserService::Known UserService::Look() const {
    const auto state = page_->state();
    return {state.loaded, state.phase == Phase::SignedIn, state.sign_ins, page_->Membership()};
}

/// Carries what one half hears over to the other. The connection is often the first to be told
/// that the service has ended the sign-in or the membership, and the account page is where the
/// user signs in.
void UserService::Follow() {
    const auto cancel = closing_.token();
    Known known;
    bool was_signed_in = false, had_membership_trouble = false;
    for (std::uint64_t seen = 0;;) {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [&] { return is_closed_ || changes_ != seen; });
            if (is_closed_) return;
            seen = changes_;
        }
        const Known now = Look();
        const auto devices = devices_->State();
        try {
            // Reading the stored session for the first time is not a sign-in. One in another
            // process shows only in that nobody was signed in before.
            if (now.is_signed_in && (now.sign_ins != known.sign_ins || (known.is_loaded && !known.is_signed_in))) {
                devices_->AccountChanged();
                // Makes this machine one of the account's devices, so that the others list it
                // before its page has ever been opened here.
                devices_->LoadDevices();
            } else if (known.is_loaded && known.is_signed_in && !now.is_signed_in) {
                devices_->Look();
            } else if (known.is_loaded && now.is_signed_in && known.membership != now.membership) {
                devices_->Refresh();
            }
            known = now;
            if (devices.is_loaded && was_signed_in && !devices.is_signed_in && now.is_signed_in) page_->Load(cancel);
            const bool has_membership_trouble = devices.sync.problem && devices.sync.problem->kind == SettingsSyncProblem::Kind::Membership;
            if (has_membership_trouble && !had_membership_trouble && now.membership) page_->Refresh(cancel);
            was_signed_in = devices.is_loaded && devices.is_signed_in;
            had_membership_trouble = has_membership_trouble;
        } catch (const std::exception&) {
            // What went wrong is in the states.
        }
    }
}

bool UserService::WasUsed() const {
    std::error_code ignored;
    return std::filesystem::exists(devices_folder_, ignored);
}

void UserService::Start() {
    const Visits::Visit visit(visits_);
    devices_->Start();
}
void UserService::Stop() { devices_->Stop(); }

void UserService::Show(bool devices) {
    const Visits::Visit visit(visits_);
    const auto cancel = closing_.token();
    account_->AskAgain();
    if (WasUsed()) devices_->Start();
    switch (page_->state().phase) {
    case Phase::SignedIn: page_->RefreshIfOlderThan(30, cancel); break;
    // Also after a sign-in in another process.
    case Phase::SignedOut: page_->Load(cancel); break;
    case Phase::SigningIn: return;
    }
    if (page_->state().phase != Phase::SignedIn || !devices) return;
    // How a pairing went was said when it happened.
    using Pairing = DevicePairingState::Kind;
    const auto pairing = devices_->State().pairing.kind;
    if (pairing == Pairing::Paired || pairing == Pairing::Failed) devices_->ClosePairing();
    devices_->Start();
    devices_->LoadDevices();
}

} // namespace xsime::service
