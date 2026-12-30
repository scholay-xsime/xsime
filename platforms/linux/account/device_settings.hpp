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
    // Leaves alone what the user has changed since Values: that is newer, and HaveChanged tells of it.
    void Apply(const xsime::service::SettingValues& values) override;
    // Whether one of them is not what it was when this, or one of the others, was called last.
    bool HaveChanged();
private:
    // A pair of languages that another device chose and this one cannot translate. It is kept, and
    // given back as it is, for as long as the user chooses nothing else here.
    struct Foreign { std::string pair, source, target; };
    std::optional<Foreign> ReadForeign() const;
    xsime::service::SettingValues Read() const { return Read(store_.Load(), ReadForeign()); }
    static xsime::service::SettingValues Read(const runtime::Json& configuration, const std::optional<Foreign>& foreign);

    runtime::ConfigurationStore store_;
    runtime::PrivateDirectory folder_;
    std::mutex mutex_;
    // What the last look found, and what the sync that is under way has started from.
    std::optional<xsime::service::SettingValues> known_, started_from_;
};
} // namespace rimes::account
