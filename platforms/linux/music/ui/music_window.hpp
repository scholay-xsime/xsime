#pragma once
#include "music_engine.hpp"
#include <array>
#include <gtk/gtk.h>
#include <set>

namespace rimes::music {
// The 电音演奏 panel (native/macos/BufferMusicView.swift) in a window that takes
// the keyboard. The keys play only while it has the focus.
class Window {
public:
    struct Options {
        GtkApplication* application = nullptr;
        Engine::Options engine;
        std::string theme = "night";
        bool fixture = false; // shows what Display gets, no keys and no sound
    };
    explicit Window(Options options);
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    GtkWidget* Widget() const { return window_; }
    GtkWidget* Content() const { return content_; }
    GtkWidget* Tempo() const { return bpm_; }
    Engine& Music() { return *engine_; }
    void Present();
    void SetTheme(const std::string& name);
    // The screen is locked or asleep: silent until it is over.
    void Protect(bool value);
    void Display(const Snapshot& state, const std::string& problem);
    std::string Problem() const;

private:
    struct Loop {
        GtkWidget *row, *status, *timeline, *mute, *remove;
        int id = 0;
        LoopView state{};
    };
    using Change = std::function<void(Session&, double)>;
    void Build();
    GtkWidget* Tool(const char* icon, const char* title, const char* tip, std::function<void()> clicked);
    GtkWidget* Stepper(const char* name, const char* tip, std::function<void(int)> step, std::array<GtkWidget*, 2>& buttons);
    GtkWidget* Choice(const char* name, const std::vector<std::string>& titles, std::function<void(int)> chosen);
    void AddLoopRow();
    void Refresh();
    void Edit(const Change& change); // a click: changes the session and gives the keys back
    void FocusKeys();
    void CommitTempo();
    bool PopupOpen() const;
    void UpdateActive();
    void ReleaseKeys();
    bool OnKey(const GdkEventKey& event);
    void DrawKeys(cairo_t* cr, double width, double height) const;
    void DrawBeats(cairo_t* cr, double width, double height) const;
    void DrawLoop(cairo_t* cr, double width, double height, const LoopView& loop) const;
    void Text(cairo_t* cr, const std::string& text, double x, double y, double width, double height, int size, const char* color, bool centered) const;

    const Options options_;
    std::string theme_;
    std::unique_ptr<Engine> engine_;
    GtkWidget *window_ = nullptr, *content_ = nullptr, *problem_ = nullptr, *keys_ = nullptr, *beats_ = nullptr;
    GtkWidget *record_ = nullptr, *status_ = nullptr, *transpose_ = nullptr, *octave_ = nullptr, *root_ = nullptr, *chord_ = nullptr;
    GtkWidget *mode_ = nullptr, *meter_ = nullptr, *groove_ = nullptr, *bpm_ = nullptr, *drums_ = nullptr, *loops_ = nullptr;
    std::array<GtkWidget*, 2> transpose_steps_{}, octave_steps_{}, bpm_steps_{};
    std::vector<Loop> rows_;
    Snapshot state_;
    KeyRouting routing_;
    std::set<std::string, std::less<>> down_;
    bool protected_ = false, showing_ = false;
    guint refresh_ = 0, settle_ = 0;
};
} // namespace rimes::music
