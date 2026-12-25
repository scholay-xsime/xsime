#pragma once
#include "connector.hpp"
#include "latex_core.hpp"
#include "reference_core.hpp"
#include "stream_core.hpp"
namespace rimes::runtime {
// Polisher, LaTeX and Reference: one text in, one text out. They run off the
// Fcitx event loop; the rules are in OfficialPlugins/native/shared.
struct PluginAnswer {
    std::string text;
    bool finished = false, success = false;
    std::string message;
};
using PluginReceive = std::function<void(PluginAnswer)>;
using AskConnector = std::function<void(ConnectorRequest, std::atomic<bool>&, const ConnectorReceive&)>;
void RunWriter(latex::Kind kind, std::string text, RequestConfiguration configuration, std::atomic<bool>& cancelled,
               const PluginReceive& receive, const AskConnector& ask = RunConnector);

struct SearchAnswer { int status = 0; std::string body; };
using SendSearch = std::function<std::optional<SearchAnswer>(const reference::HttpRequest&, std::atomic<bool>&)>;
// Nothing when there was no complete HTTP answer. The key goes to the named
// host only: no redirect is followed and nothing is kept.
std::optional<SearchAnswer> SendSearchRequest(const reference::HttpRequest& request, std::atomic<bool>& cancelled);
void RunReference(std::string text, RequestConfiguration configuration, std::atomic<bool>& cancelled,
                  const PluginReceive& receive, const AskConnector& ask = RunConnector,
                  const SendSearch& send = SendSearchRequest);

// 意识流输入: complete readings of one line, also those that come in early.
struct StreamAnswer {
    std::vector<stream::Block> readings; // new since the last answer; all of them at the end
    bool finished = false, success = false;
    std::string message;
};
using StreamReceive = std::function<void(StreamAnswer)>;
void RunStreamInput(std::string prompt, std::size_t maximum, RequestConfiguration configuration, std::atomic<bool>& cancelled,
                    const StreamReceive& receive, const AskConnector& ask = RunConnector);

// The work of these plug-ins, at most four at a time.
class PluginWorker {
public:
    ~PluginWorker() { jobs_.Shutdown(); }
    using Work = std::function<void(std::atomic<bool>&, const PluginReceive&)>;
    void Run(Work work, std::shared_ptr<std::atomic<bool>> cancelled, PluginReceive receive);
    void CancelAll() { jobs_.CancelAll(); }
private:
    BackgroundJobs jobs_;
};
} // namespace rimes::runtime
