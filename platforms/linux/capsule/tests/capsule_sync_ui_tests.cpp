#include "capsule_manager.hpp"
#include "cloud_settings.hpp"
#include "desktop.hpp"
#include "official_catalog.hpp"
#include "private_files.hpp"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <thread>
#include <unistd.h>
using namespace rimes::capsule;
using Json = nlohmann::json;
using cloud::Phase;

namespace {
void Check(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}
GtkWidget* Find(GtkWidget* root, const std::string& name) {
    const auto* text = GTK_IS_BUTTON(root) ? gtk_button_get_label(GTK_BUTTON(root))
        : GTK_IS_LABEL(root) ? gtk_label_get_text(GTK_LABEL(root)) : nullptr;
    if (gtk_widget_get_name(root) == name || (text && text == name)) return root;
    if (!GTK_IS_CONTAINER(root)) return nullptr;
    auto* children = gtk_container_get_children(GTK_CONTAINER(root));
    GtkWidget* found = nullptr;
    for (auto* node = children; node && !found; node = node->next) found = Find(GTK_WIDGET(node->data), name);
    g_list_free(children);
    return found;
}
void Wait(const std::string& what, const std::function<bool()>& condition) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    do {
        while (gtk_events_pending()) gtk_main_iteration();
        if (condition()) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    } while (std::chrono::steady_clock::now() < end);
    throw std::runtime_error("timed out: " + what);
}
GtkWidget* OpenDialog() {
    auto* windows = gtk_window_list_toplevels();
    GtkWidget* found = nullptr;
    for (auto* node = windows; node; node = node->next)
        if (GTK_IS_DIALOG(node->data) && gtk_widget_get_visible(GTK_WIDGET(node->data))) found = GTK_WIDGET(node->data);
    g_list_free(windows);
    return found;
}
// The dialogs run their own loop; answer them from inside it.
void WhenAsked(std::function<bool(GtkWidget*)> answer) {
    g_timeout_add(20, +[](gpointer raw) -> gboolean {
        auto* action = static_cast<std::function<bool(GtkWidget*)>*>(raw);
        auto* dialog = OpenDialog();
        if (!dialog || !(*action)(dialog)) return G_SOURCE_CONTINUE;
        delete action;
        return G_SOURCE_REMOVE;
    }, new std::function<bool(GtkWidget*)>(std::move(answer)));
}
bool Shown(GtkWidget* widget) { return gtk_widget_get_visible(widget); }
bool Active(GtkWidget* widget) { return gtk_widget_get_sensitive(widget); }

