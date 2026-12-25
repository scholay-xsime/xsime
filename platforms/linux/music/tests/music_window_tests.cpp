#include "music_keys.hpp"
#include "music_window.hpp"
#include <cmath>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <unistd.h>

using namespace std::chrono_literals;
using namespace rimes::music;
namespace fs = std::filesystem;

namespace {
void Check(bool value, const std::string& message) { if (!value) throw std::runtime_error(message); }
template <class F> bool Wait(F ready, std::chrono::milliseconds limit = 15s) {
    const auto end = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < end) {
        while (gtk_events_pending()) gtk_main_iteration_do(FALSE);
        if (ready()) return true;
        std::this_thread::sleep_for(1ms);
    }
    return ready();
}
GtkWidget* Find(GtkWidget* root, const std::function<bool(GtkWidget*)>& test) {
    if (test(root)) return root;
    GtkWidget* found = nullptr;
    if (GTK_IS_CONTAINER(root)) {
        auto* children = gtk_container_get_children(GTK_CONTAINER(root));
        for (auto* child = children; child && !found; child = child->next) found = Find(GTK_WIDGET(child->data), test);
        g_list_free(children);
    }
    return found;
}
GtkWidget* Named(Window& window, const std::string& name) {
    auto* found = Find(window.Content(), [&](GtkWidget* widget) {
        const char* text = atk_object_get_name(gtk_widget_get_accessible(widget));
        return text && name == text;
    });
    Check(found, "no control named " + name);
    return found;
}
bool Says(Window& window, const std::string& text) {
    return Find(window.Content(), [&](GtkWidget* widget) { return GTK_IS_LABEL(widget) && text == gtk_label_get_text(GTK_LABEL(widget)); });
}
// As the display server delivers it: the letter of the layout does not matter, only the place.
bool Send(Window& window, const char* code, bool down, guint state = 0, guint keyval = GDK_KEY_VoidSymbol) {
    auto* event = gdk_event_new(down ? GDK_KEY_PRESS : GDK_KEY_RELEASE);
    event->key.window = GDK_WINDOW(g_object_ref(gtk_widget_get_window(window.Widget())));
    event->key.hardware_keycode = static_cast<guint16>(HardwareKeyForCode(code));
    event->key.keyval = keyval; event->key.state = state;
    event->key.string = g_strdup("");
    gdk_event_set_device(event, gdk_seat_get_keyboard(gdk_display_get_default_seat(gdk_display_get_default())));
    const bool taken = gtk_widget_event(window.Widget(), event);
    gdk_event_free(event);
    return taken;
}
Window::Options Options(const fs::path& folder) {
    Window::Options options;
    options.engine.output.sink = "identity sync=true ! filesink location=" + (folder / "sound").string();
    return options;
}
void Ready(Window& window) {
    window.Present();
    Check(Wait([&] { return window.Music().View().ready; }), "the window does not start the instrument " + window.Music().View().error);
}

