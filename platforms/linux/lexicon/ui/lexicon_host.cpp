#include "lexicon_host.hpp"
#include "built_in_ai.hpp"
#include "lexicon_protocol.hpp"
#include "mailbox_store.hpp"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace rimes::desktop {
namespace {
constexpr char kUnreachable[] = "无法连接 XSIME。请启动 Fcitx5，并在输入法配置中添加 XSIME 后重试。";
struct Descriptor {
    int value = -1;
    ~Descriptor() { if (value >= 0) close(value); }
};
std::string ReadSource(const std::string& path) {
    struct stat entry{};
    if (lstat(path.c_str(), &entry) != 0) throw std::runtime_error("没有找到要导入的学习词库文件。");
    if (S_ISLNK(entry.st_mode)) throw std::runtime_error("为避免路径被替换，不能从符号链接导入学习词库。");
    Descriptor file{open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK)};
    if (file.value < 0 || fstat(file.value, &entry) != 0) throw std::runtime_error("没有找到要导入的学习词库文件。");
    if (!S_ISREG(entry.st_mode)) throw std::runtime_error("学习词库必须是普通文件。");
    if (static_cast<std::uint64_t>(entry.st_size) > lx::kTransferLimit) throw lx::Failure(lx::Error::TransferTooLarge);
    std::string text(static_cast<std::size_t>(entry.st_size), '\0');
    std::size_t at = 0;
    while (at < text.size()) {
        const auto count = read(file.value, text.data() + at, text.size() - at);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) throw std::runtime_error("没有找到要导入的学习词库文件。");
        at += static_cast<std::size_t>(count);
    }
    return text;
}
void CheckDestination(const std::string& path) {
    struct stat entry{};
    if (lstat(path.c_str(), &entry) != 0) return;
    if (S_ISLNK(entry.st_mode)) throw std::runtime_error("为避免覆盖错误位置，不能导出到符号链接。");
    if (!S_ISREG(entry.st_mode)) throw std::runtime_error("导出目标必须是普通文件。");
}
void WriteDestination(const std::string& path, const std::string& text) {
    CheckDestination(path);
    const std::filesystem::path target(path);
    auto pattern = (target.parent_path() / ".xsime-export-XXXXXX").string();
    Descriptor file{mkostemp(pattern.data(), O_CLOEXEC)}; // 0600: these are a person's own words
    if (file.value < 0) throw std::runtime_error("无法写入所选文件夹。");
    std::size_t at = 0;
    while (at < text.size()) {
        const auto count = write(file.value, text.data() + at, text.size() - at);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;
        at += static_cast<std::size_t>(count);
    }
    if (at != text.size() || fsync(file.value) != 0 || rename(pattern.c_str(), path.c_str()) != 0) {
        unlink(pattern.c_str());
        throw std::runtime_error("无法写入所选文件夹。");
    }
}
struct Work {
    lx::Request request;
    std::string source, destination;
    std::filesystem::path root;
    std::function<void(Json)> done;
};
} // namespace

Json LexiconCall(const std::string& command, GCancellable* cancel) {
    GError* error = nullptr;
    auto* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, cancel, &error);
    g_clear_error(&error);
    if (!bus) throw std::runtime_error(kUnreachable);
    auto* reply = g_dbus_connection_call_sync(bus, lx::kBusName, lx::kBusPath, lx::kBusInterface, "Command",
        g_variant_new("(s)", command.c_str()), G_VARIANT_TYPE("(s)"), G_DBUS_CALL_FLAGS_NO_AUTO_START,
        lx::kReplyTimeoutSeconds * 1000, cancel, &error);
    g_object_unref(bus);
    g_clear_error(&error);
    if (!reply) throw std::runtime_error(kUnreachable);
    const char* text = nullptr;
    g_variant_get(reply, "(&s)", &text);
    auto value = Json::parse(text ? text : "", nullptr, false);
    g_variant_unref(reply);
    if (!value.is_object() || !value.contains("ok") || !value.at("ok").is_boolean() || !value.contains("message") || !value.at("message").is_string())
        throw std::runtime_error(kUnreachable);
    return value;
}

