#pragma once
#include "ai_api.hpp"
namespace rimes::runtime {
// One question to the connector a plug-in uses: the AI API, ChatGPT or Claude.
// The settings and the key were frozen when the request began.
struct ConnectorRequest {
    RequestConfiguration configuration;
    std::string prompt; // complete; nothing is added to it
    // AI API only: the whole request body, for a plug-in with its own answer
    // format. The answer then comes back as it was written, also while it grows.
    std::string body;
    std::filesystem::path root = UserRoot(), executable; // tests replace the CLI
    std::chrono::milliseconds timeout{120000};
};
struct ConnectorUpdate {
    std::string text;
    bool finished = false, success = false;
    std::string message; // words for the person: progress, or why it failed
    std::vector<std::string> blocks;
};
using ConnectorReceive = std::function<void(ConnectorUpdate)>;
const char* ConnectorName(const std::string& connector);
// The same, with 犀术AI in place of "AI API" where that is who answers.
const char* ConnectorName(const RequestConfiguration& configuration);
// Off the Fcitx event loop. Exactly one finished update.
void RunConnector(ConnectorRequest request, std::atomic<bool>& cancelled, const ConnectorReceive& receive);
} // namespace rimes::runtime