void PlaysAndReleases(const fs::path& folder) {
    Window window(Options(folder));
    Ready(window);
    auto& music = window.Music();
    Check(Send(window, "KeyQ", true) && Send(window, "KeyQ", true) && Send(window, "KeyQ", true), "a playing key went on to GTK");
    Check(music.View().pressed.size() == 1, "key repeat plays again");
    Check(Send(window, "KeyQ", false) && music.View().pressed.empty(), "the key does not end its note");
    Check(!Send(window, "KeyQ", true, GDK_CONTROL_MASK) && !Send(window, "KeyW", true, GDK_MOD1_MASK), "a shortcut was played");
    Check(Send(window, "KeyA", true, GDK_LOCK_MASK), "Caps Lock silences the keys"); Send(window, "KeyA", false);
    Check(Send(window, "Tab", true) && music.View().recording, "Tab moves the focus and does not record");
    Send(window, "Tab", false);
    Check(Says(window, "完成 Tab"), "recording is not shown");
    Check(Send(window, "Escape", true) && !music.View().recording, "Escape does not stop"); Send(window, "Escape", false);
    Send(window, "Enter", true); Send(window, "Enter", false);
    Check(music.View().drums, "Enter does not start the drums");
    Named(window, "关闭架子鼓");

    // A locked screen: silent at once, and nothing plays until it is over.
    Send(window, "KeyZ", true);
    window.Protect(true);
    Check(music.View().pressed.empty() && !music.View().drums && !music.View().active, "a locked screen still plays");
    Check(!Send(window, "KeyX", true) || music.View().active_notes.empty(), "a key plays on a locked screen");
    window.Protect(false);
    Check(Wait([&] { return music.View().ready; }) && music.View().active_notes.empty(), "it does not come back after the lock");
    gtk_widget_hide(window.Widget());
    Check(Wait([&] { return !music.View().active; }), "a hidden window still plays");
}
void Controls(const fs::path& folder) {
    Window window(Options(folder));
    Ready(window);
    auto& music = window.Music();
    const auto click = [&](const char* name) { gtk_button_clicked(GTK_BUTTON(Named(window, name))); };
    click("移调 加"); click("移调 加"); click("八度 减");
    Check(music.View().transpose == 2 && music.View().octave_shift == -1, "the steppers do not shift");
    Check(Says(window, "移调 +2") && Says(window, "八度 -1") && Says(window, "D"), "the shift is not shown");
    for (int i = 0; i < 100; ++i) if (gtk_widget_get_sensitive(Named(window, "移调 加"))) click("移调 加");
    const auto top = music.View();
    Check(52 + top.transpose + 12 * top.octave_shift == 127, "the highest key leaves the notes there are");

    auto* bpm = window.Tempo();
    const auto tempo = [&](const char* text) {
        gtk_widget_grab_focus(bpm); gtk_entry_set_text(GTK_ENTRY(bpm), text);
        Check(!Send(window, "KeyQ", true) || music.View().pressed.empty(), "a digit field plays notes");
        g_signal_emit_by_name(bpm, "activate");
        Check(!gtk_widget_has_focus(bpm), "Enter does not give the keys back");
        return music.View().bpm;
    };
    Check(tempo("90") == 90 && tempo("999") == 240 && tempo("7") == 40, "the tempo is not kept within 40–240");
    Check(tempo("") == 40 && tempo("９０") == 40 && std::string(gtk_entry_get_text(GTK_ENTRY(bpm))) == "40", "a wrong tempo was taken");
    gtk_widget_grab_focus(bpm); gtk_entry_set_text(GTK_ENTRY(bpm), "77");
    Check(Send(window, "Escape", true, 0, GDK_KEY_Escape) && music.View().bpm == 40, "Escape does not restore the tempo");
    // Typed but not confirmed, then a click elsewhere.
    gtk_widget_grab_focus(bpm); gtk_entry_set_text(GTK_ENTRY(bpm), "120");
    click("开启架子鼓");
    Check(music.View().bpm == 120 && music.View().drums, "a click loses the typed tempo");
    gtk_combo_box_set_active(GTK_COMBO_BOX(Named(window, "拍型")), 2);
    gtk_combo_box_set_active(GTK_COMBO_BOX(Named(window, "节奏型")), 1);
    gtk_combo_box_set_active(GTK_COMBO_BOX(Named(window, "当前调式")), 1);
    const auto view = music.View();
    Check(view.meter == Meter::SixEight && view.groove == Groove::Funk && view.mode == Mode::Minor, "a list does not choose");
}
void Loops(const fs::path& folder) {
    Window window(Options(folder));
    Ready(window);
    auto& music = window.Music();
    music.Edit([](Session& session, double now) { session.SetBPM(240, now); });
    const auto record = [&](std::size_t track) {
        Send(window, "Tab", true); Send(window, "Tab", false);
        Check(Wait([&] { const auto view = music.View(); return view.loops.size() == track && !view.loops.back().queued; }), "a track does not begin");
        Send(window, "KeyD", true); Send(window, "KeyD", false);
        Send(window, "Tab", true); Send(window, "Tab", false);
        Check(Wait([&] { return !music.View().recording; }), "a track does not end");
    };
    record(1);
    int one = 0, two = 0;
    Wait([] { return false; }, 100ms);
    gtk_window_get_size(GTK_WINDOW(window.Widget()), nullptr, &one);
    record(2);
    Check(Wait([&] { return Says(window, "Loop 2/2"); }), "two loops are not counted");
    gtk_window_get_size(GTK_WINDOW(window.Widget()), nullptr, &two);
    Check(two > one, "the window has no room for the second track");
    Check(!gtk_widget_get_sensitive(window.Tempo()), "the tempo can change under a loop");
    gtk_button_clicked(GTK_BUTTON(Named(window, "静音 Loop 1")));
    Check(music.View().loops[0].muted && !music.View().loops[1].muted, "mute reaches the wrong track");
    gtk_button_clicked(GTK_BUTTON(Named(window, "删除 Loop 1")));
    Check(music.View().loops.size() == 1 && !music.View().loops[0].muted, "delete reaches the wrong track");
    Check(Wait([&] { int height = 0; gtk_window_get_size(GTK_WINDOW(window.Widget()), nullptr, &height); return height < two; }), "the row of a deleted track stays");
    Check(gtk_widget_get_sensitive(window.Tempo()) == music.View().CanChangeTiming(), "the tempo field has the wrong state");
}
void SaysWhatIsWrong(const fs::path& folder) {
    auto options = Options(folder);
    options.engine.kit = folder / "none";
    {
        Window window(options);
        Ready(window);
        Check(Wait([&] { return window.Problem() == kDrumKitMissing; }), "a missing kit is not said");
    }
    options.engine.output.sink = "filesink location=" + (folder / "absent" / "x").string();
    Window window(options);
    window.Present();
    Check(Wait([&] { return window.Problem().rfind("音频启动失败：", 0) == 0; }), "a missing device is not said");
}
} // namespace

int main(int argc, char** argv) {
    if (!gtk_init_check(&argc, &argv)) { std::cerr << "no display\n"; return 1; }
    const auto folder = fs::temp_directory_path() / ("xsime-music-ui-" + std::to_string(getpid()));
    fs::create_directories(folder);
    int result = 0;
    try {
        PlaysAndReleases(folder); Controls(folder); Loops(folder); SaysWhatIsWrong(folder);
        std::cout << "music window: ok\n";
    } catch (const std::exception& error) { std::cerr << "music window: " << error.what() << "\n"; result = 1; }
    std::error_code error; fs::remove_all(folder, error);
    return result;
}
