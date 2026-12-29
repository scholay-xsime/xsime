#pragma once
// 犀术AI, the AI of the signed-in account, as one entry in the Provider list: it has no
// key, and its requests go through rimes-account. The rules are those of the Mac app
// (MacBuiltInAI and MacAccount.updateProviders).
#include "configuration.hpp"
#include <optional>
namespace rimes::runtime {
inline constexpr char kBuiltInAI[] = "58494d450a1a4b1d8e00000000000001"; // BuiltInAI.providerID of the Mac
inline constexpr char kBuiltInAIName[] = "犀术AI";
// 意识流输入 sends what is typed by itself, and that does not go to 犀术AI.
inline constexpr char kNotWhileTyping[] = "意识流输入不能用犀术AI，请在设置里改用别的 AI";

inline bool IsBuiltInAI(const Json& provider) { return provider.is_object() && provider.value("id", "") == kBuiltInAI; }
// Whether a request to the "AI API" is one to 犀术AI.
inline bool AsksBuiltInAI(const Json& configuration) { return configuration.at("activeProvider") == kBuiltInAI; }
// The choices with 犀术AI in place of "AI API" while that is who answers.
std::vector<Field> PluginFields(std::string_view id, const Json& configuration);

// Brings the list in line with what the service offers: `base_url`, or nothing when it offers no
// AI or nobody is signed in. An entry that is new is used at once, unless the user has another
// text AI: a Provider, a connector chosen before, or ChatGPT (`has_other`).
void SyncBuiltInAI(ConfigurationStore& store, const std::optional<std::string>& base_url, bool has_other);
void UseBuiltInAI(Json& configuration);
} // namespace rimes::runtime
