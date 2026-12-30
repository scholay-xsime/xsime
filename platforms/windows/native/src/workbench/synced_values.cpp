#include "synced_values.hpp"

#include <optional>
#include <stdexcept>
#include <thread>

#include "translation_languages.hpp"

namespace rimes::windows::workbench {
namespace {
namespace names = xsime::service::synced_settings;
using xsime::service::SettingValue;
using xsime::service::SettingValues;

std::string Scope(const std::string& scheme) { return "builtin:" + scheme; }

// The code all devices use for a language. Nothing for a name the user made up for an AI.
std::string Code(const std::string& language) {
  // One that another device chose, like en-GB, is not changed for all of them by passing through here.
  if (IsLanguageCode(language)) return language;
  const auto id = TranslationLanguageID(language);
  if (id == "zh") return "zh-Hans";
  if (id == "zh-hant") return "zh-Hant";
  for (const auto& known : kTranslationLanguages) if (id == known.id) return id;
  return {};
}
// The name this app has for it, so that the menus show it as chosen.
std::string Name(const std::string& code) {
  for (const auto& known : kTranslationLanguages) if (Code(known.name) == code) return known.name;
  return code;
}
}  // namespace

SettingValues SyncedValues(const Settings& settings) {
  SettingValues values;
  for (const auto& scheme : names::WubiSchemes()) {
    const auto scope = settings.input_options.find(Scope(scheme));
    for (const auto& option : names::WubiOptions()) {
      auto& value = values[names::Habit(scheme, option)];
      if (scope == settings.input_options.end() || !scope->is_object()) continue;
      const auto stored = scope->find(option);
      if (stored != scope->end() && stored->is_boolean()) value = SettingValue::Flag(stored->get<bool>());
    }
  }
  const auto source = Code(settings.source_language), target = Code(settings.target_language);
  if (!source.empty() && !target.empty())
    if (const auto languages = names::Languages(source, target); names::Accepts(languages, names::kTranslationLanguages))
      values[names::kTranslationLanguages] = languages;
  values[names::kSpeakTranslation] = SettingValue::Flag(settings.translation_speech);
  return values;
}

void AdoptSynced(const SettingValues& values, Settings* settings) {
  for (const auto& scheme : names::WubiSchemes())
    for (const auto& option : names::WubiOptions()) {
      const auto found = values.find(names::Habit(scheme, option));
      if (found == values.end()) continue;
      const auto scope = Scope(scheme);
      if (!found->second.is_standard()) {
        if (!settings->input_options.contains(scope)) settings->input_options[scope] = core::Json::object();
        settings->input_options[scope][option] = found->second.flag();
      } else if (settings->input_options.contains(scope)) {
        settings->input_options[scope].erase(option);
      }
    }
  if (const auto found = values.find(names::kTranslationLanguages); found != values.end())
    if (const auto languages = names::Languages(found->second)) {
      settings->source_language = Name(languages->first);
      settings->target_language = Name(languages->second);
    }
  if (const auto found = values.find(names::kSpeakTranslation); found != values.end()) settings->translation_speech = found->second.flag();
}

SyncedSettings::SyncedSettings(Runtime& runtime, std::chrono::milliseconds patience) : runtime_(runtime), patience_(patience) {
  if (const auto stored = runtime_.StoredSettings()) seen_ = given_ = SyncedValues(*stored);
}

SettingValues SyncedSettings::Values() {
  const auto stored = runtime_.StoredSettings();
  // Settings that cannot be read are not settings nobody chose.
  if (!stored) throw std::runtime_error("The settings cannot be read");
  auto values = SyncedValues(*stored);
  std::lock_guard lock(mutex_);
  given_ = values;
  return values;
}

void SyncedSettings::Apply(const SettingValues& values) {
  const auto until = std::chrono::steady_clock::now() + patience_;
  const auto given = [this] { std::lock_guard lock(mutex_); return given_; }();
  const auto find = [](const SettingValues& all, const std::string& name) {
    const auto found = all.find(name);
    return found == all.end() ? std::optional<SettingValue>() : found->second;
  };
  while (!stopping_) {
    SettingValues taken, before, now;
    const auto result = runtime_.ChangeSettings([&](Settings& settings) {
      before = SyncedValues(settings);
      // What the user has chosen since these were asked for is newer. It goes out with the next sync.
      for (const auto& [name, value] : values)
        if (find(before, name) == find(given, name)) taken.emplace(name, value);
      AdoptSynced(taken, &settings);
      now = SyncedValues(settings);
    });
    if (result == Runtime::SettingsChange::kDone) {
      // Going back to what was there, after waiting in vain, leaves the others waiting.
      if (now != before) refused_ = false;
      std::lock_guard lock(mutex_);
      for (const auto& [name, value] : taken)
        if (const auto found = now.find(name); found != now.end()) seen_[name] = given_[name] = found->second;
      return;
    }
    if (result == Runtime::SettingsChange::kRefused) break;
    if (std::chrono::steady_clock::now() >= until) { refused_ = true; break; }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  throw std::runtime_error("The settings cannot be changed now");
}

bool SyncedSettings::Changed() {
  const auto stored = runtime_.StoredSettings();
  if (!stored) return false;
  auto values = SyncedValues(*stored);
  {
    std::lock_guard lock(mutex_);
    if (values != seen_) { seen_ = std::move(values); return true; }
  }
  return refused_ && runtime_.CanChangeSettings() && refused_.exchange(false);
}

void SyncedSettings::Stop() { stopping_ = true; }
}  // namespace rimes::windows::workbench
