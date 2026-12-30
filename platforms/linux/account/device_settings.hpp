#pragma once
// The settings of this computer that sync, in the form all platforms share.
#include "configuration.hpp"
#include "settings_sync.hpp"
#include <mutex>

namespace rimes::account {
class DeviceSettings final : public xsime::service::SyncedSettingsSource {
public:
    explicit DeviceSettings(const std::filesystem::path& root);
    // Both throw when the settings cannot be read or written now.
    xsime::service::SettingValues Values() override;
    void Apply(const xsime::service::SettingValues& values) override;
    // Whether one of them is not what it was when this, or one of the others, was called last.
    bool HaveChanged();
private:
    // A pair of languages that another device chose and this one cannot translate. It is kept, and
    // given back as it is, for as long as the user chooses nothing else here.
    struct Foreign { std::string pair, source, target; };
    std::optional<Foreign> ReadForeign() const;
    xsime::service::SettingValues Read() const;

    runtime::ConfigurationStore store_;
    runtime::PrivateDirectory folder_;
    std::mutex mutex_;
    std::optional<xsime::service::SettingValues> known_;
};
} // namespace rimes::account
