#pragma once
#include "claude_channel.hpp"
#include "codex_channel.hpp"
#include "configuration.hpp"
#include "desktop.hpp"
#include "lexicon_task.hpp"
#include <memory>

namespace rimes::desktop {
namespace lx = rimes::lexicon;

// The preferences of 词库学习 in their usual place, read again for every use:
// another window or another process may have changed them.
class LexiconPreferences {
public:
    explicit LexiconPreferences(std::filesystem::path root) : store_(std::move(root)) {}
    Json Load() const { return store_.Plugin(lx::kPluginID); }
    lx::ScoringPreferences Scoring() const;
    std::string Color(const char* name) const; // of the theme in use
    void Set(const std::string& name, const Json& value);
    std::function<void()> changed; // after a save
private:
    runtime::ConfigurationStore store_;
};

// The AI connector that would receive the words.
struct LexiconConnector {
    std::string id, model;
    lx::text::Service service;
    std::string unavailable; // why it cannot be asked now; empty: it can
};
using LexiconAnswer = std::function<void(std::string text, std::string error)>; // on any thread

// What the pages need from the desktop. Tests put their own in place.
struct LexiconHost {
    explicit LexiconHost(std::filesystem::path data_root);
    ~LexiconHost();
    std::filesystem::path root;
    LexiconPreferences preferences;
    bool rendering = false;
    std::function<bool(const std::string& plugin)> enabled = [](const std::string&) { return true; };
    std::function<bool(GtkWindow*, const std::string& title, const std::string& detail, const std::string& action)> confirm;
    std::function<void(GtkWindow*, const std::string& title, const std::string& detail)> alert;
    // Runs one request in the input method; `source` is imported from,
    // `destination` exported to. The answer comes on the GTK thread.
    std::function<void(lx::Request, std::string source, std::string destination, std::function<void(Json)>)> run;
    std::function<LexiconConnector()> connector;
    std::function<void(const LexiconConnector&, std::string prompt, std::shared_ptr<std::atomic<bool>> cancelled, LexiconAnswer)> ask;
    std::function<void(const std::string& title, const std::string& body)> notify;
private:
    LexiconConnector Connector() const;
    void Ask(const LexiconConnector& connector, std::string prompt, std::shared_ptr<std::atomic<bool>> cancelled, LexiconAnswer receive);
    GCancellable* cancel_ = g_cancellable_new();
    runtime::CodexWorker codex_;
    runtime::ClaudeWorker claude_;
    runtime::BackgroundJobs api_;
};
// Asks the input method and waits; throws when it does not answer.
Json LexiconCall(const std::string& command, GCancellable* cancel = nullptr);
// The file part of one request, off the GTK thread: `call` asks the input method.
Json LexiconRun(const lx::Storage& storage, const lx::Request& request, const std::string& source, const std::string& destination,
                const std::function<Json(const std::string& command)>& call);
} // namespace rimes::desktop
