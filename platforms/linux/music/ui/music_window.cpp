#include "music_window.hpp"
#include "desktop.hpp"
#include "music_keys.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace rimes::music {
namespace {
constexpr int kWidth = 760, kMinimumWidth = 620, kKeyHeight = 28, kKeyGap = 4, kLoopHeight = 34;
constexpr guint kFrame = 33, kPopupSettle = 250;

using Clicked = std::function<void()>;
template <class F> void Keep(GtkWidget* widget, const char* signal, GCallback handler, F action) {
    g_signal_connect_data(widget, signal, handler, new F(std::move(action)),
        +[](gpointer data, GClosure*) { delete static_cast<F*>(data); }, GConnectFlags(0));
}
const desktop::Json& Palette(const std::string& theme) {
    return desktop::Visuals().at("palettes").at(theme == "liquidGlass" ? "day" : theme);
}
// RimeThemePalette.accentForeground: black or white, whichever reads better on the accent.
std::string AccentForeground(const std::string& theme) {
    GdkRGBA accent;
    gdk_rgba_parse(&accent, Palette(theme).at("accentBlue").get<std::string>().c_str());
    const auto linear = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    const double light = 0.2126 * linear(accent.red) + 0.7152 * linear(accent.green) + 0.0722 * linear(accent.blue);
    return (light + 0.05) / 0.05 >= 1.05 / (light + 0.05) ? "#000000" : "#FFFFFF";
}
void Source(cairo_t* cr, const std::string& theme, const char* color, double alpha = 1) {
    GdkRGBA value;
    gdk_rgba_parse(&value, (std::string_view(color) == "accentForeground" ? AccentForeground(theme)
                                                                         : Palette(theme).at(color).get<std::string>()).c_str());
    value.alpha = alpha;
    gdk_cairo_set_source_rgba(cr, &value);
}
void Rounded(cairo_t* cr, double x, double y, double width, double height, double radius) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + width - radius, y + radius, radius, -G_PI / 2, 0);
    cairo_arc(cr, x + width - radius, y + height - radius, radius, 0, G_PI / 2);
    cairo_arc(cr, x + radius, y + height - radius, radius, G_PI / 2, G_PI);
    cairo_arc(cr, x + radius, y + radius, radius, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}
// Drawn in the color of the button's text, so it follows the button's state.
GtkWidget* Glyph(const std::string& name) {
    if (name == "trash") return desktop::Icon(name, 14);
    auto* area = gtk_drawing_area_new();
    gtk_widget_set_size_request(area, 14, 14);
    gtk_widget_set_valign(area, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(area, GTK_ALIGN_CENTER);
    Keep(area, "draw", G_CALLBACK(+[](GtkWidget* widget, cairo_t* cr, gpointer data) -> gboolean {
        const auto& icon = *static_cast<std::string*>(data);
        GdkRGBA color;
        auto* button = gtk_widget_get_ancestor(widget, GTK_TYPE_BUTTON);
        auto* from = button ? button : widget;
        gtk_style_context_get_color(gtk_widget_get_style_context(from), gtk_widget_get_state_flags(from), &color);
        gdk_cairo_set_source_rgba(cr, &color);
        cairo_scale(cr, gtk_widget_get_allocated_width(widget) / 14.0, gtk_widget_get_allocated_height(widget) / 14.0);
        cairo_set_line_width(cr, 1.3);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        const auto line = [cr](std::initializer_list<std::pair<double, double>> points) {
            cairo_new_sub_path(cr);
            for (const auto& [x, y] : points) cairo_line_to(cr, x, y);
        };
        if (icon == "record") {
            cairo_arc(cr, 7, 7, 5.6, 0, 2 * G_PI); cairo_stroke(cr);
            cairo_arc(cr, 7, 7, 2.8, 0, 2 * G_PI); cairo_fill(cr);
        } else if (icon == "stop") { Rounded(cr, 2.5, 2.5, 9, 9, 1.5); cairo_fill(cr); }
        else if (icon == "metronome") {
            line({{5, 1.5}, {9, 1.5}, {11.8, 12.5}, {2.2, 12.5}}); cairo_close_path(cr);
            line({{3.2, 9}, {10.8, 9}}); line({{7, 9}, {11.6, 3}}); cairo_stroke(cr);
        } else if (icon == "mute") {
            line({{1.5, 5}, {4, 5}, {7.2, 2}, {7.2, 12}, {4, 9}, {1.5, 9}}); cairo_close_path(cr);
            line({{9.4, 5.2}, {12.8, 8.8}}); line({{12.8, 5.2}, {9.4, 8.8}}); cairo_stroke(cr);
        } else { // up, down
            const double tip = icon == "up" ? 4.8 : 9.2;
            line({{3.4, 14 - tip}, {7, tip}, {10.6, 14 - tip}}); cairo_stroke(cr);
        }
        return FALSE;
    }), name);
    return area;
}
// The next two run for every picture: announce only what changed.
void Name(GtkWidget* widget, const std::string& text) {
    auto* object = gtk_widget_get_accessible(widget);
    const char* old = atk_object_get_name(object);
    if (!old || text != old) atk_object_set_name(object, text.c_str());
}
void Tip(GtkWidget* widget, const std::string& text) {
    auto* old = gtk_widget_get_tooltip_text(widget);
    if (!old || text != old) gtk_widget_set_tooltip_text(widget, text.c_str());
    g_free(old);
}
void Primary(GtkWidget* button, bool on) {
    auto* context = gtk_widget_get_style_context(button);
    if (on) gtk_style_context_add_class(context, "music-primary");
    else gtk_style_context_remove_class(context, "music-primary");
}
void Show(GtkWidget* label, const std::string& text) {
    if (text != gtk_label_get_text(GTK_LABEL(label))) gtk_label_set_text(GTK_LABEL(label), text.c_str());
}
std::string Signed(int value) { return (value < 0 ? "" : "+") + std::to_string(value); }
} // namespace

