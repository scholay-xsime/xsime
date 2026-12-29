#pragma once
// 犀术AI, the AI of the signed-in account, as one entry in the Provider list: it has no
// key, and its requests go through rimes-account. The rules are those of the Mac app
// (MacBuiltInAI and MacAccount.updateProviders).
#include "configuration.hpp"
#include <optional>
namespace rimes::runtime {
inline constexpr char kBuiltInAI[] = "58494d450a1a4b1d8e00000000000001"; // BuiltInAI.providerID of the Mac
inline constexpr char kBuiltInAIName[] = "犀术AI";

inline bool IsBuiltInAI(const Json& provider) { return provider.is_object() && provider.value("id", "") == kBuiltInAI; }
bool IsBuiltInAIRoute(const Json& route); // one of ProviderRoute
// Whether a request to the "AI API" is one to 犀术AI.
inline bool AsksBuiltInAI(const Json& configuration) { return configuration.at("activeProvider") == kBuiltInAI; }
// The choices with 犀术AI in place of "AI API" while that is who answers.
std::vector<Field> PluginFields(std::string_view id, const Json& configuration);

// Brings the list in line with what the service offers: `base_url`, or nothing when it offers no
// AI or nobody is signed in. An entry that is new is used at once, also by the plug-ins for which
// nobody chose whom they ask, unless the user has another text AI: a Provider, a connector chosen
// before, or ChatGPT (`has_other`). When it goes, what was in use before is in use again.
void SyncBuiltInAI(ConfigurationStore& store, const std::optional<std::string>& base_url, bool has_other);
// The user wants it: every text plug-in of the Buffer asks it.
void UseBuiltInAI(Json& configuration);

enum class BuiltInAIUse { NoPlugin, Unused, Used };
// What the Buffer does with it. `enabled` says whether a plug-in is there and switched on.
BuiltInAIUse UseOfBuiltInAI(const Json& configuration, const std::function<bool(const std::string& plugin)>& enabled);

// For ConfigurationStore, which keeps beside the settings what was in use before 犀术AI:
// {"connector", "provider", "plugins": {id: connector, or null for one nobody chose}}.
const char* ConnectorField(std::string_view plugin); // where a plug-in keeps whom it asks, or nullptr
Json BeforeBuiltInAI(const Json& current, const Json& next, Json before); // null while it is not in use
// The Provider for 意识流输入, which does not ask 犀术AI: the user's own, or "".
std::string OwnProvider(const Json& configuration, const Json& before);
} // namespace rimes::runtime
