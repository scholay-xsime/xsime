#include "connector.hpp"
#include "built_in_ai.hpp"
#include "claude_channel.hpp"
#include "codex_channel.hpp"
namespace rimes::runtime {
namespace {
// Both channels want the person's text and take a prepared prompt instead of it.
constexpr char kPrepared[] = "prepared";
}
const char* ConnectorName(const std::string& connector) {
    return connector == "codex-cli" ? "ChatGPT" : connector == "claude-code-cli" ? "Claude" : "AI API";
}
const char* ConnectorName(const RequestConfiguration& configuration) {
    return configuration.connector == "openai-compatible" && IsBuiltInAI(configuration.provider) ? kBuiltInAIName : ConnectorName(configuration.connector);
}
void RunConnector(ConnectorRequest request, std::atomic<bool>& cancelled, const ConnectorReceive& receive) {
    auto& configuration = request.configuration;
    if (configuration.connector == "codex-cli") {
        CodexRequest operation;
        operation.mode = CodexMode::Text;
        operation.text = kPrepared; operation.prepared_prompt = std::move(request.prompt);
        operation.model = configuration.connector_plugin.at("model");
        operation.effort = configuration.connector_plugin.at("effort");
        operation.root = request.root; operation.executable = request.executable; operation.timeout = request.timeout;
        RunCodex(std::move(operation), cancelled, [&](CodexEvent event) {
            receive({std::move(event.text), event.finished, event.error == CodexError::None,
                     event.error == CodexError::None ? "" : CodexErrorMessage(event.error), std::move(event.blocks)});
        });
    } else if (configuration.connector == "claude-code-cli") {
        ClaudeRequest operation;
        operation.mode = ClaudeMode::Text;
        operation.text = kPrepared; operation.prepared_prompt = std::move(request.prompt);
        operation.model = configuration.connector_plugin.at("model");
        operation.effort = configuration.connector_plugin.at("effort");
        operation.root = request.root; operation.executable = request.executable; operation.timeout = request.timeout;
        RunClaude(std::move(operation), cancelled, [&](ClaudeEvent event) {
            receive({std::move(event.text), event.finished, event.error == ClaudeError::None,
                     event.error != ClaudeError::None ? ClaudeErrorMessage(event.error) : event.finished ? "" : std::move(event.activity),
                     std::move(event.blocks)});
        });
    } else {
        RunAIRequest({}, std::move(configuration), cancelled, [&](AIUpdate update) {
            auto message = AIMessage(update);
            receive({std::move(update.text), update.finished, update.error == AIError::None, std::move(message), std::move(update.blocks)});
        }, request.timeout, std::move(request.prompt), std::move(request.body));
    }
}
} // namespace rimes::runtime
