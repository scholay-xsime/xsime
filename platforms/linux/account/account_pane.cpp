#include "account_pane.hpp"
#include "desktop.hpp"
#include <condition_variable>
#include <thread>

namespace rimes::account {
using namespace desktop;
namespace {
constexpr char kContact[] = "pm@scholay.com"; // the project's public address, as on the page about XSIME

void Later(std::function<void()> work) {
    g_idle_add_full(G_PRIORITY_DEFAULT, +[](gpointer data) -> gboolean {
        (*static_cast<std::function<void()>*>(data))();
        return G_SOURCE_REMOVE;
    }, new std::function<void()>(std::move(work)), +[](gpointer data) { delete static_cast<std::function<void()>*>(data); });
}
GtkWidget* Text(const std::string& text, const char* style = nullptr) {
    auto* label = Label(text, style);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_NONE);
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 1);
    gtk_widget_set_hexpand(label, TRUE);
    return label;
}
std::string String(const Json& object, const char* name) {
    const auto found = object.find(name);
    return found != object.end() && found->is_string() ? found->get<std::string>() : "";
}
std::string HostOf(const std::string& page) {
    const auto start = page.find("://") == page.npos ? 0 : page.find("://") + 3;
    return page.substr(start, page.find_first_of("/?#", start) - start);
}
void Margins(GtkWidget* widget, int sides, int ends) {
    gtk_widget_set_margin_start(widget, sides);
    gtk_widget_set_margin_end(widget, sides);
    gtk_widget_set_margin_top(widget, ends);
    gtk_widget_set_margin_bottom(widget, ends);
}
// A title, what there is to say about it, and on the right what can be done.
GtkWidget* Entry(const std::string& title, const std::string& value, const std::string& detail, std::initializer_list<GtkWidget*> controls = {}) {
    auto* card = Class(Column(0), "shortcut-row");
    gtk_widget_set_size_request(card, 650, -1);
    auto* row = Row(8);
    Margins(row, 12, 9);
    auto* words = Column(3);
    gtk_widget_set_valign(words, GTK_ALIGN_CENTER);
    Add(words, Label(title, "name"));
    if (!value.empty()) Add(words, Text(value, "gateway-detail"));
    if (!detail.empty()) Add(words, Text(detail, "caption"));
    Add(row, words, true);
    for (auto* control : controls) {
        if (!control) continue;
        gtk_widget_set_valign(control, GTK_ALIGN_CENTER);
        Add(row, control);
    }
    Add(card, row);
    return card;
}
GtkWidget* Card(const std::string& title, const std::string& text, bool is_problem, std::initializer_list<GtkWidget*> buttons = {}) {
    auto* card = Class(Column(10), "panel");
    gtk_widget_set_size_request(card, 650, -1);
    if (!title.empty()) Add(card, Label(title, "name"));
    if (!text.empty()) Add(card, Text(text, is_problem ? "error" : "gateway-detail"));
    if (buttons.size()) {
        auto* row = Row(8);
        for (auto* button : buttons) Add(row, button);
        Add(card, row);
    }
    return card;
}
GtkWidget* Heading(const std::string& title) {
    auto* label = Label(title, "section");
    gtk_widget_set_margin_top(label, 6);
    return label;
}
GtkWidget* Question(GtkWindow* parent, const std::string& title, const std::string& text) {
    auto* dialog = gtk_message_dialog_new(parent, GtkDialogFlags(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT), GTK_MESSAGE_OTHER, GTK_BUTTONS_NONE, "%s", title.c_str());
    gtk_window_set_title(GTK_WINDOW(dialog), "XSIME 设置");
    if (!text.empty()) gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", text.c_str());
    return dialog;
}
void Answer(GtkWidget* dialog, std::function<void(int)> answered) {
    g_signal_connect_data(dialog, "response", G_CALLBACK((+[](GtkDialog*, int response, gpointer data) {
        const auto work = *static_cast<std::function<void(int)>*>(data); // it may close the dialog
        work(response);
    })), new std::function<void(int)>(std::move(answered)), +[](gpointer data, GClosure*) { delete static_cast<std::function<void(int)>*>(data); }, GConnectFlags(0));
    gtk_widget_show(dialog); // not all of it: a place for a picture stays empty
}
void Tell(GtkWindow* parent, const std::string& title, const std::string& text) {
    auto* dialog = Question(parent, title, text);
    gtk_dialog_add_button(GTK_DIALOG(dialog), "好", GTK_RESPONSE_CLOSE);
    Answer(dialog, [dialog](int) { gtk_widget_destroy(dialog); });
}
void Confirm(GtkWindow* parent, const std::string& title, const std::string& text, const char* action, std::function<void()> agreed) {
    auto* dialog = Question(parent, title, text);
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), "取消", GTK_RESPONSE_CANCEL, action, GTK_RESPONSE_ACCEPT, nullptr);
    Answer(dialog, [dialog, agreed = std::move(agreed)](int response) {
        gtk_widget_destroy(dialog);
        if (response == GTK_RESPONSE_ACCEPT) agreed();
    });
}
// A widget that may be destroyed while an answer is on its way.
class Weak {
public:
    explicit Weak(GtkWidget* widget) { g_weak_ref_init(&reference_, widget); }
    ~Weak() { g_weak_ref_clear(&reference_); }
    Weak(const Weak&) = delete;
    Weak& operator=(const Weak&) = delete;
    // On the drawing thread, where nothing else can destroy it meanwhile.
    GtkWidget* Get() {
        auto* object = g_weak_ref_get(&reference_);
        if (object) g_object_unref(object);
        return static_cast<GtkWidget*>(object);
    }
private:
    GWeakRef reference_;
};
} // namespace

