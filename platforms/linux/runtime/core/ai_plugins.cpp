#include "ai_plugins.hpp"
#include "built_in_ai.hpp"
#include <curl/curl.h>
#include <memory>
namespace rimes::runtime {
namespace {
struct Outcome {
    bool success = false;
    std::string message;
    std::vector<std::string> blocks;
};
// While it runs only what the connector says about itself is shown: half an
// answer is not a formula, and not a citation either.
Outcome Ask(const RequestConfiguration& configuration, std::string prompt, std::atomic<bool>& cancelled,
            const PluginReceive& receive, const AskConnector& ask) {
    Outcome outcome{false, AIErrorMessage(AIError::Incomplete), {}};
    ConnectorRequest request;
    request.configuration = configuration;
    request.prompt = std::move(prompt);
    ask(std::move(request), cancelled, [&](ConnectorUpdate update) {
        if (update.finished) outcome = {update.success, std::move(update.message), std::move(update.blocks)};
        else if (!update.message.empty()) receive({"", false, true, std::move(update.message)});
    });
    return outcome;
}
}
void RunWriter(latex::Kind kind, std::string text, RequestConfiguration configuration, std::atomic<bool>& cancelled,
               const PluginReceive& receive, const AskConnector& ask) {
    latex::Input input;
    input.kind = kind; input.text = text;
    if (!latex::CanGenerate(input)) { receive({"", true, false, latex::Status(input)}); return; }
    receive({"", false, true, latex::text::Connecting(ConnectorName(configuration))});
    auto outcome = Ask(configuration, latex::Prompt(latex::Instruction(kind, latex::Mode::NaturalLanguage), text),
                       cancelled, receive, ask);
    if (!outcome.success) { receive({"", true, false, std::move(outcome.message)}); return; }
    try { receive({latex::CleanAnswer(outcome.blocks), true, true, ""}); }
    catch (const latex::Failure& failure) { receive({"", true, false, failure.what()}); }
}
void RunReference(std::string text, RequestConfiguration configuration, std::atomic<bool>& cancelled,
                  const PluginReceive& receive, const AskConnector& ask, const SendSearch& send) {
    reference::Job job;
    auto next = job.Start(std::move(text), configuration.secrets["minicodAPIKey"],
                          reference::ParseStyle(configuration.plugin.value("citationStyle", "")));
    configuration.secrets.clear();
    while (next && !cancelled.load()) {
        receive({"", false, true, job.Status(false, true)});
        const auto ticket = next->ticket;
        if (next->request) {
            const auto answer = send(*next->request, cancelled);
            if (answer) next = job.SearchDone(ticket, answer->status, answer->body);
            else { job.SearchFailed(ticket); next.reset(); }
            continue;
        }
        auto outcome = Ask(configuration, std::move(next->prompt), cancelled, [](const PluginAnswer&) {}, ask);
        if (outcome.success) next = job.Answer(ticket, outcome.blocks);
        else { job.AnswerFailed(ticket, std::move(outcome.message)); next.reset(); }
    }
    if (cancelled.load()) receive({"", true, false, AIErrorMessage(AIError::Cancelled)});
    else if (job.Result()) receive({job.Result()->Combined(), true, true, ""});
    else receive({"", true, false, job.State() == reference::Phase::Failed ? job.Status(false, true) : "观点为空或过长"});
}
void RunStreamInput(std::string prompt, std::size_t maximum, RequestConfiguration configuration, std::atomic<bool>& cancelled,
                    const StreamReceive& receive, const AskConnector& ask) {
    ConnectorRequest request;
    const bool api = configuration.connector == "openai-compatible";
    if (api && IsBuiltInAI(configuration.provider)) { receive({{}, true, false, kNotWhileTyping}); return; }
    try {
        if (api) request.body = stream::RequestBody(configuration.provider.at("model").get<std::string>(), prompt, maximum);
    } catch (const std::exception&) { receive({{}, true, false, AIErrorMessage(AIError::Configuration)}); return; }
    request.prompt = std::move(prompt);
    request.configuration = std::move(configuration);
    std::size_t shown = 0;
    ask(std::move(request), cancelled, [&](ConnectorUpdate update) {
        StreamAnswer answer;
        answer.finished = update.finished; answer.success = update.success; answer.message = std::move(update.message);
        try {
            if (update.finished && update.success) {
                if (api) answer.readings = stream::DecodeReadings(update.text, maximum);
                else for (auto& block : update.blocks) answer.readings.push_back({static_cast<int>(answer.readings.size()), std::move(block)});
            } else if (!update.finished && api) {
                auto partial = stream::PartialReadings(update.text, maximum);
                for (; shown < partial.size(); ++shown) answer.readings.push_back(std::move(partial[shown]));
            }
        } catch (const stream::Failure& failure) {
            if (!update.finished) return; // the end decides
            answer = {{}, true, false, stream::ErrorText(failure.code)};
        }
        if (answer.finished || !answer.readings.empty() || !answer.message.empty()) receive(std::move(answer));
    });
}
std::optional<SearchAnswer> SendSearchRequest(const reference::HttpRequest& request, std::atomic<bool>& cancelled) {
    struct Body { std::string bytes; std::size_t limit; bool complete = true; } body{{}, request.maximum_response};
    static const auto initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(initialized == CURLE_OK ? curl_easy_init() : nullptr, curl_easy_cleanup);
    std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(nullptr, curl_slist_free_all);
    if (!curl) return std::nullopt;
    auto add = [&](const std::string& line) {
        auto* next = curl_slist_append(headers.get(), line.c_str());
        if (!next) throw std::bad_alloc();
        (void)headers.release(); headers.reset(next);
    };
    for (const auto& [name, value] : request.headers) add(name + ": " + value);
    add("Cache-Control: no-store"); add("Expect:");
    const auto url = request.URL();
    const auto set = [&](auto option, auto value) { curl_easy_setopt(curl.get(), option, value); };
    set(CURLOPT_URL, url.c_str());
    set(CURLOPT_HTTPHEADER, headers.get());
    set(CURLOPT_CUSTOMREQUEST, request.method.c_str());
    set(CURLOPT_POSTFIELDS, request.body.data());
    set(CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(request.body.size()));
    set(CURLOPT_PROTOCOLS_STR, "https");
    set(CURLOPT_FOLLOWLOCATION, 0L);
    set(CURLOPT_SSL_VERIFYPEER, 1L);
    set(CURLOPT_SSL_VERIFYHOST, 2L);
    set(CURLOPT_NOSIGNAL, 1L);
    set(CURLOPT_TIMEOUT, static_cast<long>(request.timeout_seconds));
    set(CURLOPT_CONNECTTIMEOUT_MS, 10000L);
    set(CURLOPT_WRITEDATA, &body);
    set(CURLOPT_WRITEFUNCTION, +[](char* bytes, size_t size, size_t count, void* opaque) -> size_t {
        auto& target = *static_cast<Body*>(opaque);
        const auto room = target.limit + 1 - target.bytes.size();
        try { target.bytes.append(bytes, std::min(room, size * count)); } catch (...) { return 0; }
        if (target.bytes.size() <= target.limit) return size * count;
        target.complete = false; // one byte too many is enough to refuse it
        return 0;
    });
    set(CURLOPT_XFERINFODATA, &cancelled);
    set(CURLOPT_XFERINFOFUNCTION, +[](void* stop, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int {
        return static_cast<std::atomic<bool>*>(stop)->load() ? 1 : 0;
    });
    set(CURLOPT_NOPROGRESS, 0L);
    const auto result = curl_easy_perform(curl.get());
    long status = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
    if (cancelled.load() || (result != CURLE_OK && body.complete)) return std::nullopt;
    return SearchAnswer{static_cast<int>(status), std::move(body.bytes)};
}
void PluginWorker::Run(Work work, std::shared_ptr<std::atomic<bool>> cancelled, PluginReceive receive) {
    const auto stopped = [receive] { receive({"", true, false, AIErrorMessage(AIError::Cancelled)}); };
    if (!cancelled || cancelled->load()) { stopped(); return; }
    auto job = [work = std::move(work), cancelled, receive] {
        try { work(*cancelled, receive); }
        catch (...) { receive({"", true, false, "生成失败，原文已保留"}); }
    };
    if (!jobs_.Run(cancelled, std::move(job), stopped))
        receive({"", true, false, AIErrorMessage(AIError::Busy)});
}
} // namespace rimes::runtime