void ManagerWindowTest(const std::filesystem::path& root) {
    ContentStore store(ContentStore::DefaultRoot());
    std::string error;
    Record note;
    note.title = "行程";
    note.content = "周一出发";
    Check(store.Put(note, "", &note, &error) == StoreStatus::Ok, error);
    rimes::plugins::PackageStore packages(root / "plugins", rimes::plugins::OfficialCatalog(),
        rimes::plugins::BundledPackages(), rimes::plugins::CompiledAdapters(), RIMES_PRODUCT_VERSION);
    CapsuleModel model;
    model.set_visible(true);
    model.set_managing(true);
    std::vector<Json> sent;
    ManagerWindow window([&](const std::string& raw) { sent.push_back(Json::parse(raw)); });
    std::optional<cloud::SyncStatus> sync;
    const auto apply = [&] {
        std::vector<Record> records;
        store.ListAll(&records, &error);
        model.LoadCards(records);
        auto snapshot = MakeSnapshot(model);
        snapshot.sync = sync;
        // Through the wire format, as in the real window.
        Snapshot received;
        Check(DecodeSnapshot(EncodeSnapshot(snapshot), &received), "snapshot");
        window.Apply(received);
    };
    const auto get = [&](const char* name) {
        auto* widget = Find(window.Root(), name);
        Check(widget != nullptr, std::string("missing ") + name);
        return widget;
    };
    apply();
    auto *words = get("capsule-sync-status"), *now = get("capsule-sync-now"), *manage = get("capsule-sync-manage");
    Check(!Shown(words) && !Shown(now) && !Shown(manage), "controls without a host that can sync");
    const auto text = [&] { return std::string(gtk_label_get_text(GTK_LABEL(words))); };

    sync = cloud::SyncStatus{};
    apply();
    Wait("the first layout", [&] { return Shown(words); });
    Check(text() == "云端同步未设置" && Shown(now) && !Active(now) && Active(manage), "sync is off at first");
    sync->configured = true;
    sync->folder = "Capsule";
    sync->phase = Phase::Synced;
    sync->message = "已同步，保留 2 个冲突";
    sync->conflicts = 2;
    apply();
    Check(text() == "云端 · 2 个冲突" && Active(now), "synced");
    auto* tip = gtk_widget_get_tooltip_text(now);
    Check(tip && std::string(tip) == "云端 · 2 个冲突 · Capsule · 已同步，保留 2 个冲突", "details in the tooltip");
    g_free(tip);
    gtk_window_resize(GTK_WINDOW(window.Window()), 700, 560);
    Wait("the narrow layout", [&] { return !Shown(words); });
    Check(Shown(now) && Shown(manage), "the actions stay in a narrow window");
    gtk_window_resize(GTK_WINDOW(window.Window()), 940, 660);
    Wait("the wide layout", [&] { return Shown(words); });

    sent.clear();
    gtk_button_clicked(GTK_BUTTON(now));
    Check(sent.size() == 1 && sent[0].at("op") == "sync-now", "sync now");
    sync->phase = Phase::Syncing;
    apply();
    Check(!Active(now) && !Active(manage) && text() == "云端正在同步", "busy");
    sync->phase = Phase::Synced;
    apply();

    sent.clear();
    WhenAsked([](GtkWidget* dialog) { gtk_dialog_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL); return true; });
    gtk_button_clicked(GTK_BUTTON(manage));
    Check(sent.empty(), "cancel changes nothing");
    WhenAsked([](GtkWidget* dialog) {
        Check(Find(dialog, "管理 Capsule 云端同步") && Find(dialog, "更换文件夹…"), "the question");
        gtk_button_clicked(GTK_BUTTON(Find(dialog, "关闭同步")));
        return true;
    });
    gtk_button_clicked(GTK_BUTTON(manage));
    Check(sent.size() == 1 && sent[0].at("op") == "sync-off", "turning off");

    sent.clear();
    sync = cloud::SyncStatus{};
    sync->request = 4;
    apply();
    const auto folder = root / "云盘";
    std::filesystem::create_directories(folder);
    int steps = 0;
    WhenAsked([&](GtkWidget* dialog) {
        if (!GTK_IS_FILE_CHOOSER(dialog)) return false;
        if (!steps++) gtk_file_chooser_set_filename(GTK_FILE_CHOOSER(dialog), folder.c_str());
        auto* chosen = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        const bool ready = chosen && folder == chosen;
        g_free(chosen);
        if (ready) gtk_button_clicked(GTK_BUTTON(Find(dialog, "使用此文件夹")));
        return ready;
    });
    gtk_button_clicked(GTK_BUTTON(manage));
    Check(sent.size() == 1 && sent[0].at("op") == "sync-folder" && sent[0].at("text") == folder.string(), "the folder");
    Command command;
    Check(ParseCommand(sent[0].dump(), &command, &error) && command.op == CommandOp::SyncFolder &&
          command.text == folder.string(), "the host understands the folder");
    sync->choosing = true;
    apply();
    Check(!OpenDialog() && !Active(manage), "waiting for the answer");
    sync->choosing = false;
    sync->request = 5;
    sync->error = "云端同步文件夹无效：所选目录不可写";
    apply();
    auto* refused = OpenDialog();
    Check(refused && Find(refused, "无法启用云端同步") && Find(refused, sync->error), "why it was refused");
    apply();
    model.set_password_field(true); // locked screen
    apply();
    Check(!OpenDialog(), "questions close when the screen is locked");
    model.set_password_field(false);
    model.set_visible(true);
    model.set_managing(true);

    // An entry that is being edited while a sync replaces it.
    apply();
    auto* title = get("capsule-title");
    Wait("the entry", [&] { return std::string(gtk_entry_get_text(GTK_ENTRY(title))) == "行程"; });
    gtk_entry_set_text(GTK_ENTRY(title), "行程（我的修改）");
    auto downloaded = note;
    downloaded.content = "周二出发";
    Check(store.Put(downloaded, note.revision, &downloaded, &error) == StoreStatus::Ok, error);
    apply();
    for (int i = 0; i < 20; ++i) {
        while (gtk_events_pending()) gtk_main_iteration();
        g_usleep(5000);
    }
    Check(std::string(gtk_entry_get_text(GTK_ENTRY(title))) == "行程（我的修改）", "the draft is kept");
    gtk_button_clicked(GTK_BUTTON(get("capsule-save")));
    Wait("the refusal", [&] { return Find(window.Root(), "条目已被修改，草稿已保留；重新读取后再保存") != nullptr; });
    Check(std::string(gtk_entry_get_text(GTK_ENTRY(title))) == "行程（我的修改）", "the draft survives the refusal");
    Record stored;
    Check(store.Get(note.id, &stored, &error) == StoreStatus::Ok && stored.content == "周二出发" &&
          stored.title == "行程", "the synced version is not overwritten unseen");
    // Deleted on another computer: saving must not bring it back silently.
    Check(store.Remove(note.id, stored.revision, &error) == StoreStatus::Ok, error);
    apply();
    gtk_button_clicked(GTK_BUTTON(get("capsule-save")));
    Wait("the second refusal", [&] { return Active(get("capsule-save")); });
    Check(store.Get(note.id, &stored, &error) == StoreStatus::NotFound, "a deleted entry stays deleted");
    Check(std::string(gtk_entry_get_text(GTK_ENTRY(title))) == "行程（我的修改）", "the draft survives a deletion");
}

