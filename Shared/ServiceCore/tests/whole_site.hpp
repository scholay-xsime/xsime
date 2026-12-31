#pragma once
#include "contract_site.hpp"

namespace xsime::service::testing {
inline const Json kMemberJson{{"plan", "member"}, {"until", nullptr}, {"entitlements", {"ai", "relay", "sync"}}};

/// One address with the account of a user behind it, and the devices of that account: `account`
/// deals with the tokens, and `devices` is shared by all who sign in to the same account.
class WholeSite final : public Transport {
  public:
    explicit WholeSite(std::shared_ptr<ContractSite> devices) : devices(std::move(devices)) {
        account.Set([](auto& s) { s.membership = kMemberJson; });
    }
    FakeSite account;
    const std::shared_ptr<ContractSite> devices;

    void Stream(const HttpRequest& request, const std::function<bool(int)>& status, const std::function<bool(std::string_view)>& data, const CancelToken& cancel) override {
        const auto path = Url::Parse(request.url)->path;
        const auto starts = [&](const char* prefix) { return path.rfind(prefix, 0) == 0; };
        if (!starts("/api/account/device") && !starts("/api/account/events") && !starts("/api/relay/") && !starts("/api/storage/")) {
            // Another sign-in is another connection to the devices' service, whatever it was before.
            if (request.body.find("authorization_code") != std::string::npos) {
                const std::lock_guard<std::mutex> lock(mutex_);
                token_ = "sign-in-" + Base64Encode(TheCrypto().Random(9));
                devices->Admit(token_);
            }
            return account.Stream(request, status, data, cancel);
        }
        HttpRequest inner = request;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            for (auto& [name, value] : inner.headers)
                if (name == "Authorization") value = !ended_ && value == "Bearer " + account.access() ? "Bearer " + token_ : "Bearer nobody";
        }
        devices->Stream(inner, status, data, cancel);
    }
    /// The service ends the sign-in: this device was taken off the list.
    void End() {
        account.RemoveDevice();
        const std::lock_guard<std::mutex> lock(mutex_);
        ended_ = true;
    }

  private:
    std::mutex mutex_;
    std::string token_;
    bool ended_ = false;
};

} // namespace xsime::service::testing
