#pragma once
#include "audio_output.hpp"
#include "music_kit.hpp"
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

namespace rimes::music {
// The shared session and synthesizer with a clock and a sound device. Beats and
// loops run on a thread of their own, so a busy window cannot delay them.
class Engine {
public:
    struct Options {
        std::filesystem::path kit = KitFolder();
        audio::Output::Options output = Device();
    };
    static audio::Output::Options Device();

    // `changed` runs on the GLib main context that was the default here, after
    // the device was opened, closed or lost.
    explicit Engine(Options options, std::function<void()> changed = {});
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // While the window has the keyboard and the screen is not locked. Turning it
    // off releases every note, stops the drummer and clears both loops.
    void SetActive(bool active);
    bool Key(std::string_view code, bool down, bool repeat);
    // Any other change of the session: tempo, meter, loops, drummer …
    void Edit(const std::function<void(Session&, double now)>& change);

    Snapshot View() const;
    std::string KitProblem() const; // empty until the kit was read, and when it is fine
    bool Moving() const;            // the picture changes without a key
private:
    static double Now();
    void Run();
    void Drain();
    void Prepare(std::unique_lock<std::mutex>& lock);
    void Report(audio::Output::State state, const std::string& message);

    const Options options_;
    const std::function<void()> changed_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    Session session_;
    std::unique_ptr<Synth> synth_; // set once, before the device is first opened
    std::string kit_problem_;
    bool quit_ = false, prepare_ = false;
    std::vector<float> left_, right_; // audio thread
    std::unique_ptr<audio::Output> output_;
    std::thread worker_;
};
} // namespace rimes::music
