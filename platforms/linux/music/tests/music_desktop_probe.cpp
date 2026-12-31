// The real window with a file for a sound device, driven by music_desktop_test.py.
// --install FOLDER [PLUGIN] puts a pinned package where a download would, for music_process_test.py
// and the tests which press the buttons of the real windows.
#include "desktop.hpp"
#include "music_window.hpp"
#include "official_catalog.hpp"
#include <fstream>

namespace {
struct Probe { rimes::music::Window& window; std::filesystem::path root; GtkWidget* other; };
gboolean Step(gpointer data) {
    auto& probe = *static_cast<Probe*>(data);
    const auto path = probe.root / "command";
    if (std::filesystem::exists(path)) {
        std::string command;
        std::ifstream(path) >> command;
        std::filesystem::remove(path);
        if (command == "quit") { gtk_main_quit(); return G_SOURCE_REMOVE; }
        if (command == "tempo") gtk_widget_grab_focus(probe.window.Tempo());
        if (command == "other") gtk_window_present(GTK_WINDOW(probe.other));
        if (command == "back") probe.window.Present();
    }
    const auto view = probe.window.Music().View();
    std::ofstream(probe.root / "state.tmp") << rimes::desktop::Json{
        {"active", view.active}, {"ready", view.ready}, {"error", view.error}, {"pressed", view.pressed.size()},
        {"notes", view.active_notes}, {"bpm", view.bpm}, {"recording", view.recording}, {"drums", view.drums},
        {"tempo", gtk_entry_get_text(GTK_ENTRY(probe.window.Tempo()))}, {"editing", gtk_widget_has_focus(probe.window.Tempo()) != FALSE}}.dump();
    std::filesystem::rename(probe.root / "state.tmp", probe.root / "state.json");
    return G_SOURCE_CONTINUE;
}
} // namespace
int main(int argc, char** argv) {
    if ((argc == 3 || argc == 4) && std::string_view(argv[1]) == "--install") {
        using namespace rimes::plugins;
        PackageStore store(std::filesystem::path(argv[2]) / "plugins", OfficialCatalog(), BundledPackages(), CompiledAdapters(), RIMES_PRODUCT_VERSION);
        const std::string id = argc == 4 ? argv[3] : rimes::music::kPluginID;
        store.Install(id, BundledPackages().at(id), store.Inspect(id).grant);
        return 0;
    }
    if (argc != 2) return 2;
    g_set_prgname("rimes-music");
    gtk_init(&argc, &argv);
    const std::filesystem::path root(argv[1]);
    rimes::music::Window::Options options;
    options.engine.output.sink = "identity sync=true ! filesink buffer-mode=unbuffered location=" + (root / "sound").string();
    rimes::music::Window window(options);
    // A text window beside it proves that the input method is there and composes.
    auto* other = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(other), "xsime-other");
    auto* entry = gtk_entry_new();
    gtk_container_add(GTK_CONTAINER(other), entry);
    g_signal_connect(entry, "changed", G_CALLBACK(+[](GtkEditable* editable, gpointer path) {
        std::ofstream(*static_cast<std::filesystem::path*>(path) / "typed") << gtk_entry_get_text(GTK_ENTRY(editable));
    }), const_cast<std::filesystem::path*>(&root));
    gtk_widget_show_all(other);
    window.Present();
    Probe probe{window, root, other};
    g_timeout_add(20, Step, &probe);
    gtk_main();
    gtk_widget_destroy(other);
    return 0;
}