AccountPane::AccountPane(GtkWindow* window, Host host, bool rendering)
    : window_(window), host_(std::move(host)), rendering_(rendering), box_(Column(8)) {
    if (rendering_) return;
    Follow();
    Ask("showAccount", Json::object());
}
AccountPane::~AccountPane() { gone_->store(true); }

// Goes on when rimes-account ends, as it does after an update.
void AccountPane::Follow() {
    std::thread([this, gone = gone_] {
        const auto post = [&](Json message) {
            Later([this, gone, message = std::move(message)] { if (!gone->load()) Show(message); });
        };
        while (!gone->load()) {
            const bool is_there = Watch(*gone, post);
            if (gone->load()) return;
            if (!is_there) return post(nullptr);
            for (int step = 0; step < 20 && !gone->load(); ++step) std::this_thread::sleep_for(50ms);
        }
    }).detach();
}
void AccountPane::Show(const Json& message) {
    const auto before = std::tie(state_, trouble_, has_provider_problem_);
    const std::tuple<Json, std::string, bool> old(before);
    if (message.is_null()) {
        trouble_ = "账号服务没有启动，请重新安装犀术IME 后再试。";
    } else {
        trouble_.clear();
        state_ = message.at("state");
        has_provider_problem_ = message.value("providerProblem", false);
        if (message.contains("words")) words_ = message["words"];
        if (host_.changed) host_.changed();
    }
    // The Provider list may have changed although the account did not.
    if (old != std::tie(state_, trouble_, has_provider_problem_) || (host_.use && host_.use() != use_) || rendering_) Redraw();
}