Window::Window(Options options) : options_(std::move(options)), theme_(options_.theme) {
    if (!options_.fixture) engine_ = std::make_unique<Engine>(options_.engine, [this] { Refresh(); });
    Build();
    SetTheme(options_.theme);
    if (engine_) Refresh();
}
Window::~Window() {
    if (refresh_) g_source_remove(refresh_);
    if (settle_) g_source_remove(settle_);
    g_signal_handlers_disconnect_by_data(window_, this);
    engine_.reset();
    gtk_widget_destroy(window_);
}
void Window::Present() { gtk_widget_show(window_); gtk_window_present(GTK_WINDOW(window_)); FocusKeys(); UpdateActive(); }

GtkWidget* Window::Tool(const char* icon, const char* title, const char* tip, Clicked clicked) {
    auto* button = desktop::Class(gtk_button_new(), "music-tool");
    auto* row = desktop::Row(5);
    gtk_widget_set_halign(row, GTK_ALIGN_CENTER);
    desktop::Add(row, Glyph(icon));
    if (*title) { auto* label = gtk_label_new(title); g_object_set_data(G_OBJECT(button), "title", label); desktop::Add(row, label); }
    gtk_container_add(GTK_CONTAINER(button), row);
    gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
    gtk_widget_set_focus_on_click(button, FALSE);
    gtk_widget_set_tooltip_text(button, tip);
    Keep(button, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) { (*static_cast<Clicked*>(data))(); }), std::move(clicked));
    return button;
}
GtkWidget* Window::Stepper(const char* name, const char* tip, std::function<void(int)> step, std::array<GtkWidget*, 2>& buttons) {
    auto* box = desktop::Row(1);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    for (int i : {0, 1}) {
        buttons[static_cast<std::size_t>(i)] = Tool(i ? "up" : "down", "", tip, [step, i] { step(i ? 1 : -1); });
        desktop::Class(buttons[static_cast<std::size_t>(i)], "music-step");
        Name(buttons[static_cast<std::size_t>(i)], std::string(name) + (i ? " 加" : " 减"));
        desktop::Add(box, buttons[static_cast<std::size_t>(i)]);
    }
    return box;
}
GtkWidget* Window::Choice(const char* name, const std::vector<std::string>& titles, std::function<void(int)> chosen) {
    auto* choice = gtk_combo_box_text_new();
    for (const auto& title : titles) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(choice), title.c_str());
    gtk_widget_set_focus_on_click(choice, FALSE);
    gtk_widget_set_valign(choice, GTK_ALIGN_CENTER);
    Name(choice, name);
    Keep(choice, "changed", G_CALLBACK(+[](GtkComboBox* box, gpointer data) {
        if (const int index = gtk_combo_box_get_active(box); index >= 0) (*static_cast<std::function<void(int)>*>(data))(index);
    }), std::function<void(int)>([this, chosen = std::move(chosen)](int index) { if (!showing_) chosen(index); }));
    g_signal_connect(choice, "notify::popup-shown", G_CALLBACK(+[](GObject*, GParamSpec*, gpointer data) {
        auto* self = static_cast<Window*>(data);
        if (self->PopupOpen()) { self->ReleaseKeys(); return; } // the list gets the key-ups
        // On Wayland the list is a surface of its own: the focus comes back a moment later.
        if (self->settle_) g_source_remove(self->settle_);
        self->settle_ = g_timeout_add(kPopupSettle, +[](gpointer raw) -> gboolean {
            auto* window = static_cast<Window*>(raw);
            window->settle_ = 0; window->UpdateActive(); return G_SOURCE_REMOVE;
        }, self);
        self->FocusKeys();
    }), this);
    return choice;
}
void Window::Build() {
    using namespace desktop;
    window_ = options_.application ? gtk_application_window_new(options_.application) : gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window_), "电音演奏");
    gtk_window_set_icon_name(GTK_WINDOW(window_), "rimes");
    gtk_window_set_default_size(GTK_WINDOW(window_), kWidth, -1);
    content_ = Class(Column(8), "music");
    gtk_widget_set_size_request(content_, kMinimumWidth, -1);
    gtk_container_add(GTK_CONTAINER(window_), content_);

    auto* toolbar = Row(6);
    record_ = Tool("record", "录制 Tab", "Tab 添加一轨，再按完成；第二轨对齐第一轨，最多两轨",
                   [this] { Edit([](Session& session, double now) { session.ToggleRecording(now); }); });
    Add(toolbar, record_);
    auto* stop = Tool("stop", "", "停止全部声音并清除两轨 Loop（Esc）", [this] { Edit([](Session& session, double) { session.Stop(); }); });
    Name(stop, "停止全部声音并清除两轨 Loop");
    Add(toolbar, stop);
    transpose_ = Label("移调 +0", "music-muted");
    octave_ = Label("八度 +0", "music-muted");
    gtk_widget_set_margin_start(transpose_, 8); gtk_widget_set_margin_start(octave_, 8);
    for (auto* label : {transpose_, octave_}) gtk_label_set_width_chars(GTK_LABEL(label), 8);
    Add(toolbar, transpose_);
    Add(toolbar, Stepper("移调", "移调，每步一个半音", [this](int step) {
        Edit([step](Session& session, double now) { session.SetTranspose(session.View(now).transpose + step); }); }, transpose_steps_));
    Add(toolbar, octave_);
    Add(toolbar, Stepper("八度", "升降八度，每步一个八度", [this](int step) {
        Edit([step](Session& session, double now) { session.SetOctaveShift(session.View(now).octave_shift + step); }); }, octave_steps_));
    status_ = Label("Loop 0/2", "music-muted");
    gtk_widget_set_margin_start(status_, 8);
    gtk_widget_set_tooltip_text(status_, "空格轮换加花；长按进入过渡，松开于小节末收尾");
    Add(toolbar, status_, true);
    Add(content_, toolbar);

    problem_ = Label("", "error");
    gtk_label_set_line_wrap(GTK_LABEL(problem_), TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(problem_), PANGO_ELLIPSIZE_NONE);
    gtk_widget_set_no_show_all(problem_, TRUE);
    Add(content_, problem_);

    auto* first = Row(14);
    keys_ = gtk_drawing_area_new();
    gtk_widget_set_can_focus(keys_, TRUE);
    gtk_widget_set_size_request(keys_, -1, 4 * kKeyHeight + 3 * kKeyGap);
    g_signal_connect(keys_, "draw", G_CALLBACK(+[](GtkWidget* widget, cairo_t* cr, gpointer data) -> gboolean {
        static_cast<Window*>(data)->DrawKeys(cr, gtk_widget_get_allocated_width(widget), gtk_widget_get_allocated_height(widget));
        return FALSE;
    }), this);
    Add(first, keys_, true);
    auto* harmony = Column(8);
    gtk_widget_set_size_request(harmony, 150, -1);
    gtk_widget_set_valign(harmony, GTK_ALIGN_CENTER);
    auto* key = Row(6);
    root_ = Label("C", "music-root");
    gtk_label_set_width_chars(GTK_LABEL(root_), 3);
    Add(key, root_);
    mode_ = Choice("当前调式", {Title(Mode::Major), Title(Mode::Minor)}, [this](int index) {
        Edit([index](Session& session, double) { session.SetMode(static_cast<Mode>(index)); }); });
    Add(key, mode_);
    Add(harmony, key);
    chord_ = Label("—", "music-chord");
    Add(harmony, chord_);
    Add(first, harmony);
    Add(content_, first);
    gtk_box_set_child_packing(GTK_BOX(content_), first, TRUE, TRUE, 0, GTK_PACK_START);

    Add(content_, Class(gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), "music-line"));
    auto* second = Row(6);
    beats_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(beats_, 220, 28);
    g_signal_connect(beats_, "draw", G_CALLBACK(+[](GtkWidget* widget, cairo_t* cr, gpointer data) -> gboolean {
        static_cast<Window*>(data)->DrawBeats(cr, gtk_widget_get_allocated_width(widget), gtk_widget_get_allocated_height(widget));
        return FALSE;
    }), this);
    Add(second, beats_, true);
    Add(second, Label("BPM", "music-muted"));
    bpm_ = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(bpm_), 4);
    gtk_entry_set_max_length(GTK_ENTRY(bpm_), 3);
    gtk_entry_set_alignment(GTK_ENTRY(bpm_), 0.5F);
    gtk_entry_set_input_purpose(GTK_ENTRY(bpm_), GTK_INPUT_PURPOSE_DIGITS);
    gtk_widget_set_valign(bpm_, GTK_ALIGN_CENTER);
    Name(bpm_, "BPM（四分音符每分钟）");
    g_signal_connect_swapped(bpm_, "activate", G_CALLBACK(+[](gpointer data) { static_cast<Window*>(data)->FocusKeys(); }), this);
    g_signal_connect(bpm_, "focus-out-event", G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer data) -> gboolean {
        static_cast<Window*>(data)->CommitTempo(); return FALSE;
    }), this);
    Add(second, bpm_);
    Add(second, Stepper("BPM", "40–240 BPM，四分音符计速", [this](int step) {
        Edit([step](Session& session, double now) { session.SetBPM(session.View(now).bpm + step, now); }); }, bpm_steps_));
    meter_ = Choice("拍型", {Title(Meter::ThreeFour), Title(Meter::FourFour), Title(Meter::SixEight)}, [this](int index) {
        Edit([index](Session& session, double now) { session.SetMeter(static_cast<Meter>(index), now); }); });
    Add(second, meter_);
    groove_ = Choice("节奏型", {Title(Groove::Rock), Title(Groove::Funk), Title(Groove::Shuffle), Title(Groove::HalfTime)}, [this](int index) {
        Edit([index](Session& session, double) { session.SetGroove(static_cast<Groove>(index)); }); });
    Add(second, groove_);
    drums_ = Tool("metronome", "", "Enter 开关架子鼓 · AVL Black Pearl 五层力度采样",
                  [this] { Edit([](Session& session, double now) { session.ToggleDrums(now); }); });
    Add(second, drums_);
    Add(content_, second);
    loops_ = Column(6);
    Add(content_, loops_);
    gtk_widget_show_all(content_);

    if (options_.fixture) return;
    // Handlers here run before GTK gives a key to the focused widget, and only a text field has an
    // input method: the playing keys never reach one, neither 犀术IME nor another.
    for (const char* signal : {"key-press-event", "key-release-event"})
        g_signal_connect(window_, signal, G_CALLBACK(+[](GtkWidget*, GdkEventKey* event, gpointer data) -> gboolean {
            return static_cast<Window*>(data)->OnKey(*event);
        }), this);
    g_signal_connect(window_, "button-press-event", G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer data) -> gboolean {
        static_cast<Window*>(data)->FocusKeys(); return FALSE;
    }), this);
    for (const char* signal : {"notify::is-active", "notify::visible"})
        g_signal_connect(window_, signal, G_CALLBACK(+[](GObject*, GParamSpec*, gpointer data) { static_cast<Window*>(data)->UpdateActive(); }), this);
}
void Window::SetTheme(const std::string& name) {
    theme_ = name;
    desktop::Theme(name);
    const auto color = [&](const char* key) { return Palette(name).at(key).get<std::string>(); };
    static GtkCssProvider* provider = nullptr;
    if (!provider) {
        provider = gtk_css_provider_new();
        gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    }
    const auto css = ".music { background: " + color("bufferBackground") + "; padding: 12px; }"
        ".music .music-muted { color: " + color("textMuted") + "; font-size: 12px; }"
        ".music .music-root { font-family: monospace; font-size: 15px; font-weight: 600; }"
        ".music .music-chord { font-size: 16px; font-weight: 600; } .music .error { font-size: 12px; }"
        ".music .music-line { background: " + color("border") + "; min-height: 1px; }"
        ".music .music-tool, .music combobox button { background: " + color("surfaceTertiary") + "; color: " + color("textPrimary") +
        "; border: 1px solid " + color("border") + "; border-radius: 6px; min-height: 22px; padding: 1px 8px; }"
        ".music .music-tool:hover, .music combobox button:hover { background: mix(" + color("surfaceTertiary") + ", " + color("textPrimary") + ", 0.12); }"
        ".music .music-tool label, .music combobox label, .music entry { font-size: 12px; }"
        ".music combobox arrow { color: " + color("textMuted") + "; min-width: 12px; min-height: 12px; margin-left: 6px; }"
        ".music .music-step { padding: 1px 4px; }"
        ".music .music-primary, .music .music-primary:hover { background: " + color("accentBlue") + "; color: " + AccentForeground(name) + "; border-color: " + color("accentBlue") + "; }"
        ".music .music-loop { background: alpha(" + color("textMuted") + ", 0.10); border-radius: 6px; padding: 0 6px; }"
        ".music .music-recording { color: " + color("accentText") + "; }";
    gtk_css_provider_load_from_data(provider, css.c_str(), -1, nullptr);
    gtk_widget_queue_draw(window_);
}