lx::ScoringPreferences LexiconPreferences::Scoring() const {
    const auto fields = Load();
    lx::ScoringPreferences result;
    result.enabled = fields.at("scoringEnabled");
    result.model = fields.at("scoringModel");
    result.batch_size = fields.at("scoringBatchSize");
    result.round_limit = fields.at("scoringRoundLimit");
    result.exclude_digits = fields.at("scoringExcludesDigits");
    result.exclude_latin = fields.at("scoringExcludesLatin");
    result.exclude_long = fields.at("scoringExcludesLong");
    return result.Sanitized();
}
std::string LexiconPreferences::Color(const char* name) const {
    std::string theme = store_.Load().at("theme");
    if (theme == "liquidGlass") theme = "day";
    return Visuals().at("palettes").at(theme).at(name);
}
void LexiconPreferences::Set(const std::string& name, const Json& value) {
    auto config = store_.Load();
    auto fields = runtime::ConfigurationStore::NormalizePlugin(lx::kPluginID, config.at("plugins").value(lx::kPluginID, Json::object()));
    if (fields.at(name) == value) return;
    fields[name] = value;
    config["plugins"][lx::kPluginID] = runtime::ValidateFields(runtime::PluginFields(lx::kPluginID), fields);
    store_.Save(config, config.at("revision"));
    if (changed) changed();
}

Json LexiconRun(const lx::Storage& storage, const lx::Request& request, const std::string& source, const std::string& destination,
                const std::function<Json(const std::string& command)>& call) {
    Json value;
    try {
        if (!destination.empty()) CheckDestination(destination);
        if (!source.empty()) storage.Transfers().Write(request.id + lx::kImportName, ReadSource(source));
        request.Save(storage);
        value = call(Json{{"op", "run"}, {"request", request.id}}.dump());
        if (value.at("ok") && !destination.empty()) {
            const auto text = storage.Transfers().Read(request.id + lx::kExportName, lx::kTransferLimit);
            if (!text) throw lx::Failure(lx::Error::TransferExportFailed);
            WriteDestination(destination, *text);
        }
    } catch (const std::exception& error) { value = {{"ok", false}, {"message", error.what()}}; }
    storage.RemoveTransfers(request.id);
    return value;
}

LexiconHost::LexiconHost(std::filesystem::path data_root) : root(std::move(data_root)), preferences(root / "configuration") {
    confirm = [](GtkWindow* parent, const std::string& title, const std::string& detail, const std::string& action) {
        auto* dialog = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", title.c_str());
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", detail.c_str());
        gtk_dialog_add_buttons(GTK_DIALOG(dialog), "取消", GTK_RESPONSE_CANCEL, action.c_str(), GTK_RESPONSE_ACCEPT, nullptr);
        const bool accepted = gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT;
        gtk_widget_destroy(dialog);
        return accepted;
    };
    alert = [](GtkWindow* parent, const std::string& title, const std::string& detail) {
        auto* dialog = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE, "%s", title.c_str());
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", detail.c_str());
        gtk_dialog_add_button(GTK_DIALOG(dialog), "好", GTK_RESPONSE_ACCEPT);
        gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
    };
    run = [this](lx::Request request, std::string source, std::string destination, std::function<void(Json)> done) {
        auto* task = g_task_new(nullptr, cancel_, +[](GObject*, GAsyncResult* result, gpointer) {
            GError* error = nullptr;
            std::unique_ptr<Json> value(static_cast<Json*>(g_task_propagate_pointer(G_TASK(result), &error)));
            g_clear_error(&error);
            if (value) static_cast<Work*>(g_task_get_task_data(G_TASK(result)))->done(std::move(*value));
        }, nullptr);
        g_task_set_task_data(task, new Work{std::move(request), std::move(source), std::move(destination), root, std::move(done)},
                             +[](gpointer data) { delete static_cast<Work*>(data); });
        g_task_run_in_thread(task, +[](GTask* task, gpointer, gpointer data, GCancellable* cancel) {
            const auto* work = static_cast<Work*>(data);
            auto value = LexiconRun(lx::Storage(work->root), work->request, work->source, work->destination,
                                    [&](const std::string& command) { return LexiconCall(command, cancel); });
            g_task_return_pointer(task, new Json(std::move(value)), +[](gpointer value) { delete static_cast<Json*>(value); });
        });
        g_object_unref(task);
    };
    connector = [this] { return Connector(); };
    ask = [this](const LexiconConnector& connector, std::string prompt, std::shared_ptr<std::atomic<bool>> cancelled, LexiconAnswer receive) {
        Ask(connector, std::move(prompt), std::move(cancelled), std::move(receive));
    };
    notify = [this](const std::string& title, const std::string& body) {
        (void)mailbox::Store(root / "mailbox").Create({{"kind", "plugin"}, {"displayName", lx::text::kPluginName}, {"identifier", lx::kPluginID},
                                                       {"replyCapability", "localNotesOnly"}}, title, body);
    };
}
LexiconHost::~LexiconHost() {
    g_cancellable_cancel(cancel_);
    g_object_unref(cancel_);
    codex_.Shutdown();
    claude_.Shutdown();
    api_.Shutdown();
}

