#include "configuration.hpp"
#include "desktop.hpp"
#include "mailbox_session.hpp"
#include "music_window.hpp"
#include "official_catalog.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>

namespace {
using namespace rimes;
using music::Window;

std::string ThemeName() {
    try { return runtime::ConfigurationStore(runtime::UserRoot() / "configuration").Load().at("theme"); }
    catch (const std::exception&) { return "night"; }
}
bool Enabled() {
    try {
        const auto entry = plugins::PackageStore(runtime::UserRoot() / "plugins", plugins::OfficialCatalog(), plugins::BundledPackages(),
                                                 plugins::CompiledAdapters(), RIMES_PRODUCT_VERSION).Inspect(music::kPluginID);
        return entry.available && entry.enabled;
    } catch (const std::exception&) { return false; }
}

struct App {
    GtkApplication* application = nullptr;
    std::unique_ptr<Window> window;
    std::unique_ptr<mailbox::DesktopSession> session;
    std::vector<GFileMonitor*> monitors;
    guint changed = 0;
    int result = 0;

    ~App() { Close(); }
    void Close() {
        if (changed) { g_source_remove(changed); changed = 0; }
        for (auto* monitor : monitors) { g_signal_handlers_disconnect_by_data(monitor, this); g_object_unref(monitor); }
        monitors.clear(); session.reset(); window.reset();
    }
    void Watch(const char* folder) {
        auto* file = g_file_new_for_path((runtime::UserRoot() / folder).c_str());
        auto* monitor = g_file_monitor_directory(file, G_FILE_MONITOR_WATCH_MOVES, nullptr, nullptr);
        g_object_unref(file);
        if (!monitor) return;
        g_signal_connect(monitor, "changed", G_CALLBACK(+[](GFileMonitor*, GFile*, GFile*, GFileMonitorEvent, gpointer data) {
            auto* self = static_cast<App*>(data);
            if (!self->changed) self->changed = g_timeout_add(80, +[](gpointer raw) -> gboolean {
                auto* app = static_cast<App*>(raw);
                app->changed = 0;
                if (!app->window) return G_SOURCE_REMOVE;
                if (!Enabled()) { app->window->Protect(true); g_application_quit(G_APPLICATION(app->application)); }
                else app->window->SetTheme(ThemeName());
                return G_SOURCE_REMOVE;
            }, self);
        }), this);
        monitors.push_back(monitor);
    }
    void Activate() {
        if (window) { window->Present(); return; }
        const auto theme = ThemeName();
        if (!Enabled()) {
            desktop::Theme(theme);
            auto* message = gtk_message_dialog_new(nullptr, GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_CLOSE, "电音演奏还没有启用");
            gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(message), "请在设置的插件页安装并启用它。");
            gtk_window_set_title(GTK_WINDOW(message), "电音演奏");
            gtk_dialog_run(GTK_DIALOG(message));
            gtk_widget_destroy(message);
            result = 1;
            return;
        }
        Window::Options options;
        options.application = application;
        options.theme = theme;
        window = std::make_unique<Window>(std::move(options));
        g_signal_connect(window->Widget(), "delete-event", G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer data) -> gboolean {
            // Closing falls silent at once and leaves no process behind.
            static_cast<App*>(data)->window->Protect(true);
            g_application_quit(G_APPLICATION(static_cast<App*>(data)->application));
            return TRUE;
        }), this);
        Watch("configuration"); Watch("plugins");
        session = std::make_unique<mailbox::DesktopSession>([this](bool value) { if (window) window->Protect(value); });
        window->Present();
    }
};

// Pictures of invented states for review and for the package test.
music::Snapshot Sample(int tracks) {
    music::Snapshot state;
    state.active = state.ready = state.drums = true;
    state.beat = 3;
    state.pressed = {{0, 43}, {11, 39}, {22, 35}, {33, 31}};
    for (int track = 0; track < tracks; ++track) {
        music::LoopView loop{track + 1, 1, track == 1, false, false, 0.42, {}};
        for (int i = 0; i < 32; ++i) loop.activity.push_back(i * 7 % 5);
        state.loops.push_back(loop);
    }
    state.looping = tracks > 0; state.recording = tracks == 2;
    return state;
}
int Render(const std::filesystem::path& folder) {
    if (!gtk_init_check(nullptr, nullptr)) return 1;
    std::filesystem::create_directories(folder);
    auto rows = plugins::Json::array();
    for (const std::string theme : {"night", "day", "quiet", "rasta"})
        for (const std::string scene : {"0", "1", "2", "wide", "error"}) {
            Window::Options options;
            options.fixture = true; options.theme = theme;
            Window window(std::move(options));
            const bool error = scene == "error";
            auto state = Sample(scene == "1" ? 1 : scene == "2" ? 2 : 0);
            if (error) { state = {}; state.active = true; }
            window.Display(state, error ? music::kDrumKitMissing : "");
            gtk_window_set_default_size(GTK_WINDOW(window.Widget()), scene == "wide" ? 1'100 : 760, -1);
            gtk_widget_show(window.Widget());
            const auto name = theme + "-" + scene + ".png";
            if (!desktop::Render(window.Content(), (folder / name).string(), 2)) return 1;
            rows.push_back({{"image", name}, {"width", gtk_widget_get_allocated_width(window.Content())},
                            {"height", gtk_widget_get_allocated_height(window.Content())}, {"problem", window.Problem()}});
        }
    std::ofstream(folder / "renders.json") << rows.dump(2) << "\n";
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--version") { std::cout << "XSIME Music " << RIMES_PRODUCT_VERSION << "\n"; return 0; }
        if (argc == 3 && std::string_view(argv[1]) == "--render") return Render(argv[2]);
        if (argc == 2 && std::string_view(argv[1]) == "--check-kit") {
            const auto loaded = music::LoadKit(music::KitFolder());
            std::cout << (loaded.kit ? "ok" : loaded.problem) << "\n";
            return loaded.kit ? 0 : 1;
        }
        if (argc > 1) { std::cout << "Usage: rimes-music [--version | --check-kit | --render DIR]\n"; return std::string_view(argv[1]) == "--help" ? 0 : 2; }
        const auto identity = "org.scholay.rimes.Music.p" +
            runtime::Sha256(std::filesystem::weakly_canonical(runtime::UserRoot()).string()).substr(0, 24);
        App app;
        app.application = gtk_application_new(identity.c_str(), static_cast<GApplicationFlags>(0));
        g_signal_connect(app.application, "activate", G_CALLBACK(+[](GApplication*, gpointer data) { static_cast<App*>(data)->Activate(); }), &app);
        const int result = g_application_run(G_APPLICATION(app.application), argc, argv);
        app.Close();
        g_object_unref(app.application);
        return result ? result : app.result;
    } catch (const std::exception&) {
        std::cerr << "电音演奏 could not start; check the desktop session and the private data directory.\n";
        return 1;
    }
}
