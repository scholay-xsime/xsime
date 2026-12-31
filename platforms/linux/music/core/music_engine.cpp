#include "music_engine.hpp"
#include <algorithm>
#include <chrono>

namespace rimes::music {
using State = audio::Output::State;

audio::Output::Options Engine::Device() {
    audio::Output::Options options;
    // Long enough to think between two phrases without losing the attack of the next note.
    options.idle = std::chrono::minutes(1);
    return options;
}
Engine::Engine(Options options, std::function<void()> changed)
    : options_(std::move(options)), changed_(std::move(changed)) {
    const auto block = static_cast<std::size_t>(options_.output.rate) * static_cast<std::size_t>(options_.output.block.count()) / 1'000 + 1;
    left_.resize(block); right_.resize(block);
    auto device = options_.output;
    device.channels = 2;
    output_ = std::make_unique<audio::Output>(device, [this](float* samples, std::size_t frames) {
        frames = std::min(frames, left_.size());
        synth_->Render(left_.data(), right_.data(), frames);
        for (std::size_t i = 0; i < frames; ++i) { samples[2 * i] = left_[i]; samples[2 * i + 1] = right_[i]; }
    }, [this](State state, const std::string& message) { Report(state, message); });
    worker_ = std::thread([this] { Run(); });
}
Engine::~Engine() {
    { const std::lock_guard lock(mutex_); quit_ = true; }
    wake_.notify_all();
    worker_.join();
    output_.reset(); // renders from the members above until here
}
double Engine::Now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
void Engine::Report(State state, const std::string& message) {
    {
        const std::lock_guard lock(mutex_);
        if (state == State::Playing) session_.AudioReady(Now());
        else if (state == State::Failed) {
            // What was sounding is gone with the device; do not resume in the middle of a loop.
            session_.Stop();
            Drain();
            session_.AudioFailed(message);
        }
    }
    wake_.notify_all();
    if (changed_) changed_();
}
void Engine::Drain() {
    for (const auto& event : session_.TakeEvents()) {
        if (event.kind == Event::Kind::Start) {
            prepare_ = true; // the worker reads the kit first, then opens the device
            continue;
        }
        if (event.kind == Event::Kind::Stop) { prepare_ = false; output_->Stop(); }
        if (!synth_) continue;
        synth_->Post(event);
        // The device may have been closed in a long pause.
        if (event.kind == Event::Kind::NoteOn || event.kind == Event::Kind::Drum) output_->Play();
    }
}
void Engine::Prepare(std::unique_lock<std::mutex>& lock) {
    if (!synth_) {
        lock.unlock();
        auto loaded = LoadKit(options_.kit);
        auto synth = std::make_unique<Synth>(options_.output.rate, std::move(loaded.kit));
        lock.lock();
        synth_ = std::move(synth);
        kit_problem_ = std::move(loaded.problem);
    }
    if (std::exchange(prepare_, false)) output_->Play();
}
void Engine::Run() {
    std::unique_lock lock(mutex_);
    auto next = std::chrono::steady_clock::now();
    const auto step = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(Session::kTimerInterval));
    while (!quit_) {
        if (prepare_) { Prepare(lock); continue; }
        if (!session_.NeedsTimer()) {
            wake_.wait(lock, [this] { return quit_ || prepare_ || session_.NeedsTimer(); });
            next = std::chrono::steady_clock::now();
            continue;
        }
        session_.Advance(Now());
        Drain();
        next = std::max(next + step, std::chrono::steady_clock::now());
        wake_.wait_until(lock, next, [this] { return quit_ || prepare_; });
    }
}
void Engine::SetActive(bool active) {
    { const std::lock_guard lock(mutex_); session_.SetActive(active); Drain(); }
    wake_.notify_all();
}
bool Engine::Key(std::string_view code, bool down, bool repeat) {
    bool taken = false;
    {
        const std::lock_guard lock(mutex_);
        taken = session_.Key(code, down, repeat, Now());
        Drain();
        // After a failure the next key tries the device again.
        if (taken && down && !repeat && synth_ && !session_.View(Now()).error.empty()) output_->Play();
    }
    wake_.notify_all();
    return taken;
}
void Engine::Edit(const std::function<void(Session&, double)>& change) {
    { const std::lock_guard lock(mutex_); change(session_, Now()); Drain(); }
    wake_.notify_all();
}
Snapshot Engine::View() const { const std::lock_guard lock(mutex_); return session_.View(Now()); }
std::string Engine::KitProblem() const { const std::lock_guard lock(mutex_); return kit_problem_; }
bool Engine::Moving() const { const std::lock_guard lock(mutex_); return session_.NeedsTimer(); }
} // namespace rimes::music