// The session

void Window::Edit(const Change& change) {
    FocusKeys(); // first: it takes over a tempo that is still being typed
    if (engine_) engine_->Edit(change);
    Refresh();
}
void Window::FocusKeys() { if (!options_.fixture) gtk_widget_grab_focus(keys_); }
void Window::CommitTempo() {
    if (showing_ || !engine_) return;
    const std::string text = gtk_entry_get_text(GTK_ENTRY(bpm_));
    // Full-width digits and the like restore the old tempo.
    if (!text.empty() && text.find_first_not_of("0123456789") == std::string::npos) {
        const int bpm = std::atoi(text.c_str());
        if (bpm != state_.bpm) engine_->Edit([bpm](Session& session, double now) { session.SetBPM(bpm, now); });
    }
    gtk_entry_set_text(GTK_ENTRY(bpm_), std::to_string(engine_->View().bpm).c_str());
    Refresh();
}
bool Window::PopupOpen() const {
    for (auto* choice : {mode_, meter_, groove_}) {
        gboolean shown = FALSE;
        if (choice) g_object_get(choice, "popup-shown", &shown, nullptr);
        if (shown) return true;
    }
    return false;
}
void Window::UpdateActive() {
    if (!engine_) return;
    const bool list = PopupOpen() || settle_;
    const bool active = !protected_ && gtk_widget_get_visible(window_) && (gtk_window_is_active(GTK_WINDOW(window_)) || (list && engine_->View().active));
    if (!active) { routing_.Reset(); down_.clear(); }
    engine_->SetActive(active);
    Refresh();
}
void Window::ReleaseKeys() {
    for (const auto& code : down_) engine_->Key(code, false, false);
    down_.clear(); routing_.Reset();
}
void Window::Protect(bool value) {
    if (value == protected_) return;
    protected_ = value;
    UpdateActive();
}
bool Window::OnKey(const GdkEventKey& event) {
    const bool down = event.type == GDK_KEY_PRESS;
    const bool editing = gtk_widget_has_focus(bpm_);
    if (down && editing && event.keyval == GDK_KEY_Escape) {
        gtk_entry_set_text(GTK_ENTRY(bpm_), std::to_string(state_.bpm).c_str());
        FocusKeys(); return true;
    }
    const char* code = CodeForHardwareKey(event.hardware_keycode);
    if (!code || !engine_) return false;
    auto state = static_cast<GdkModifierType>(event.state);
    gdk_keymap_add_virtual_modifiers(gdk_keymap_get_for_display(gtk_widget_get_display(window_)), &state);
    const bool shortcut = state & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_SUPER_MASK | GDK_META_MASK | GDK_HYPER_MASK);
    if (!routing_.ShouldConsume(code, down, shortcut, editing)) return false;
    // A held key arrives as more presses without a release.
    const bool repeat = down && !down_.emplace(code).second;
    if (!down) down_.erase(code);
    engine_->Key(code, down, repeat);
    if (!repeat) Refresh();
    return true;
}

