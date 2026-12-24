#include "audio_output.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace std::chrono_literals;
using Output = rimes::audio::Output;
using State = Output::State;

namespace {
void Check(bool value, const std::string& message) { if (!value) throw std::runtime_error(message); }

// Never ends by itself: a missing notice must fail the test, not hang it.
template <class F> bool Wait(F ready, std::chrono::milliseconds limit = 6s) {
    const auto end = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < end) {
        while (g_main_context_iteration(nullptr, FALSE)) {}
        if (ready()) return true;
        std::this_thread::sleep_for(1ms);
    }
    return ready();
}
struct Notices {
    std::vector<State> states;
    std::string message;
    std::thread::id thread;
    Output::Changed Callback() {
        return [this](State state, const std::string& text) {
            states.push_back(state); thread = std::this_thread::get_id();
            if (state == State::Failed) message = text;
        };
    }
    bool Last(State state) const { return !states.empty() && states.back() == state; }
    long Count(State state) const { return std::count(states.begin(), states.end(), state); }
};
std::filesystem::path Scratch(const char* name) {
    return std::filesystem::temp_directory_path() / (std::string("xsime-audio-") + std::to_string(getpid()) + "-" + name);
}
std::vector<float> Captured(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(file)), {});
    std::vector<float> samples(bytes.size() / sizeof(float));
    std::copy_n(bytes.data(), samples.size() * sizeof(float), reinterpret_cast<char*>(samples.data()));
    return samples;
}