void SettingsTest() {
    auto* window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    std::string said;
    cloud::SettingsSection section(GTK_WINDOW(window), [&](const std::string& text) { said = text; }, true);
    gtk_container_add(GTK_CONTAINER(window), section.Widget());
    gtk_widget_show_all(window);
    const auto button = [&](const char* label) { return Find(section.Widget(), label); };
    Check(button("选择云端文件夹…") && Active(button("选择云端文件夹…")), "choosing is offered");
    Check(!Shown(button("立即同步")) && !Shown(button("停用自动同步")) && button("未设置"), "nothing to stop yet");
    cloud::SyncStatus status;
    status.configured = true;
    status.folder = "Capsule";
    status.phase = Phase::Synced;
    status.message = "已同步，1 个媒体等待本机文件";
    status.deferred = 1;
    section.Show(status);
    Check(Shown(button("立即同步")) && Shown(button("停用自动同步")) && button("更换文件夹…") && button("已同步"), "synced");
    Check(button("文件夹：Capsule · 已同步，1 个媒体等待本机文件 · 1 个媒体待下载"), "details");
    status.phase = Phase::Unavailable;
    section.Show(status);
    Check(button("不可用") && Active(button("立即同步")), "trying again after mounting the drive");
    status.phase = Phase::Syncing;
    section.Show(status);
    Check(!Active(button("正在同步…")) && !Active(button("更换文件夹…")) && Active(button("停用自动同步")), "busy");
}
} // namespace

int main(int argc, char** argv) {
    const auto root = std::filesystem::temp_directory_path() / ("xsime-capsule-sync-ui-" + std::to_string(getpid()));
    int result = 0;
    try {
        std::filesystem::remove_all(root);
        setenv("RIMES_USER_DIR", root.c_str(), 1);
        gtk_init(&argc, &argv);
        ManagerWindowTest(root);
        SettingsTest();
        std::cout << "Capsule sync controls, questions, refusals and kept drafts passed\n";
    } catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << '\n';
        result = 1;
    }
    std::filesystem::remove_all(root);
    return result;
}
