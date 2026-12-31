#include "built_in_ai.hpp"
#include <algorithm>
namespace rimes::runtime {
namespace {
constexpr char kAPI[] = "openai-compatible";
constexpr const char* kWriters[] = {"builtin.polisher", "builtin.latex", "builtin.scholay"};
constexpr char kLexicon[] = "builtin.lexicon-review";

// Whom the plug-in was told to ask, or null.
Json Chosen(const Json& configuration, const std::string& id) {
    const auto& plugins = configuration.at("plugins");
    const auto plugin = plugins.find(id);
    return plugin == plugins.end() ? Json() : plugin->value(ConnectorField(id), Json());
}
void Choose(Json& configuration, const std::string& id) { configuration["plugins"][id][ConnectorField(id)] = kAPI; }
void Activate(Json& configuration) {
    configuration["activeConnector"] = kAPI;
    configuration["activeProvider"] = kBuiltInAI;
}
void Leave(Json& configuration, const Json& before) {
    configuration["activeConnector"] = before.value("connector", kAPI);
    configuration["activeProvider"] = OwnProvider(configuration, before);
    const auto plugins = before.value("plugins", Json::object());
    for (const auto& [id, connector] : plugins.items()) {
        if (!ConnectorField(id) || Chosen(configuration, id) != kAPI) continue;
        auto& plugin = configuration["plugins"][id];
        if (connector.is_null()) plugin.erase(ConnectorField(id));
        else plugin[ConnectorField(id)] = connector;
    }
}
}
bool IsBuiltInAIRoute(const Json& route) {
    if (!route.is_object()) return false;
    auto id = route.value("profileID", "");
    id.erase(std::remove(id.begin(), id.end(), '-'), id.end());
    return id == kBuiltInAI;
}
std::vector<Field> PluginFields(std::string_view id, const Json& configuration) {
    auto fields = PluginFields(id);
    if (id != "builtin.stream-input" && AsksBuiltInAI(configuration))
        for (auto& field : fields)
            for (auto& [value, title] : field.choices)
                if (value == kAPI) title = kBuiltInAIName;
    return fields;
}
const char* ConnectorField(std::string_view plugin) {
    if (plugin == kLexicon) return "scoringConnector";
    return std::find(std::begin(kWriters), std::end(kWriters), plugin) == std::end(kWriters) ? nullptr : "connector";
}
void UseBuiltInAI(Json& configuration) {
    Activate(configuration);
    for (const auto* id : kWriters) Choose(configuration, id);
}
BuiltInAIUse UseOfBuiltInAI(const Json& configuration, const std::function<bool(const std::string&)>& enabled) {
    const bool is_active = AsksBuiltInAI(configuration);
    auto use = BuiltInAIUse::NoPlugin;
    if (enabled("builtin.openai-compatible")) use = is_active ? BuiltInAIUse::Used : BuiltInAIUse::Unused;
    for (const auto* id : kWriters) {
        if (use == BuiltInAIUse::Used) break;
        if (enabled(id)) use = is_active && Chosen(configuration, id) == kAPI ? BuiltInAIUse::Used : BuiltInAIUse::Unused;
    }
    return use;
}
Json BeforeBuiltInAI(const Json& current, const Json& next, Json before) {
    if (!AsksBuiltInAI(next)) return nullptr;
    if (!AsksBuiltInAI(current) || !before.is_object())
        before = {{"connector", current.at("activeConnector")}, {"provider", AsksBuiltInAI(current) ? Json("") : current.at("activeProvider")},
                  {"plugins", Json::object()}};
    for (const std::string id : {kWriters[0], kWriters[1], kWriters[2], kLexicon}) {
        const auto was = Chosen(current, id), is = Chosen(next, id);
        if (is != kAPI) before["plugins"].erase(id);
        else if (was != is) before["plugins"][id] = was;
    }
    return before;
}
std::string OwnProvider(const Json& configuration, const Json& before) {
    const auto id = before.is_object() ? before.value("provider", "") : "";
    if (id.empty()) return "";
    std::string first;
    for (const auto& provider : configuration.at("providers")) {
        if (provider.at("id") == id) return id;
        if (first.empty() && !IsBuiltInAI(provider)) first = provider.at("id");
    }
    return first;
}
void SyncBuiltInAI(ConfigurationStore& store, const std::optional<std::string>& base_url, bool has_other) {
    for (int attempt = 0;; ++attempt) {
        const auto saved = store.Load();
        auto next = saved;
        auto& list = next["providers"];
        const auto found = std::find_if(list.begin(), list.end(), IsBuiltInAI);
        if (!base_url) {
            if (found == list.end()) return;
            list.erase(found);
            if (AsksBuiltInAI(next)) Leave(next, store.BeforeBuiltInAI());
        } else {
            const Json fields{{"name", kBuiltInAIName}, {"baseURL", *base_url}, {"documentationURL", ""}, {"model", "xsime-ai"}};
            if (found != list.end()) {
                found->update(fields);
            } else {
                auto entry = fields;
                entry["id"] = kBuiltInAI;
                list.push_back(std::move(entry));
            }
            if (!has_other) {
                if (next.at("activeProvider") == "" && next.at("activeConnector") == kAPI) Activate(next);
                if (AsksBuiltInAI(next))
                    for (const std::string id : {kWriters[0], kWriters[1], kWriters[2], kLexicon})
                        if (Chosen(next, id).is_null()) Choose(next, id);
            }
        }
        if (next == saved) return;
        try {
            (void)store.Save(next, saved.at("revision"));
            return;
        } catch (const std::exception&) {
            if (attempt == 4) throw; // the settings were saved in between
        }
    }
}
} // namespace rimes::runtime
