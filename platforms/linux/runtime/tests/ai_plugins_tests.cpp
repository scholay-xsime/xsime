#include "ai_plugins.hpp"
#include <cstdlib>
#include <filesystem>
#include <iostream>
using namespace rimes;
using namespace rimes::runtime;
void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
RequestConfiguration Settings(const char* connector) {
    RequestConfiguration value;
    value.revision = "fixture"; value.connector = connector;
    value.plugin = {{"connector", connector}, {"citationStyle", "apa7"}};
    value.secrets = {{"minicodAPIKey", "sk-" + std::string(64, 'a')}};
    return value;
}
struct Seen {
    std::vector<PluginAnswer> updates;
    PluginReceive Receive() { return [this](PluginAnswer answer) { updates.push_back(std::move(answer)); }; }
    const PluginAnswer& Last() const {
        int finished = 0;
        for (const auto& update : updates) finished += update.finished;
        Check(finished == 1 && updates.back().finished, "not exactly one end");
        return updates.back();
    }
};
AskConnector Answers(std::vector<ConnectorUpdate> answers, std::vector<std::string>* prompts) {
    auto left = std::make_shared<std::vector<ConnectorUpdate>>(std::move(answers));
    return [left, prompts](ConnectorRequest request, std::atomic<bool>&, const ConnectorReceive& receive) {
        Check(request.body.empty() && !left->empty(), "unexpected question");
        prompts->push_back(request.prompt);
        receive({"half an ans", false, true, "正在思考", {}});
        auto answer = left->front(); left->erase(left->begin());
        receive(answer);
    };
}
ConnectorUpdate Blocks(std::vector<std::string> blocks) { return {"", true, true, "", std::move(blocks)}; }
int main() {
    char pattern[] = "/tmp/xsime-ai-plugins-XXXXXX";
    const std::filesystem::path root = mkdtemp(pattern);
    setenv("XDG_DATA_HOME", root.c_str(), 1);
    try {
        std::atomic<bool> stop{false};
        std::vector<std::string> prompts;
        {
            Seen seen;
            RunWriter(latex::Kind::Latex, "二次方程的求根公式", Settings("codex-cli"), stop, seen.Receive(),
                      Answers({Blocks({"x = \\frac{-b}{2a}"})}, &prompts));
            Check(seen.Last().success && seen.Last().text == "x = \\frac{-b}{2a}", "formula changed");
            Check(prompts.size() == 1 && prompts[0].find("二次方程的求根公式") != std::string::npos, "source missing from the prompt");
            Check(seen.updates[0].message == "正在连接 ChatGPT" && seen.updates[1].message == "正在思考", "progress missing");
            for (const auto& update : seen.updates) Check(update.finished || update.text.empty(), "half an answer was shown");
        }
        {
            Seen refused, empty, failed;
            RunWriter(latex::Kind::Polisher, "原文", Settings("claude-code-cli"), stop, refused.Receive(),
                      Answers({Blocks({std::string(latex::kResultLimit + 1, 'a')})}, &prompts));
            Check(!refused.Last().success && refused.Last().message == "生成结果无效", "oversized answer accepted");
            RunWriter(latex::Kind::Polisher, "  ", Settings("claude-code-cli"), stop, empty.Receive(), Answers({}, &prompts));
            Check(!empty.Last().success && !empty.Last().message.empty(), "empty text was sent");
            RunWriter(latex::Kind::Polisher, "原文", Settings("openai-compatible"), stop, failed.Receive(),
                      Answers({{"", true, false, "API 鉴权失败，请检查密钥", {}}}, &prompts));
            Check(!failed.Last().success && failed.Last().message == "API 鉴权失败，请检查密钥", "reason of the failure lost");
        }
        const std::string found = R"({"success":true,"data":{"items":[{"id":"p1","source":"s","title":"Sleep and memory",)"
            R"("abstract":"Sleep supports memory.","year":2020,"venue":"J. Sleep","doi":"10.1/x","authors":[{"name":"An Lin"}]}]}})";
        const AskConnector never = [](ConnectorRequest, std::atomic<bool>&, const ConnectorReceive&) { throw std::runtime_error("asked without need"); };
        {
            prompts.clear();
            Seen seen;
            int searches = 0;
            RunReference("睡眠帮助记忆", Settings("codex-cli"), stop, seen.Receive(),
                Answers({Blocks({"sleep memory consolidation"}), Blocks({"睡眠有助于记忆巩固[[1]]。"})}, &prompts),
                [&](const reference::HttpRequest& request, std::atomic<bool>&) {
                    ++searches;
                    Check(request.host == "www.minicod.com" && request.scheme == "https", "search goes elsewhere");
                    Check(request.body.find("sleep memory consolidation") != std::string::npos, "query missing");
                    return std::optional<SearchAnswer>({200, found});
                });
            Check(seen.Last().success && searches == 1 && prompts.size() == 2, "steps differ");
            Check(seen.Last().text.find("Sleep and memory") != std::string::npos && seen.Last().text.find("[[1]]") == std::string::npos, "citation not written");
            Check(seen.updates[0].message == "正在提取检索词" && seen.updates[1].message == "正在检索 Minicod 论文", "progress differs");
            for (const auto& prompt : prompts) Check(prompt.find("aaaaaaaa") == std::string::npos, "the key reached the AI");
        }
        {
            Seen no_key, no_network, refused, cancelled;
            auto settings = Settings("codex-cli"); settings.secrets.clear();
            RunReference("观点", settings, stop, no_key.Receive(), never);
            Check(!no_key.Last().success && no_key.Last().message == reference::Message(reference::Error::MissingKey), "missing key not named");
            RunReference("观点", Settings("codex-cli"), stop, no_network.Receive(), Answers({Blocks({"query"})}, &prompts),
                         [](const auto&, auto&) { return std::optional<SearchAnswer>(); });
            Check(!no_network.Last().success && no_network.Last().message == reference::Message(reference::Error::ServiceUnavailable), "network failure not named");
            RunReference("观点", Settings("codex-cli"), stop, refused.Receive(), Answers({Blocks({"query"}), Blocks({"没有来源[[7]]。"})}, &prompts),
                         [&](const auto&, auto&) { return std::optional<SearchAnswer>({200, found}); });
            Check(!refused.Last().success, "invented citation accepted");
            RunReference("观点", Settings("codex-cli"), stop, cancelled.Receive(), Answers({Blocks({"query"})}, &prompts),
                         [&](const auto&, auto& flag) { flag.store(true); return std::optional<SearchAnswer>({200, found}); });
            Check(!cancelled.Last().success && cancelled.Last().text.empty(), "cancelled search went on");
        }
        {
            std::vector<StreamAnswer> seen;
            const StreamReceive receive = [&](StreamAnswer answer) { seen.push_back(std::move(answer)); };
            auto api = Settings("openai-compatible"); api.provider = {{"model", "fixture"}};
            stop.store(false);
            RunStreamInput("PROMPT", 3, api, stop, receive, [](ConnectorRequest request, std::atomic<bool>&, const ConnectorReceive& answer) {
                Check(request.body.find("PROMPT") != std::string::npos && request.body.find("fixture") != std::string::npos, "own request body missing");
                answer({R"({"blocks":[{"text":"你好","title":null})", false, true, "", {}});
                answer({R"({"blocks":[{"text":"你好","title":null},{"te)", false, true, "", {}});
                answer({R"({"blocks":[{"text":"你好","title":null},{"text":"拟好","title":null}]})", true, true, "", {"你好", "拟好"}});
            });
            Check(seen.size() == 2 && seen[0].readings.size() == 1 && !seen[0].finished && seen[1].finished && seen[1].success &&
                  seen[1].readings.size() == 2 && seen[1].readings[1].text == "拟好", "readings of the AI API differ");
            seen.clear();
            RunStreamInput("PROMPT", 3, Settings("codex-cli"), stop, receive, Answers({Blocks({"你好", "拟好"})}, &prompts));
            Check(prompts.back() == "PROMPT" && seen.size() == 2 && seen[0].message == "正在思考" && seen[0].readings.empty() &&
                  seen[1].readings.size() == 2, "readings of ChatGPT differ");
            seen.clear();
            RunStreamInput("PROMPT", 3, api, stop, receive, [](ConnectorRequest, std::atomic<bool>&, const ConnectorReceive& answer) {
                answer({"no readings at all {", true, true, "", {"x"}});
            });
            Check(seen.size() == 1 && seen[0].finished && !seen[0].success && !seen[0].message.empty(), "broken answer accepted");
            seen.clear(); api.provider = Json::object();
            RunStreamInput("PROMPT", 3, api, stop, receive, never);
            Check(seen.size() == 1 && !seen[0].success, "missing model accepted");
        }
        std::cout << "AI plug-ins: whole answers, progress, refusals, citations, key and cancellation passed\n";
    } catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << '\n';
        std::filesystem::remove_all(root); return 1;
    }
    std::filesystem::remove_all(root);
}
