#include "device_settings.hpp"

namespace rimes::account {
using namespace xsime::service;
using runtime::Json;
namespace {
constexpr char kTranslation[] = "builtin.apple-translation";
constexpr char kForeign[] = "translation-languages.json";
bool IsOurs(const std::string& language) { return language == "zh-Hans" || language == "en"; }
Json Translation(const Json& configuration) {
    return runtime::ConfigurationStore::NormalizePlugin(kTranslation, configuration.at("plugins").value(kTranslation, Json::object()));
}
}

DeviceSettings::DeviceSettings(const std::filesystem::path& root) : store_(root / "configuration"), folder_(root / "service") {}

std::optional<DeviceSettings::Foreign> DeviceSettings::ReadForeign() const {
    const auto bytes = folder_.Read(kForeign, 4096);
    if (!bytes) return std::nullopt;
    const auto json = Json::parse(*bytes, nullptr, false);
    if (!json.is_object()) return std::nullopt;
    for (const char* name : {"pair", "source", "target"})
        if (!json.contains(name) || !json[name].is_string()) return std::nullopt;
    Foreign foreign{json["pair"], json["source"], json["target"]};
    if (!synced_settings::Languages(SettingValue::Text(foreign.pair))) return std::nullopt;
    return foreign;
}

SettingValues DeviceSettings::Read(const Json& configuration, const std::optional<Foreign>& foreign) {
    SettingValues values;
    for (const auto& scheme : synced_settings::WubiSchemes()) {
        const auto chosen = configuration.at("inputOptions").value("builtin:" + scheme, Json::object());
        for (const auto& option : synced_settings::WubiOptions())
            values[synced_settings::Habit(scheme, option)] = chosen.contains(option) ? SettingValue::Flag(chosen.at(option).get<bool>()) : SettingValue::Standard();
    }
    const auto translation = Translation(configuration);
    const std::string source = translation.at("sourceLanguage"), target = translation.at("targetLanguage");
    if (foreign && foreign->source == source && foreign->target == target) values[synced_settings::kTranslationLanguages] = SettingValue::Text(foreign->pair);
    // 自动识别 is a choice of this platform. With two languages it can only mean the other one.
    else values[synced_settings::kTranslationLanguages] = synced_settings::Languages(source != "auto" ? source : target == "en" ? "zh-Hans" : "en", target);
    values[synced_settings::kSpeakTranslation] = SettingValue::Flag(translation.at("speech").get<bool>());
    return values;
}

SettingValues DeviceSettings::Values() {
    const std::lock_guard<std::mutex> lock(mutex_);
    known_ = started_from_ = Read();
    return *known_;
}

bool DeviceSettings::HaveChanged() {
    const std::lock_guard<std::mutex> lock(mutex_);
    auto now = Read();
    if (known_ == now) return false;
    known_ = std::move(now);
    return true;
}

void DeviceSettings::Apply(const SettingValues& wanted_values) {
    const std::lock_guard<std::mutex> lock(mutex_);
    for (int tries = 0;; ++tries) {
        const auto before = store_.Load();
        std::optional<Foreign> foreign = ReadForeign();
        auto values = wanted_values;
        if (started_from_)
            for (const auto& [name, value] : Read(before, foreign))
                if (const auto old = started_from_->find(name); old != started_from_->end() && old->second != value) values.erase(name);
        auto next = before;
        for (const auto& scheme : synced_settings::WubiSchemes())
            for (const auto& option : synced_settings::WubiOptions()) {
                const auto value = values.find(synced_settings::Habit(scheme, option));
                if (value == values.end()) continue;
                auto& chosen = next["inputOptions"]["builtin:" + scheme];
                if (!chosen.is_object()) chosen = Json::object();
                if (value->second.is_standard()) chosen.erase(option);
                else chosen[option] = value->second.flag();
                if (chosen.empty()) next["inputOptions"].erase("builtin:" + scheme);
            }
        auto translation = Translation(before);
        auto wanted = translation;
        if (const auto speak = values.find(synced_settings::kSpeakTranslation); speak != values.end()) wanted["speech"] = speak->second.flag();
        if (const auto languages = values.find(synced_settings::kTranslationLanguages); languages != values.end()) {
            const auto pair = synced_settings::Languages(languages->second).value_or(std::make_pair("zh-Hans", "en"));
            const std::string source = translation.at("sourceLanguage"), target = translation.at("targetLanguage");
            if (!IsOurs(pair.first) || !IsOurs(pair.second)) {
                foreign = Foreign{pair.first + ">" + pair.second, source, target};
            } else {
                foreign.reset();
                if (pair.second != target || (source != "auto" && pair.first != source)) {
                    wanted["sourceLanguage"] = pair.first;
                    wanted["targetLanguage"] = pair.second;
                }
            }
        }
        if (wanted != translation) next["plugins"][kTranslation] = wanted;
        if (next != before) {
            try {
                store_.Save(next, before.at("revision"));
            } catch (const std::exception&) {
                // Somebody saved something else in between: once more, on top of that.
                if (tries == 5 || store_.Load().at("revision") == before.at("revision")) throw;
                continue;
            }
        }
        // Before anything else can fail: with this it may be taken back.
        const auto now = Read(next, foreign);
        for (const auto& [name, value] : values)
            for (auto* noted : {&known_, &started_from_})
                if (*noted && now.count(name)) (**noted)[name] = now.at(name);
        if (foreign) folder_.Write(kForeign, Json{{"pair", foreign->pair}, {"source", foreign->source}, {"target", foreign->target}}.dump());
        else folder_.Remove(kForeign);
        return;
    }
}
} // namespace rimes::account