// Whatever does not do what it should says why in `error`. The page is not the place for that:
// it shows errors at its top, which may be out of sight.
void AccountPane::Ask(const std::string& name, Json arguments, Done done) {
    ++working_;
    Redraw();
    std::thread([this, gone = gone_, name, arguments = std::move(arguments), done = std::move(done)] {
        auto reply = Call(name, arguments, *gone);
        std::string error = reply.message;
        if (reply.ok && reply.result == false) {
            const auto now = Call("state", Json::object(), *gone);
            if (now.ok && now.result.at("error").is_object()) {
                error = String(now.result["error"], "message");
                (void)Call("clearError", Json::object(), *gone);
            }
        }
        Later([this, gone, reply = std::move(reply), error = std::move(error), done] {
            if (gone->load()) return;
            --working_;
            wanted_improvement_ = nullptr;
            Redraw();
            if (done) done(reply, error);
        });
    }).detach();
}
void AccountPane::Retry() {
    if (!trouble_.empty()) {
        trouble_.clear();
        Follow();
    }
    // By the user's own hand, the keyring may ask for its password again.
    Ask("load", Json::object(), [this](const Reply&, const std::string&) { Ask("showAccount", Json::object()); });
}
void AccountPane::SignIn() {
    std::thread([this, gone = gone_] {
        Hooks hooks;
        hooks.open = [this, gone](const std::string& page) {
            struct Opened { std::mutex mutex; std::condition_variable changed; std::optional<bool> value; };
            const auto opened = std::make_shared<Opened>();
            Later([this, gone, page, opened] {
                GError* error = nullptr;
                const bool is_open = !gone->load() && gtk_show_uri_on_window(window_, page.c_str(), GDK_CURRENT_TIME, &error);
                g_clear_error(&error);
                const std::lock_guard<std::mutex> lock(opened->mutex);
                opened->value = is_open;
                opened->changed.notify_all();
            });
            std::unique_lock<std::mutex> lock(opened->mutex);
            return opened->changed.wait_for(lock, 20s, [&] { return opened->value.has_value(); }) && *opened->value;
        };
        // How it went is in the state.
        const auto reply = Call("signIn", Json::object(), *gone, hooks);
        if (reply.kind == "unavailable") Later([this, gone] { if (!gone->load()) Show(nullptr); });
    }).detach();
}
void AccountPane::SignOut() {
    Confirm(window_, "退出登录？", "词库和设置不受影响。", "退出登录", [this, gone = gone_] {
        if (!gone->load()) Ask("signOut", Json::object());
    });
}
void AccountPane::DeleteAccount() { state_.at("hasPassword") == true ? DeleteWithPassword() : DeleteOnSite(); }
void AccountPane::DeleteWithPassword() {
    auto* dialog = Question(window_, "注销账号", String(words_, "deleteConsequences"));
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), "取消", GTK_RESPONSE_CANCEL, "永久注销", GTK_RESPONSE_ACCEPT, nullptr);
    auto* content = gtk_message_dialog_get_message_area(GTK_MESSAGE_DIALOG(dialog));
    auto* password = gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(password), FALSE);
    gtk_entry_set_input_purpose(GTK_ENTRY(password), GTK_INPUT_PURPOSE_PASSWORD);
    gtk_entry_set_placeholder_text(GTK_ENTRY(password), "密码");
    gtk_entry_set_activates_default(GTK_ENTRY(password), TRUE);
    atk_object_set_name(gtk_widget_get_accessible(password), "密码");
    gtk_container_add(GTK_CONTAINER(content), password);
    auto* problem = Text("", "error");
    gtk_container_add(GTK_CONTAINER(content), problem);
    gtk_widget_show_all(content);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
    gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT, FALSE);
    g_signal_connect(password, "changed", G_CALLBACK((+[](GtkEditable* entry, gpointer data) {
        gtk_dialog_set_response_sensitive(GTK_DIALOG(data), GTK_RESPONSE_ACCEPT, gtk_entry_get_text_length(GTK_ENTRY(entry)) > 0);
    })), dialog);
    Answer(dialog, [this, gone = gone_, dialog, password, problem](int response) {
        if (response != GTK_RESPONSE_ACCEPT || gone->load()) return gtk_widget_destroy(dialog);
        const std::string typed = gtk_entry_get_text(GTK_ENTRY(password));
        if (typed.empty()) return;
        gtk_label_set_text(GTK_LABEL(problem), "");
        gtk_widget_set_sensitive(dialog, FALSE);
        Ask("deleteAccount", {{"password", typed}}, [weak = std::make_shared<Weak>(dialog), password, problem](const Reply& reply, const std::string& error) {
            auto* open = weak->Get();
            if (!open) return;
            if (reply.ok && reply.result == true) return gtk_widget_destroy(open);
            gtk_widget_set_sensitive(open, TRUE);
            gtk_entry_set_text(GTK_ENTRY(password), "");
            gtk_label_set_text(GTK_LABEL(problem), error.c_str());
            gtk_widget_grab_focus(password);
        });
    });
}
// An account without a password is deleted on the service's page; then it is checked here.
void AccountPane::DeleteOnSite() {
    constexpr int kOpen = 1;
    auto* dialog = Question(window_, "注销账号", String(words_, "deleteConsequences") + "\n\n" + String(words_, "deleteOnSiteSteps"));
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), "打开账号页", kOpen, "取消", GTK_RESPONSE_CANCEL, "我已注销", GTK_RESPONSE_ACCEPT, nullptr);
    auto* problem = Text("", "error");
    gtk_container_add(GTK_CONTAINER(gtk_message_dialog_get_message_area(GTK_MESSAGE_DIALOG(dialog))), problem);
    gtk_widget_show(problem);
    Answer(dialog, [this, gone = gone_, dialog, problem](int response) {
        if (gone->load()) return gtk_widget_destroy(dialog);
        if (response == kOpen) return OpenPage(String(state_, "accountPage"));
        if (response != GTK_RESPONSE_ACCEPT) return gtk_widget_destroy(dialog);
        gtk_label_set_text(GTK_LABEL(problem), "");
        gtk_widget_set_sensitive(dialog, FALSE);
        Ask("confirmDeletedOnSite", Json::object(), [this, weak = std::make_shared<Weak>(dialog), problem](const Reply& reply, const std::string& error) {
            auto* open = weak->Get();
            if (!open) return;
            if (reply.ok && reply.result == true) return gtk_widget_destroy(open);
            gtk_widget_set_sensitive(open, TRUE);
            gtk_label_set_text(GTK_LABEL(problem), (error.empty() ? String(words_, "stillThere") : error).c_str());
        });
    });
}
void AccountPane::ForgetConversations() {
    const auto& question = words_.at("deleteConversationsQuestion");
    Confirm(window_, String(question, "title"), String(question, "text"), "删除", [this, gone = gone_] {
        if (gone->load()) return;
        Ask("forgetConversations", Json::object(), [this](const Reply& reply, const std::string& error) {
            const auto& done = words_.at("conversationsDeleted");
            if (reply.ok && reply.result == true) Tell(window_, String(done, "title"), String(done, "text"));
            else if (!error.empty()) Tell(window_, "没有删除", error);
        });
    });
}
// An empty mail: what was asked and answered is left for the user to add.
void AccountPane::ReportAnswer() {
    auto* app = g_app_info_get_default_for_uri_scheme("mailto");
    const bool has_app = app != nullptr;
    g_clear_object(&app);
    auto* subject = g_uri_escape_string("举报犀术AI 的回答", nullptr, FALSE);
    const auto address = std::string("mailto:") + kContact + "?subject=" + subject;
    g_free(subject);
    if (!has_app || !gtk_show_uri_on_window(window_, address.c_str(), GDK_CURRENT_TIME, nullptr))
        Tell(window_, "没有可用的邮件 App", std::string("请把问题和回答写信发到 ") + kContact + "。");
}
void AccountPane::OpenPage(const std::string& page) {
    if (!page.empty() && !gtk_show_uri_on_window(window_, page.c_str(), GDK_CURRENT_TIME, nullptr)) Tell(window_, "浏览器没有打开", page);
}