LexiconConnector LexiconHost::Connector() const {
    const auto fields = preferences.Load();
    LexiconConnector result;
    result.id = fields.at("scoringConnector");
    if (!enabled("builtin.mailbox.inbox")) result.service.notice_place.clear(); // nobody would see the notice
    if (result.id == "codex-cli") {
        result.model = fields.at("scoringModel");
        if (!enabled("builtin.codex-cli")) result.unavailable = "请先在连接器中启用 ChatGPT";
        else if (runtime::LocateCodex().empty()) result.unavailable = runtime::CodexErrorMessage(runtime::CodexError::Missing);
        else if (!runtime::HasCodexCredential(root)) result.unavailable = runtime::CodexErrorMessage(runtime::CodexError::LoginRequired);
    } else if (result.id == "claude-code-cli") {
        result.model = fields.at("scoringClaudeModel");
        result.service.name = "Claude";
        result.service.route = "经本机的 Claude CLI 发送给 Anthropic";
        if (!enabled("builtin.claude-code-cli")) result.unavailable = "请先在连接器中启用 Claude";
    } else {
        result.service.name = "AI API";
        bool is_built_in = false; // it needs no plug-in
        try {
            const auto provider = runtime::ConfigurationStore(root / "configuration").Freeze("builtin.openai-compatible").provider;
            if (!provider.empty()) {
                const std::string url = provider.at("baseURL");
                const auto start = url.find("://") == url.npos ? 0 : url.find("://") + 3;
                is_built_in = runtime::IsBuiltInAI(provider);
                result.model = provider.at(is_built_in ? "name" : "model");
                result.service.name = provider.at("name");
                result.service.route = "直接发送给 " + result.service.name +
                    (is_built_in ? "" : "（" + url.substr(start, url.find('/', start) - start) + "）");
            }
        } catch (const std::exception&) { result.model.clear(); }
        if (!is_built_in && !enabled("builtin.openai-compatible")) result.unavailable = "请先在连接器中启用 AI API";
        else if (result.model.empty()) result.unavailable = runtime::AIErrorMessage(runtime::AIError::Configuration);
    }
    return result;
}
void LexiconHost::Ask(const LexiconConnector& connector, std::string prompt, std::shared_ptr<std::atomic<bool>> cancelled, LexiconAnswer receive) {
    const auto joined = [](const std::vector<std::string>& blocks) {
        std::string text;
        for (const auto& block : blocks) text += block + "\n";
        return text;
    };
    if (connector.id == "codex-cli") {
        runtime::CodexRequest request;
        request.mode = runtime::CodexMode::Text;
        request.text = "学习词评分";
        request.prepared_prompt = std::move(prompt);
        request.model = connector.model;
        request.effort = "low";
        request.root = root;
        codex_.Run(std::move(request), std::move(cancelled), [receive, joined](runtime::CodexEvent event) {
            if (event.finished) receive(joined(event.blocks), runtime::CodexErrorMessage(event.error));
        });
    } else if (connector.id == "claude-code-cli") {
        runtime::ClaudeRequest request;
        request.mode = runtime::ClaudeMode::Text;
        request.text = "学习词评分";
        request.prepared_prompt = std::move(prompt);
        request.model = connector.model;
        request.effort = "low";
        request.root = root;
        claude_.Run(std::move(request), std::move(cancelled), [receive, joined](runtime::ClaudeEvent event) {
            if (event.finished) receive(joined(event.blocks), runtime::ClaudeErrorMessage(event.error));
        });
    } else {
        auto configuration = runtime::ConfigurationStore(root / "configuration").Freeze("builtin.openai-compatible");
        const auto refused = [receive] { receive("", runtime::AIErrorMessage(runtime::AIError::Cancelled)); };
        if (!api_.Run(cancelled, [=] {
                runtime::RunAIRequest("学习词评分", configuration, *cancelled, [&](runtime::AIUpdate update) {
                    if (update.finished) receive(joined(update.blocks), runtime::AIMessage(update));
                }, std::chrono::minutes(2), prompt);
            }, refused)) receive("", runtime::AIErrorMessage(runtime::AIError::Busy));
    }
}
} // namespace rimes::desktop