// The device receives exactly what the render function made, at its own rate.
void PlaysWhatIsRendered() {
    const auto path = Scratch("play.f32");
    Output::Options options;
    options.channels = 1;
    options.sink = "capsfilter caps=audio/x-raw,format=F32LE,rate=48000 ! identity sync=true ! filesink buffer-mode=unbuffered location=" + path.string();
    std::atomic<std::size_t> frames{0}, calls{0};
    std::size_t at = 0;
    Notices notices;
    {
        Output output(options, [&](float* samples, std::size_t count) {
            for (std::size_t i = 0; i < count; ++i) samples[i] = 0.25F * std::sin(static_cast<float>(at++ % 480) * 0.0130899694F * 5);
            frames += count; ++calls;
        }, notices.Callback());
        std::this_thread::sleep_for(50ms);
        Check(!frames.load(), "a device was opened before there was anything to play");
        output.Play();
        Check(Wait([&] { return notices.Last(State::Playing); }), "playing was not announced " + notices.message);
        Check(notices.states.front() == State::Starting, "opening was not announced first");
        Check(notices.thread == std::this_thread::get_id(), "a notice left the main context");
        const auto before = frames.load();
        const auto start = std::chrono::steady_clock::now();
        std::this_thread::sleep_for(500ms);
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        const double played = static_cast<double>(frames.load() - before) / 48'000;
        Check(played > seconds - 0.2 && played < seconds + 0.2, "sound does not run at the speed of the clock");
        Check(frames.load() / calls.load() == 240, "a render call is not 5 ms");
        output.Stop();
        Check(Wait([&] { return notices.Last(State::Idle); }), "Stop did not close the device");
        const auto stopped = frames.load();
        std::this_thread::sleep_for(50ms);
        Check(frames.load() == stopped, "sound was rendered after Stop");
    }
    const auto samples = Captured(path);
    std::filesystem::remove(path);
    Check(samples.size() > 9'600, "nothing reached the device");
    for (std::size_t i = 0; i < samples.size(); ++i)
        Check(std::fabs(samples[i] - 0.25F * std::sin(static_cast<float>(i % 480) * 0.0130899694F * 5)) < 1e-6F, "samples were changed or lost");
}
void ClosesWhenQuiet() {
    Output::Options options;
    options.idle = 150ms;
    options.sink = "fakesink sync=true";
    std::atomic<bool> loud{true};
    std::atomic<int> rendered{0};
    Notices notices;
    Output output(options, [&](float* samples, std::size_t frames) {
        ++rendered;
        if (loud) std::fill_n(samples, frames * 2, 0.1F);
    }, notices.Callback());
    output.Play();
    Check(Wait([&] { return notices.Last(State::Playing); }), "sound did not start");
    std::this_thread::sleep_for(400ms);
    Check(Wait([] { return true; }) && notices.Last(State::Playing), "the device was closed while something played");
    loud = false;
    std::this_thread::sleep_for(60ms);
    output.Play(); // starts the idle time again although nothing is heard yet
    std::this_thread::sleep_for(100ms);
    Check(Wait([] { return true; }) && notices.Last(State::Playing), "Play did not keep the device open");
    Check(Wait([&] { return notices.Last(State::Idle); }, 2s), "a silent device stayed open");
    const int before = rendered;
    std::this_thread::sleep_for(50ms);
    Check(rendered == before, "a closed device still asks for sound");
    loud = true;
    output.Play();
    Check(Wait([&] { return notices.Last(State::Playing) && rendered > before; }), "sound did not come back after the pause");
    Check(!notices.Count(State::Failed), "an ordinary pause was reported as a failure");
}
void SaysWhyThereIsNoSound() {
    for (const auto& [sink, word] : std::vector<std::pair<std::string, std::string>>{
             {"xsime-no-such-element", "组件"},
             {"filesink location=/nonexistent/xsime", "没有找到"}}) {
        Output::Options options;
        options.sink = sink; options.retry = 50ms;
        Notices notices;
        Output output(options, [](float*, std::size_t) {}, notices.Callback());
        output.Play();
        Check(Wait([&] { return notices.Last(State::Failed); }), "a missing device was not reported: " + sink);
        Check(notices.message.find(word) != std::string::npos, "wrong words for " + sink + ": " + notices.message);
        output.Play();
        Check(Wait([&] { return notices.Count(State::Failed) == 2; }), "a later sound did not try again");
    }
}
// The device goes away while it plays, and is there again for the next sound.
void SurvivesALostDevice() {
    Output::Options options;
    options.retry = 50ms;
    options.sink = "identity sync=true error-after=40 ! fakesink";
    Notices notices;
    Output output(options, [](float* samples, std::size_t frames) { std::fill_n(samples, frames * 2, 0.1F); }, notices.Callback());
    output.Play();
    Check(Wait([&] { return notices.Last(State::Failed); }), "a lost device was not noticed");
    Check(notices.Count(State::Playing) == 1 && notices.message.find("断开") != std::string::npos, "wrong words for a lost device: " + notices.message);
    output.Play();
    Check(Wait([&] { return notices.Count(State::Playing) == 2; }), "sound did not come back");
}
// Play and Stop from several threads, and the end of the owner at any moment.
void EndsAtAnyMoment() {
    for (int round = 0; round < 40; ++round) {
        Output::Options options;
        options.sink = "fakesink sync=true"; options.idle = 10ms;
        int late = 0;
        {
            Output output(options, [](float*, std::size_t) {}, [&](State, const std::string&) { ++late; });
            std::thread other([&] { for (int i = 0; i < 20; ++i) { output.Play(); if (i % 3 == 0) output.Stop(); } });
            for (int i = 0; i < 20; ++i) output.Play();
            other.join();
            std::this_thread::sleep_for(std::chrono::milliseconds(round % 7 * 3));
        }
        late = 0;
        while (g_main_context_iteration(nullptr, FALSE)) {}
        Check(!late, "a notice came after the owner was gone");
    }
}
// Without a sound server autoaudiosink itself plays into nothing and reports success.
void SaysThatNoServerRuns() {
    setenv("PULSE_SERVER", "unix:/nonexistent/xsime", 1);
    if (std::filesystem::exists("/dev/dsp")) return;
    Notices notices;
    Output output({}, [](float*, std::size_t) {}, notices.Callback());
    output.Play();
    Check(Wait([&] { return notices.Last(State::Failed); }, 12s), "a search that found no device was taken for a device");
    Check(!notices.Count(State::Playing) && notices.message.find("没有找到") != std::string::npos, "wrong words without a sound server: " + notices.message);
}
} // namespace

int main() {
    try {
        PlaysWhatIsRendered(); ClosesWhenQuiet(); SaysWhyThereIsNoSound(); SurvivesALostDevice(); EndsAtAnyMoment(); SaysThatNoServerRuns();
        std::cout << "audio output: ok\n";
    } catch (const std::exception& error) { std::cerr << "FAILED: " << error.what() << "\n"; return 1; }
}