GtkWidget* AccountPane::Action(const std::string& title, std::function<void()> work, bool enabled) {
    auto* button = Button(title, std::move(work));
    gtk_widget_set_sensitive(button, enabled && !working_ && !(state_.is_object() && state_.value("busy", false)));
    return button;
}
// Not at once: it may be a button of this page that is being pressed.
void AccountPane::Redraw() {
    if (rendering_) return Draw();
    if (std::exchange(will_draw_, true)) return;
    Later([this, gone = gone_] { if (!gone->load()) Draw(); });
}
void AccountPane::Draw() {
    will_draw_ = false;
    if (host_.use) use_ = host_.use();
    Clear(box_);
    if (!trouble_.empty()) {
        Add(box_, Card("", trouble_, true, {Action("重试", [this] { Retry(); })}));
    } else if (state_.is_object()) {
        const std::string phase = state_.at("phase");
        const bool is_loaded = state_.at("loaded");
        if (!is_loaded && phase != "signingIn") {
            // Whether anybody is signed in is not known: nothing, or why.
            if (state_.at("error").is_object()) Add(box_, Card("", String(state_["error"], "message"), true, {Action("重试", [this] { Retry(); })}));
        } else if (phase == "signedIn") {
            DrawSignedIn();
        } else {
            DrawSignedOut();
        }
    }
    gtk_widget_show_all(box_);
}
void AccountPane::DrawSignedOut() {
    if (state_.at("deleted") == true) Add(box_, Card("账号已注销", "本机的词库和设置没有变化。", false));
    if (state_.at("error").is_object()) Add(box_, Card("", String(state_["error"], "message"), true));
    const bool is_waiting = state_.at("phase") == "signingIn";
    const auto text = "登录后直接能用犀术AI，不用填 API Key。\n\n" + String(words_, "signedOutNote");
    if (!is_waiting) {
        Add(box_, Card("登录犀术IME 账号", text, false, {Action("登录或注册…", [this] { SignIn(); })}));
        return;
    }
    auto* waiting = Label("正在等待浏览器里的登录…", "gateway-detail");
    // It works although the account is busy: a browser does not say when it is closed.
    auto* cancel = Button("取消", [this] {
        std::thread([gone = gone_] { (void)Call("cancelSignIn", Json::object(), *gone); }).detach();
    });
    Add(box_, Card("登录犀术IME 账号", text, false, {waiting, cancel}));
}
void AccountPane::DrawSignedIn() {
    if (state_.at("error").is_object()) Add(box_, Card("", String(state_["error"], "message"), true, {Action("重试", [this] { Retry(); })}));
    const bool has_password = state_.at("hasPassword") == true;
    const auto page = String(state_, "accountPage");
    Add(box_, Heading("账号"));
    Add(box_, Entry(has_password ? "邮箱" : "账号", String(state_, "name"),
                    page.empty() ? "" : "在 " + HostOf(page) + (has_password ? " 上修改密码" : " 上添加邮箱和密码"),
                    {page.empty() ? nullptr : Action("在浏览器里管理…", [this, page] { OpenPage(page); })}));
    // Members only. Anybody else sees no row: a membership is granted.
    if (const auto membership = String(state_, "membership"); !membership.empty()) Add(box_, Entry("会员", membership, String(state_, "aiBenefit")));
    DrawBuiltInAI();
    Add(box_, Heading("退出与注销"));
    Add(box_, Entry("退出登录", "", "词库和设置不受影响。", {Action("退出登录…", [this] { SignOut(); })}));
    Add(box_, Entry("注销账号", "", "永久删除这个账号", {Action("注销账号…", [this] { DeleteAccount(); })}));
}
void AccountPane::DrawBuiltInAI() {
    const auto& ai = state_.at("ai"); // null until the service has said what it offers
    const auto& improvement = state_.at("improvement");
    if (ai.is_null()) return;
    Add(box_, Heading(runtime::kBuiltInAIName));
    if (has_provider_problem_) Add(box_, Card("", "没能把犀术AI 加进连接器，请重试。", true, {Action("重试", [this] { Retry(); })}));
    const auto page = String(state_, "privacyPage");
    auto* notice = page.empty() ? nullptr : Button("《隐私说明》", [this, page] { OpenPage(page); });
    if (ai.at("isOffered") == false) {
        Add(box_, Entry("文本 AI", String(ai, "none"), "", {notice}));
    } else {
        for (const auto& window : ai.at("allowance")) {
            const auto count = String(window, "count"), reset = String(window, "reset");
            Add(box_, Entry(String(window, "title"), count + (count.empty() || reset.empty() ? "" : " · ") + reset, String(ai, "note")));
        }
        using Use = runtime::BuiltInAIUse;
        // The text plug-ins are downloads: on a new computer there is none.
        if (use_ == Use::NoPlugin)
            Add(box_, Entry("文本 AI", "先安装一个 AI 插件，就能在 Buffer 里使用", "", {notice, Action("去安装…", [open = host_.open_plugins] { open(); })}));
        else
            Add(box_, Entry("文本 AI", use_ == Use::Used ? "正在使用" : "", "可以在“连接器”页改用别的 Provider",
                            {notice, use_ == Use::Used ? nullptr : Action("用作文本 AI", [this] { host_.use_built_in(); Redraw(); })}));
    }
    Add(box_, Entry("模型", String(ai, "model"), ""));
    if (!improvement.is_null()) {
        // It stays where the user put it until the service has answered.
        const bool is_on = wanted_improvement_.is_boolean() ? wanted_improvement_ == true : improvement == true;
        const auto name = String(words_, "improveName");
        auto* toggle = CompactSwitch(name, [this, is_on] {
            wanted_improvement_ = !is_on;
            Ask("setImprovement", {{"on", !is_on}}, [this, is_on](const Reply& reply, const std::string& error) {
                if (!(reply.ok && reply.result == true) && !error.empty()) Tell(window_, is_on ? "没有关掉" : "没有打开", error);
            });
        }, is_on);
        gtk_widget_set_sensitive(toggle, !working_ && state_.at("busy") == false);
        Add(box_, Entry(name, String(words_, "improveNote"), "", {toggle}));
    }
    Add(box_, Entry(String(words_, "deleteConversations"), "", "", {Action("删除…", [this] { ForgetConversations(); })}));
    Add(box_, Entry("举报犀术AI 的回答", "", "", {Action("写邮件…", [this] { ReportAnswer(); })}));
}
} // namespace rimes::account