// The picture

void Window::Refresh() {
    if (!engine_) return;
    Display(engine_->View(), engine_->KitProblem());
    if (engine_->Moving() && !refresh_)
        refresh_ = g_timeout_add(kFrame, +[](gpointer data) -> gboolean {
            auto* self = static_cast<Window*>(data);
            const bool moving = self->engine_->Moving();
            if (!moving) self->refresh_ = 0;
            self->Display(self->engine_->View(), self->engine_->KitProblem());
            return moving;
        }, this);
}
std::string Window::Problem() const { return gtk_widget_get_visible(problem_) ? gtk_label_get_text(GTK_LABEL(problem_)) : ""; }
void Window::AddLoopRow() {
    using namespace desktop;
    Loop loop{};
    const auto index = rows_.size();
    loop.row = Class(Row(8), "music-loop");
    gtk_widget_set_size_request(loop.row, -1, kLoopHeight);
    loop.status = Label("", "music-muted");
    gtk_label_set_width_chars(GTK_LABEL(loop.status), 14);
    Add(loop.row, loop.status);
    loop.timeline = gtk_drawing_area_new();
    Add(loop.row, loop.timeline, true);
    loop.mute = Tool("mute", "", "", [this, index] { Edit([id = rows_[index].id](Session& session, double) { session.ToggleMute(id); }); });
    loop.remove = Tool("trash", "", "", [this, index] { Edit([id = rows_[index].id](Session& session, double) { session.RemoveTrack(id); }); });
    Add(loop.row, loop.mute); Add(loop.row, loop.remove);
    Keep(loop.timeline, "draw", G_CALLBACK(+[](GtkWidget* widget, cairo_t* cr, gpointer data) -> gboolean {
        (*static_cast<std::function<void(cairo_t*, double, double)>*>(data))(cr, gtk_widget_get_allocated_width(widget), gtk_widget_get_allocated_height(widget));
        return FALSE;
    }), std::function<void(cairo_t*, double, double)>([this, index](cairo_t* cr, double width, double height) {
        DrawLoop(cr, width, height, rows_[index].state);
    }));
    Add(loops_, loop.row);
    gtk_widget_show_all(loop.row);
    rows_.push_back(loop);
}
void Window::Display(const Snapshot& state, const std::string& problem) {
    showing_ = true;
    state_ = state;
    const auto& text = state.error.empty() ? problem : state.error;
    Show(problem_, text);
    gtk_widget_set_visible(problem_, !text.empty());
    Show(root_, state.root_name);
    Show(chord_, state.Chord());
    Name(chord_, "当前和弦：" + state.Chord());
    Show(transpose_, "移调 " + Signed(state.transpose));
    Show(octave_, "八度 " + Signed(state.octave_shift));
    // The highest key is 52: stay inside MIDI's 0…127, as SetTranspose does.
    const int shift = state.transpose + state.octave_shift * 12;
    gtk_widget_set_sensitive(transpose_steps_[0], shift - 1 >= -28);
    gtk_widget_set_sensitive(transpose_steps_[1], shift + 1 <= 127 - 52);
    gtk_widget_set_sensitive(octave_steps_[0], shift - 12 >= -28);
    gtk_widget_set_sensitive(octave_steps_[1], shift + 12 <= 127 - 52);
    gtk_combo_box_set_active(GTK_COMBO_BOX(mode_), static_cast<int>(state.mode));
    gtk_combo_box_set_active(GTK_COMBO_BOX(meter_), static_cast<int>(state.meter));
    gtk_combo_box_set_active(GTK_COMBO_BOX(groove_), static_cast<int>(state.groove));

    const bool timing = state.CanChangeTiming();
    if (!gtk_widget_has_focus(bpm_)) {
        const auto bpm = std::to_string(state.bpm);
        if (bpm != gtk_entry_get_text(GTK_ENTRY(bpm_))) gtk_entry_set_text(GTK_ENTRY(bpm_), bpm.c_str());
    }
    for (auto* widget : {bpm_, meter_}) gtk_widget_set_sensitive(widget, timing);
    gtk_widget_set_sensitive(bpm_steps_[0], timing && state.bpm > Session::kMinimumBPM);
    gtk_widget_set_sensitive(bpm_steps_[1], timing && state.bpm < Session::kMaximumBPM);
    Tip(bpm_, timing ? "40–240 BPM，四分音符计速" : "停止 Loop 后可调整速度与拍型");
    Primary(drums_, state.drums);
    Name(drums_, state.drums ? "关闭架子鼓" : "开启架子鼓");

    Show(static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(record_), "title")), state.recording ? "完成 Tab" : "录制 Tab");
    gtk_widget_set_sensitive(record_, (!state.active || state.ready) && state.CanAddLoop());
    Primary(record_, state.recording);
    Show(status_, !state.fill_title.empty() ? state.fill_title
        : state.recording ? (!state.loops.empty() && state.loops.back().queued ? "等待小节 · 待录" : "录制中")
        : "Loop " + std::to_string(state.loops.size()) + "/2");

    while (rows_.size() < state.loops.size()) AddLoopRow();
    if (rows_.size() > state.loops.size()) {
        while (rows_.size() > state.loops.size()) { gtk_widget_destroy(rows_.back().row); rows_.pop_back(); }
        // The window gives back the height of the removed row, at the width people chose.
        int width = 0;
        gtk_window_get_size(GTK_WINDOW(window_), &width, nullptr);
        if (gtk_widget_get_visible(window_)) gtk_window_resize(GTK_WINDOW(window_), std::max(width, kMinimumWidth), 1);
    }
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        auto& row = rows_[i];
        row.state = state.loops[i]; row.id = row.state.id;
        const auto number = std::to_string(i + 1);
        Show(row.status, "L" + number + " · " + (row.state.queued ? "待录/待播" : row.state.recording ? "录制"
            : row.state.muted ? "静音" : std::to_string(row.state.bars) + " 小节"));
        auto* style = gtk_widget_get_style_context(row.status);
        (row.state.recording ? gtk_style_context_add_class : gtk_style_context_remove_class)(style, "music-recording");
        gtk_widget_set_sensitive(row.mute, !row.state.recording);
        gtk_widget_set_sensitive(row.remove, !row.state.recording && !state.recording);
        Primary(row.mute, row.state.muted);
        const auto mute = (row.state.muted ? "恢复 Loop " : "静音 Loop ") + number, remove = "删除 Loop " + number;
        Name(row.mute, mute); Name(row.remove, remove);
        Tip(row.mute, mute); Tip(row.remove, remove);
        gtk_widget_queue_draw(row.timeline);
    }
    Name(keys_, "四弦贝斯排列，每排 10 键，共 40 键，当前按下 " + std::to_string(state.pressed.size()) + " 键");
    gtk_widget_queue_draw(keys_);
    gtk_widget_queue_draw(beats_);
    showing_ = false;
}
void Window::Text(cairo_t* cr, const std::string& text, double x, double y, double width, double height, int size, const char* color, bool centered) const {
    auto* layout = gtk_widget_create_pango_layout(content_, text.c_str());
    auto* font = pango_font_description_copy(pango_context_get_font_description(gtk_widget_get_pango_context(content_)));
    pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
    pango_font_description_set_weight(font, PANGO_WEIGHT_MEDIUM);
    pango_layout_set_font_description(layout, font);
    pango_font_description_free(font);
    pango_layout_set_width(layout, static_cast<int>(width * PANGO_SCALE));
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_alignment(layout, centered ? PANGO_ALIGN_CENTER : PANGO_ALIGN_LEFT);
    int lines = 0;
    pango_layout_get_pixel_size(layout, nullptr, &lines);
    Source(cr, theme_, color);
    cairo_move_to(cr, x, y + (height - lines) / 2);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
}
void Window::DrawKeys(cairo_t* cr, double width, double height) const {
    constexpr double label = 34;
    const double key_width = (width - label - 9 * kKeyGap) / 10, key_height = (height - 3 * kKeyGap) / 4;
    const int shift = state_.transpose + state_.octave_shift * 12;
    const auto& keys = NoteKeys();
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const auto& key = keys[i];
        const double x = label + key.fret * (key_width + kKeyGap), y = key.row * (key_height + kKeyGap);
        if (!key.fret) Text(cr, std::to_string(key.row + 1) + " " + NoteName(key.note + shift), 0, y, label - 4, key_height, 11, "textMuted", false);
        const auto pressed = state_.pressed.find(i);
        Rounded(cr, x + 0.5, y + 0.5, key_width - 1, key_height - 1, 5);
        if (pressed == state_.pressed.end()) Source(cr, theme_, "textMuted", 0.10); else Source(cr, theme_, "accentBlue");
        cairo_fill_preserve(cr);
        Source(cr, theme_, "textMuted", 0.22);
        cairo_set_line_width(cr, 1);
        cairo_stroke(cr);
        if (pressed != state_.pressed.end())
            Text(cr, Solfege(pressed->second, 60 + shift, state_.mode), x, y, key_width, key_height, 13, "accentForeground", true);
    }
}
void Window::DrawBeats(cairo_t* cr, double width, double height) const {
    constexpr double start = 24, gap = 5;
    const int count = BeatsPerBar(state_.meter);
    const double box = std::min(44.0, (width - start - (count - 1) * gap) / count), side = std::min(24.0, height);
    Text(cr, state_.groove_section ? "B" : "A", 0, 0, start - 4, height, 12, "textMuted", false);
    const bool running = state_.drums || state_.looping || state_.recording || !state_.fill_title.empty();
    for (int i = 0; i < count; ++i) {
        const double x = start + i * (box + gap), y = (height - side) / 2;
        const bool active = running && state_.beat == i + 1;
        Rounded(cr, x, y, box, side, 5);
        if (active) Source(cr, theme_, "accentBlue"); else Source(cr, theme_, "textMuted", 0.13);
        cairo_fill(cr);
        Text(cr, std::to_string(i + 1), x, y, box, side, 12, active ? "accentForeground" : "textMuted", true);
    }
}
void Window::DrawLoop(cairo_t* cr, double width, double height, const LoopView& loop) const {
    const double bin = width / 32, middle = height / 2;
    for (std::size_t i = 0; i < loop.activity.size() && i < 32; ++i) {
        const int value = loop.activity[i];
        const double tall = value == 0 ? 2 : std::min(22.0, 5 + value * 3.5);
        if (loop.muted) Source(cr, theme_, "textMuted"); else Source(cr, theme_, "accentBlue", 0.6);
        cairo_rectangle(cr, static_cast<double>(i) * bin, middle - tall / 2, std::max(1.0, bin - 2), tall);
        cairo_fill(cr);
    }
    if (loop.queued) return;
    Source(cr, theme_, "textPrimary");
    cairo_rectangle(cr, std::min(width - 1, width * loop.progress), middle - 12, 1, 24);
    cairo_fill(cr);
}
} // namespace rimes::music
