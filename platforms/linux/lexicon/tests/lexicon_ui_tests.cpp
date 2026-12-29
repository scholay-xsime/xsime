#include "built_in_ai.hpp"
#include "lexicon_pane.hpp"
#include "lexicon_review.hpp"
#include "mailbox_store.hpp"
#include <chrono>
#include <fstream>
#include <gdk/gdkkeysyms.h>
#include <iostream>
#include <sstream>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

using namespace rimes::desktop;
namespace fs = std::filesystem;
namespace {
#define CHECK(value) do { if (!(value)) { std::cerr << "FAIL " << __LINE__ << ": " #value "\n"; std::exit(1); } } while (false)
void Settle() { while (gtk_events_pending()) gtk_main_iteration(); }
void Wait(const std::function<bool()>& ready) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    for (Settle(); !ready(); Settle()) {
        CHECK(std::chrono::steady_clock::now() < until);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}
std::string Text(GtkWidget* widget) {
    if (GTK_IS_LABEL(widget)) return gtk_label_get_text(GTK_LABEL(widget));
    if (GTK_IS_BUTTON(widget)) if (const auto* text = gtk_button_get_label(GTK_BUTTON(widget))) return text;
    return "";
}
GtkWidget* Find(GtkWidget* widget, const std::string& name) {
    const auto* title = atk_object_get_name(gtk_widget_get_accessible(widget));
    if ((title && name == title) || Text(widget) == name) return widget;
    if (!GTK_IS_CONTAINER(widget)) return nullptr;
    auto* children = gtk_container_get_children(GTK_CONTAINER(widget));
    GtkWidget* found = nullptr;
    for (auto* child = children; child && !found; child = child->next) found = Find(GTK_WIDGET(child->data), name);
    g_list_free(children);
    return found;
}
void Click(GtkWidget* root, const std::string& name) {
    auto* button = Find(root, name);
    if (!button || !gtk_widget_get_sensitive(button) || !gtk_widget_get_visible(button)) { std::cerr << "cannot click " << name << '\n'; std::exit(1); }
    gtk_button_clicked(GTK_BUTTON(button));
    Settle();
}
std::string Read(const fs::path& path) {
    std::ostringstream text;
    text << std::ifstream(path).rdbuf();
    return text.str();
}

// What the X server shows; gtk_widget_draw leaves out the column titles.
bool Shot(GtkWidget* window, const std::string& path) {
    for (int i = 0; i < 40; ++i) { Settle(); std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
    auto* native = gtk_widget_get_window(window);
    auto* pixels = gdk_pixbuf_get_from_window(native, 0, 0, gdk_window_get_width(native), gdk_window_get_height(native));
    const bool saved = pixels && gdk_pixbuf_save(pixels, path.c_str(), "png", nullptr, nullptr);
    if (pixels) g_object_unref(pixels);
    return saved;
}

struct Fixture {
    fs::path root;
    std::unique_ptr<LexiconHost> host;
    const std::string dictionary = lx::MacLexicons().front().dictionary;
    std::vector<lx::Request> requests;
    std::vector<std::string> confirmed, alerts, prompts, notices;
    Json answer = {{"ok", true}, {"message", ""}};
    bool agree = true;
    LexiconAnswer pending;
    Fixture() {
        char name[] = "/tmp/rimes-lexicon-ui-XXXXXX";
        root = mkdtemp(name);
        const lx::Storage storage(root);
        fs::create_directory(root / (dictionary + ".userdb"));
        // Invented words: a first record, then a day with new and reused ones.
        const std::string before = "苹果\tping guo\t3\n香蕉\txiang jiao\t1\n今天天气\tjin tian tian qi\t2\n";
        const auto yesterday = lx::Now() - 86400;
        storage.Write(lx::CaptureDay(dictionary, before, {}, {}, lx::DayOf(yesterday), yesterday).writes);
        const auto after = "苹果\tping guo\t5\n香蕉\txiang jiao\t1\n今天天气\tjin tian tian qi\t2\n葡萄汁\tpu tao zhi\t1\n"
                           "图书管\ttu shu guan\t1\n明天见面吧\tming tian jian mian ba\t1\n第10章\tdi 10 zhang\t1\n第9章\tdi 9 zhang\t1\n";
        const auto now = lx::Now();
        storage.Write(lx::CaptureDay(dictionary, after, storage.Read(lx::Files(dictionary).State(), lx::kStateLimit), {}, lx::DayOf(now), now).writes);
        host = std::make_unique<LexiconHost>(root);
        host->rendering = true;
        host->confirm = [this](GtkWindow*, const std::string& title, const std::string& detail, const std::string& action) {
            confirmed.push_back(title + "\n" + detail + "\n" + action);
            return agree;
        };
        host->alert = [this](GtkWindow*, const std::string& title, const std::string& detail) { alerts.push_back(title + "\n" + detail); };
        host->run = [this](lx::Request request, std::string, std::string, std::function<void(Json)> done) {
            requests.push_back(request);
            done(answer);
        };
        host->connector = [this] {
            LexiconConnector connector;
            connector.id = host->preferences.Load().at("scoringConnector");
            connector.model = "gpt-6-luna";
            return connector;
        };
        host->ask = [this](const LexiconConnector&, std::string prompt, std::shared_ptr<std::atomic<bool>>, LexiconAnswer receive) {
            prompts.push_back(std::move(prompt));
            pending = std::move(receive);
        };
        host->notify = [this](const std::string& title, const std::string& body) { notices.push_back(title + "\n" + body); };
    }
    ~Fixture() { host.reset(); fs::remove_all(root); }
    lx::Scores Scores() const { return lx::ReadLibrary(dictionary, lx::Storage(root).Reader()).scores; }
};
int Rows(GtkWidget* table) { return gtk_tree_model_iter_n_children(gtk_tree_view_get_model(GTK_TREE_VIEW(table)), nullptr); }
std::string Cell(GtkWidget* table, int row, int column) {
    GtkTreeIter iter;
    auto* model = gtk_tree_view_get_model(GTK_TREE_VIEW(table));
    CHECK(gtk_tree_model_iter_nth_child(model, &iter, nullptr, row));
    gchar* text = nullptr;
    gtk_tree_model_get(model, &iter, column, &text, -1);
    const std::string result = text ? text : "";
    g_free(text);
    return result;
}
void SelectRow(GtkWidget* table, int row, bool only = true) {
    auto* selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(table));
    if (only) gtk_tree_selection_unselect_all(selection);
    auto* path = gtk_tree_path_new_from_indices(row, -1);
    gtk_tree_selection_select_path(selection, path);
    gtk_tree_path_free(path);
    Settle();
}

void Pane(const char* pictures) {
    Fixture f;
    std::string opened, said;
    auto* window = gtk_offscreen_window_new();
    gtk_widget_set_size_request(window, 698, 300);
    auto pane = std::make_unique<LexiconPane>(GTK_WINDOW(window), *f.host, [&](const std::string& name) { opened = name; }, [&](const std::string& text) { said = text; });
    auto* root = pane->Widget();
    gtk_container_add(GTK_CONTAINER(window), root);
    gtk_widget_show_all(window);
    Settle();
    CHECK(Find(root, "学习库已建立") && Find(root, "尚未建立学习库"));
    CHECK(!gtk_widget_get_sensitive(Find(root, "导出学习… 五笔86")) && gtk_widget_get_sensitive(Find(root, "导出学习… 雾凇拼音")));
    Click(root, "回顾… 雾凇拼音");
    CHECK(opened == f.dictionary);
    // Off at first, and everything that belongs to it.
    CHECK(!f.host->preferences.Scoring().enabled && !gtk_widget_get_sensitive(Find(root, "模型")) == false);
    CHECK(!gtk_widget_get_sensitive(Find(root, "AI 连接器")) || GTK_IS_LABEL(Find(root, "AI 连接器")));
    CHECK(!gtk_widget_get_sensitive(Find(root, "含数字的词留在本机")));
    Click(root, "允许把学习词发送给 ChatGPT 评分");
    CHECK(f.host->preferences.Scoring().enabled && gtk_widget_get_sensitive(Find(root, "含数字的词留在本机")));
    Click(root, "含数字的词留在本机");
    CHECK(!f.host->preferences.Scoring().exclude_digits);
    if (pictures) CHECK(Render(window, std::string(pictures) + "/lexicon-pane.png"));
    pane.reset();
    gtk_widget_destroy(window);
}
void Review(const char* pictures) {
    Fixture f;
    f.host->rendering = false;
    LexiconReview review(*f.host);
    review.Show(f.dictionary);
    Settle();
    auto* window = review.Window();
    auto *words = Find(window, "学习词"), *sections = Find(window, "日期");
    CHECK(Rows(sections) == 2 && Rows(words) == 6); // today and all words; the first record is only the start
    CHECK(Cell(words, 0, 0) != "" && !gtk_widget_get_sensitive(Find(window, "立即记录")));
    int nine = -1, ten = -1;
    for (int i = 0; i < Rows(words); ++i) { if (Cell(words, i, 0) == "第9章") nine = i; if (Cell(words, i, 0) == "第10章") ten = i; }
    CHECK(nine >= 0 && nine < ten); // by value, as the Finder does
    Click(window, "5 字以上");
    CHECK(Rows(words) == 1 && Cell(words, 0, 0) == "明天见面吧");
    Click(window, "全部");
    CHECK(!gtk_widget_get_sensitive(Find(window, "删除所选…")) && !gtk_widget_get_visible(Find(window, "评分…")));

    // The consent to the daily record is saved and takes effect at once.
    gtk_switch_set_active(GTK_SWITCH(Find(window, "每天记录新学的词（只保存在本机）")), TRUE);
    Settle();
    CHECK(f.host->preferences.Load().at("recordsDaily") == true && f.requests.size() == 1 && f.requests[0].kind == lx::Request::Kind::Capture);

    SelectRow(words, 0);
    const lx::Key key{Cell(words, 0, 0), Cell(words, 0, 1)};
    f.agree = false;
    Click(window, "删除所选…");
    CHECK(f.confirmed.size() == 1 && f.requests.size() == 1); // refused: nothing is asked for
    f.agree = true;
    f.answer = {{"ok", true}, {"message", "已删除 1 个词。"}};
    GdkEventKey event{};
    event.type = GDK_KEY_PRESS;
    event.keyval = GDK_KEY_Delete;
    gboolean handled = FALSE;
    g_signal_emit_by_name(words, "key-press-event", &event, &handled);
    Settle();
    CHECK(handled && f.requests.size() == 2 && f.requests[1].kind == lx::Request::Kind::Delete && f.requests[1].words == std::vector<lx::Key>{key});
    CHECK(Find(window, "已删除 1 个词。"));
    f.answer = {{"ok", false}, {"message", "不行"}};
    SelectRow(words, 1);
    Click(window, "删除所选…");
    CHECK(f.alerts.size() == 1 && f.alerts[0].find(lx::text::kDeleteFailed) == 0 && f.alerts[0].find("不行") != std::string::npos);
    if (pictures) CHECK(Shot(window, std::string(pictures) + "/lexicon-review.png"));

    // A deletion that stands offers the way back.
    const lx::Storage storage(f.root);
    const auto plan = lx::PlanDeletion(f.dictionary, {key}, Read(f.root / lx::kDirectoryName / f.dictionary / "state.tsv"), lx::Now(), "abcd");
    storage.Write({lx::Files(f.dictionary).Deletion(plan.round.id), lx::RoundText(plan.round)});
    review.Refresh();
    SelectRow(sections, 2);
    CHECK(!gtk_widget_get_visible(Find(window, "删除所选…")));
    f.answer = {{"ok", true}, {"message", "已恢复"}};
    Click(window, "撤销这一轮");
    CHECK(f.requests.back().kind == lx::Request::Kind::Undo && f.requests.back().round == plan.round.id);
}
void Scoring(const char* pictures) {
    Fixture f;
    f.host->preferences.Set("scoringEnabled", true);
    f.host->preferences.Set("scoringBatchSize", 100);
    f.host->rendering = false;
    auto review = std::make_unique<LexiconReview>(*f.host);
    review->Show(f.dictionary);
    Settle();
    auto* window = review->Window();
    f.agree = false;
    Click(window, "评分…");
    CHECK(f.prompts.empty() && f.confirmed.back().find("ChatGPT") != std::string::npos && f.confirmed.back().find("OpenAI") != std::string::npos);
    f.agree = true;
    Click(window, "评分…");
    CHECK(f.prompts.size() == 1);
    // Words only: no code, and nothing that the person keeps here.
    CHECK(f.prompts[0].find("葡萄汁") != std::string::npos && f.prompts[0].find("pu tao zhi") == std::string::npos && f.prompts[0].find("第9章") == std::string::npos);
    CHECK(!gtk_widget_get_sensitive(Find(window, "学习词库")));
    std::thread([&] { f.pending("葡萄汁\t2\n图书管\t5\n苹果\t1\n", ""); }).join();
    Wait([&] { return !f.notices.empty(); });
    CHECK(f.Scores().at("图书管").score == 5 && f.Scores().size() == 3);
    CHECK(f.notices[0].find("图书管") == std::string::npos && f.notices[0].find(lx::text::kScoringNoticeTitle) == 0);
    auto* words = Find(window, "学习词");
    CHECK(Cell(words, 0, 0) == "图书管" && Cell(words, 0, 3) == "5" && gtk_widget_get_sensitive(Find(window, "学习词库")));
    if (pictures) CHECK(Shot(window, std::string(pictures) + "/lexicon-scored.png"));
    Click(window, "删除评分为 5 的…");
    CHECK(f.requests.back().words.size() == 1 && f.requests.back().words[0].word == "图书管");
    // Stopped, failed, and forbidden between the question and the answer.
    const auto count = f.Scores().size();
    Click(window, "评分…");
    Click(window, "停止评分");
    f.pending("香蕉\t1\n", "");
    Settle();
    CHECK(f.Scores().size() == count && f.notices.size() == 1 && Find(window, "评分…"));
    Click(window, "评分…");
    f.pending("", "请求超时，请重试。");
    Settle();
    CHECK(Find(window, "评分中断：请求超时，请重试。已保存 0 个词的评分，可以稍后再试。"));
    // Taking the consent back ends the round at once.
    Click(window, "评分…");
    f.host->preferences.Set("scoringEnabled", false);
    review->Refresh();
    f.pending("香蕉\t1\n", "");
    Settle();
    CHECK(f.Scores().size() == count && gtk_widget_get_sensitive(Find(window, "学习词库")));
    f.host->preferences.Set("scoringEnabled", true);
    review->Refresh();
    f.host->enabled = [](const std::string&) { return false; };
    const auto asked = f.prompts.size();
    Click(window, "评分…");
    CHECK(f.prompts.size() == asked);
    f.host->enabled = [](const std::string&) { return true; };
    Click(window, "评分…");
    auto late = f.pending;
    review.reset(); // closed while the AI still works
    late("香蕉\t1\n", "");
    Settle();
    CHECK(f.Scores().size() == count);
}
void Files() {
    Fixture f;
    const lx::Storage storage(f.root);
    const auto request = [&](lx::Request::Kind kind) {
        lx::Request result;
        result.kind = kind;
        result.id = rimes::runtime::RandomID();
        result.dictionary = f.dictionary;
        return result;
    };
    int calls = 0;
    const auto input_method = [&](const std::string& command) {
        ++calls;
        const std::string id = Json::parse(command).at("request");
        CHECK(command.find(f.root.string()) == std::string::npos);
        (void)lx::Request::Read(storage, id);
        storage.Transfers().Write(id + lx::kExportName, "苹果\tping guo\t5\n");
        return Json{{"ok", true}, {"message", "好"}};
    };
    const auto target = f.root / "out.tsv", link = f.root / "link.tsv";
    CHECK(LexiconRun(storage, request(lx::Request::Kind::Export), "", target, input_method).at("ok") == true);
    struct stat entry{};
    CHECK(Read(target) == "苹果\tping guo\t5\n" && stat(target.c_str(), &entry) == 0 && (entry.st_mode & 0777) == 0600);
    fs::create_symlink(target, link);
    CHECK(LexiconRun(storage, request(lx::Request::Kind::Export), "", link, input_method).at("message") == "为避免覆盖错误位置，不能导出到符号链接。");
    CHECK(LexiconRun(storage, request(lx::Request::Kind::Import), link, "", input_method).at("message") == "为避免路径被替换，不能从符号链接导入学习词库。");
    CHECK(LexiconRun(storage, request(lx::Request::Kind::Import), f.root, "", input_method).at("message") == "学习词库必须是普通文件。");
    CHECK(LexiconRun(storage, request(lx::Request::Kind::Export), "", f.root / "no" / "x", input_method).at("ok") == false && calls == 2);
    // No input method on this bus: said plainly, and no request stays behind.
    const auto alone = LexiconRun(storage, request(lx::Request::Kind::Capture), "", "", [](const std::string& command) { return LexiconCall(command); });
    CHECK(alone.at("ok") == false && alone.at("message").get<std::string>().find("无法连接") == 0);
    CHECK(fs::is_empty(storage.TransferRoot()));
}
void Desktop() {
    // The parts that the other tests replace.
    Fixture f;
    LexiconHost host(f.root);
    CHECK(host.connector().id == "codex-cli" && !host.connector().unavailable.empty());
    host.enabled = [](const std::string&) { return false; };
    CHECK(host.connector().service.notice_place.empty());
    host.preferences.Set("scoringConnector", "claude-code-cli");
    CHECK(host.connector().service.name == "Claude" && host.connector().service.route.find("Anthropic") != std::string::npos && host.connector().model == "haiku");
    host.preferences.Set("scoringConnector", "openai-compatible");
    CHECK(!host.connector().unavailable.empty());
    rimes::runtime::ConfigurationStore store(f.root / "configuration");
    auto config = store.Load();
    const auto id = rimes::runtime::RandomID();
    auto provider = rimes::runtime::FieldDefaults(rimes::runtime::ProviderFields());
    provider.erase("credential");
    provider["id"] = id;
    provider["name"] = "示例服务";
    provider["baseURL"] = "https://api.example.com/v1";
    provider["model"] = "sample";
    config["providers"] = Json::array({provider});
    config["activeProvider"] = id;
    store.Save(config, config.at("revision"));
    host.enabled = [](const std::string&) { return true; };
    const auto connector = host.connector();
    CHECK(connector.unavailable.empty() && connector.model == "sample" && connector.service.route == "直接发送给 示例服务（api.example.com）");
    // 犀术AI needs no plug-in, and its model has no name for the user.
    rimes::runtime::SyncBuiltInAI(store, "https://example.com/v1", false);
    config = store.Load();
    rimes::runtime::UseBuiltInAI(config);
    store.Save(config, config.at("revision"));
    host.enabled = [](const std::string& id) { return id != "builtin.openai-compatible"; };
    const auto built_in = host.connector();
    CHECK(built_in.unavailable.empty() && built_in.service.name == "犀术AI" && built_in.model == "犀术AI");
    host.notify(lx::text::kScoringNoticeTitle, "正文");
    const auto mail = rimes::mailbox::Store(f.root / "mailbox").Read().document;
    CHECK(mail.at("threads").size() == 1 && mail.at("threads")[0].at("source").at("identifier") == lx::kPluginID);
}
} // namespace
int main(int argc, char** argv) {
    gtk_init(&argc, &argv);
    g_object_set(gtk_settings_get_default(), "gtk-enable-animations", FALSE, nullptr);
    Theme("night");
    const char* pictures = argc > 1 ? argv[1] : nullptr;
    if (pictures) fs::create_directories(pictures);
    Pane(pictures);
    Review(pictures);
    Scoring(pictures);
    Files();
    Desktop();
    std::cout << "lexicon UI tests passed\n";
}
