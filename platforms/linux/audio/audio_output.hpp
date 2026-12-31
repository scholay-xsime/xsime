#pragma once
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>

namespace rimes::audio {
// Plays what a render function produces on the default sound device. Opening,
// closing and watching the device happen on threads of this class: no call here
// waits for the sound server, so a window or an input method can use it.
class Output {
public:
    enum class State {
        Idle,     // no device open
        Starting, // opening the device
        Playing,
        Failed    // no device open; the message says why in words for people
    };
    // Fills `frames` interleaved frames of -1…1. Runs on the audio thread: no
    // locks, no allocation. While no device is open it is not called.
    using Render = std::function<void(float* samples, std::size_t frames)>;
    // Runs on the GLib main context that was the default when Output was made.
    using Changed = std::function<void(State state, const std::string& message)>;
    struct Options {
        unsigned rate = 48'000, channels = 2;
        std::chrono::milliseconds buffer{25}, block{5}; // device buffer and one render call
        std::chrono::milliseconds idle{20'000};         // silence after which the device is closed
        std::chrono::milliseconds retry{1'000};         // pause after a failure
        std::string sink = "autoaudiosink";             // GStreamer description; tests put their own
    };
    static constexpr float kSilence = 1e-5F; // below -100 dB

    Output(Options options, Render render, Changed changed = {});
    ~Output();
    Output(const Output&) = delete;
    Output& operator=(const Output&) = delete;

    // Call it for every sound that is to be heard: it opens the device when none
    // is open and starts the idle time again. Any thread, never blocks.
    void Play();
    // Closes the device now. Any thread, never blocks.
    void Stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace rimes::audio
