#include "built_in_ai.hpp"
#include <algorithm>
namespace rimes::runtime {
std::vector<Field> PluginFields(std::string_view id, const Json& configuration) {
    auto fields = PluginFields(id);
    if (id != "builtin.stream-input" && AsksBuiltInAI(configuration))
        for (auto& field : fields)
            for (auto& [value, title] : field.choices)
                if (value == "openai-compatible") title = kBuiltInAIName;
    return fields;
}
void UseBuiltInAI(Json& configuration) {
    configuration["activeConnector"] = "openai-compatible";
    configuration["activeProvider"] = kBuiltInAI;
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
            if (AsksBuiltInAI(next)) next["activeProvider"] = "";
        } else {
            const Json fields{{"name", kBuiltInAIName}, {"baseURL", *base_url}, {"documentationURL", ""}, {"model", "xsime-ai"}};
            if (found != list.end()) {
                found->update(fields);
            } else {
                auto entry = fields;
                entry["id"] = kBuiltInAI;
                list.push_back(std::move(entry));
            }
            if (!has_other && next.at("activeProvider") == "" && next.at("activeConnector") == "openai-compatible") UseBuiltInAI(next);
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
