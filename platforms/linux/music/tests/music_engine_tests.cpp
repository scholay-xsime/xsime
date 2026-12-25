#include "music_engine.hpp"
#include "music_keys.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <glib.h>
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
        while (g_main_context_iteration(nullptr, FALSE)) {}
        if (ready()) return true;
        std::this_thread::sleep_for(1ms);
    }
    return ready();
}
void Pause(std::chrono::milliseconds time) { Wait([] { return false; }, time); }

struct Folder {
    fs::path path = fs::temp_directory_path() / ("xsime-music-" + std::to_string(getpid()));
    Folder() { fs::remove_all(path); fs::create_directories(path); }
    ~Folder() { std::error_code error; fs::remove_all(path, error); }
};
// Plays at the speed of a device into a file, so a test reads what would be heard.
struct Fixture {
    fs::path sound;
    Engine::Options options;
    explicit Fixture(const fs::path& folder, const std::string& name, const fs::path& kit = KitFolder()) : sound(folder / (name + ".f32")) {
        options.kit = kit;
        options.output.sink = "capsfilter caps=audio/x-raw,format=F32LE,channels=2,rate=48000 ! identity sync=true ! filesink buffer-mode=unbuffered location=" + sound.string();
    }
    std::size_t Size() const { std::error_code error; const auto size = fs::file_size(sound, error); return error ? 0 : static_cast<std::size_t>(size); }
    float Peak(std::size_t from = 0) const { // of the sound written since `from`
        std::ifstream file(sound, std::ios::binary);
        file.seekg(static_cast<std::streamoff>(from));
        float value = 0, peak = 0;
        while (file.read(reinterpret_cast<char*>(&value), sizeof value)) peak = std::max(peak, std::abs(value));
        return peak;
    }
};
void Start(Engine& engine) {
    engine.SetActive(true);
    Check(Wait([&] { return engine.View().ready; }), "the instrument did not start: " + engine.View().error);
}

void Keys() {
    int count = 0;
    for (unsigned code = 0; code < 512; ++code)
        if (const char* name = CodeForHardwareKey(code)) {
            ++count;
            Check(HardwareKeyForCode(name) == code, std::string("one place has two names: ") + name);
            Check(NoteKeyIndex(name).has_value() || IsControlKey(name), std::string("a key without use: ") + name);
        }
    Check(count == 45, "40 notes and 5 controls are expected, not " + std::to_string(count));
    // What X11 and Wayland report for the key right of Tab, whatever is printed on it.
    Check(std::string(CodeForHardwareKey(24)) == "KeyQ" && std::string(CodeForHardwareKey(10)) == "Digit1" &&
          std::string(CodeForHardwareKey(65)) == "Space" && std::string(CodeForHardwareKey(9)) == "Escape", "the offset of hardware codes is wrong");
    Check(!CodeForHardwareKey(37) && !CodeForHardwareKey(67), "Ctrl and F1 belong to the desktop");
}
void Kits(const fs::path& folder) {
    const auto good = LoadKit(KitFolder());
    Check(good.kit && good.problem.empty(), "the shipped kit does not load: " + good.problem);
    Check(LoadKit(folder / "none").problem == kDrumKitMissing, "a missing kit is not named");
    const auto damaged = folder / "damaged";
    fs::create_directories(damaged);
    fs::copy_file(KitFolder() / kDrumKitFile, damaged / kDrumKitFile);
    {
        std::fstream file(damaged / kDrumKitFile, std::ios::binary | std::ios::in | std::ios::out);
        file.seekp(9'000'000); file.put('\x55'); file.put('\x2a');
    }
    const auto changed = LoadKit(damaged);
    Check(!changed.kit && changed.problem.find("已损坏") != std::string::npos, "two changed bytes went unnoticed");
    fs::resize_file(damaged / kDrumKitFile, 1'000);
    Check(!LoadKit(damaged).kit, "a cut kit was taken");
    fs::resize_file(damaged / kDrumKitFile, 0);
    Check(!LoadKit(damaged).kit && !LoadKit(damaged).problem.empty(), "an empty kit was taken");
    fs::remove(damaged / kDrumKitFile); fs::create_directory(damaged / kDrumKitFile);
    Check(!LoadKit(damaged).kit && !LoadKit(damaged).problem.empty(), "a folder was taken for a kit");
}
void Notes(const fs::path& folder) {
    Fixture fixture(folder, "notes");
    Engine engine(fixture.options);
    Pause(50ms);
    Check(!fixture.Size(), "a sound device was opened before the window had the focus");
    Check(!engine.Key("KeyQ", true, false), "a key was taken without the focus");
    Start(engine);
    Check(engine.KitProblem().empty(), engine.KitProblem());
    Check(engine.Key("KeyQ", true, false) && engine.Key("KeyQ", true, true), "a note key was not taken");
    Check(engine.View().pressed.size() == 1 && engine.View().active_notes.size() == 1, "a held key plays more than one note");
    Check(Wait([&] { return fixture.Peak() > 0.02F; }), "nothing is heard");
    Check(!engine.Key("ControlLeft", true, false), "a key without use was taken");
    engine.Key("KeyQ", false, false);
    Check(engine.View().active_notes.empty(), "the note still sounds after the key");
    // Losing the focus with a key down: silent, and the device is given back.
    engine.Key("KeyA", true, false); Pause(60ms);
    engine.SetActive(false);
    Check(engine.View().pressed.empty() && engine.View().active_notes.empty(), "a note survived the loss of focus");
    Pause(300ms);
    const auto size = fixture.Size();
    Pause(200ms);
    Check(fixture.Size() == size, "the device is still played after the focus was lost");
    Start(engine);
    Check(engine.View().active_notes.empty(), "an old note came back with the focus");
    engine.Key("KeyA", true, false);
    Check(Wait([&] { return fixture.Peak() > 0.02F; }), "nothing is heard after coming back");
}
void DrumsAndLoops(const fs::path& folder) {
    Fixture fixture(folder, "loop");
    Engine engine(fixture.options);
    Start(engine);
    engine.Edit([](Session& session, double now) { session.SetBPM(240, now); session.SetMeter(Meter::ThreeFour, now); });
    Check(engine.View().bpm == 240 && !engine.Moving(), "a resting instrument keeps a clock running");
    engine.Key("Enter", true, false); engine.Key("Enter", false, false);
    Check(engine.View().drums && engine.Moving(), "Enter does not start the drummer");
    Check(Wait([&] { return engine.View().beat == 3; }), "the beat does not move without the window");
    Check(Wait([&] { return fixture.Peak() > 0.02F; }), "the drums are not heard");
    engine.Key("Enter", true, false); engine.Key("Enter", false, false);
    Check(Wait([&] { return !engine.View().drums; }), "Enter does not stop the drummer");
    // A bar is 0.75 s.
    engine.Key("Tab", true, false); engine.Key("Tab", false, false);
    Check(engine.View().recording, "Tab does not record");
    Check(Wait([&] { const auto view = engine.View(); return !view.loops.empty() && !view.loops[0].queued; }), "recording does not begin");
    engine.Key("KeyZ", true, false); Pause(150ms); engine.Key("KeyZ", false, false);
    engine.Key("Tab", true, false); engine.Key("Tab", false, false);
    Check(Wait([&] { return engine.View().looping; }), "the loop does not start");
    Pause(800ms);
    const auto from = fixture.Size();
    Check(Wait([&] { return fixture.Peak(from) > 0.02F; }), "the loop is not heard without a key");
    Check(engine.View().loops.size() == 1 && engine.View().pressed.empty(), "the loop has the wrong state");
    engine.Key("Escape", true, false);
    Check(engine.View().loops.empty() && !engine.Moving(), "Escape does not clear the loops");
}
void WithoutKit(const fs::path& folder) {
    Fixture fixture(folder, "bare", folder / "none");
    Engine engine(fixture.options);
    Start(engine);
    Check(engine.KitProblem() == kDrumKitMissing, "the missing kit is not said");
    engine.Key("Enter", true, false);
    engine.Key("KeyQ", true, false);
    Check(Wait([&] { return fixture.Peak() > 0.02F; }), "without the kit the notes are silent too");
}
void WithoutDevice(const fs::path& folder) {
    Fixture fixture(folder, "none");
    fixture.options.output.sink = "filesink location=" + (folder / "absent" / "x").string();
    fixture.options.output.retry = 50ms;
    int changes = 0;
    Engine engine(fixture.options, [&] { ++changes; });
    engine.SetActive(true);
    Check(Wait([&] { return !engine.View().error.empty(); }), "a missing device is not said");
    Check(engine.View().error.rfind("音频启动失败：", 0) == 0 && !engine.View().ready, engine.View().error);
    Check(engine.Key("KeyQ", true, false) && engine.View().active_notes.empty(), "a key without a device started a note");
    engine.Key("KeyQ", false, false);
    // The device appears: the next key opens it.
    fs::create_directories(folder / "absent");
    Pause(100ms);
    engine.Key("KeyW", true, false); engine.Key("KeyW", false, false);
    Check(Wait([&] { return engine.View().ready && engine.View().error.empty(); }), "the next key does not try the device again");
    Check(changes >= 2, "the window is not told");
}
void AfterALongPause(const fs::path& folder) {
    Fixture fixture(folder, "pause");
    fixture.options.output.idle = 200ms;
    Engine engine(fixture.options);
    Start(engine);
    engine.Key("KeyQ", true, false); Pause(100ms); engine.Key("KeyQ", false, false);
    auto last = fixture.Size();
    Check(Wait([&] { const auto now = fixture.Size(); const bool rests = now == last; last = now; Pause(150ms); return rests; }), "an unused device stays open");
    Check(engine.View().ready && engine.View().error.empty(), "the pause ended the instrument");
    engine.Key("KeyW", true, false);
    Check(Wait([&] { return fixture.Peak() > 0.02F; }), "the first note after a pause is not heard");
}
void EndsAtAnyMoment(const fs::path& folder) {
    for (int round = 0; round < 12; ++round) {
        Fixture fixture(folder, "end");
        Engine engine(fixture.options);
        engine.SetActive(true);
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(round * 17);
        for (int i = 0; std::chrono::steady_clock::now() < end; ++i) {
            const auto& key = NoteKeys()[static_cast<std::size_t>(i % 40)];
            engine.Key(key.code, true, false); engine.Key(key.code, false, false);
            if (i % 50 == 0) engine.Key("Tab", true, false), engine.Key("Tab", false, false);
            if (i % 90 == 0) { engine.SetActive(false); engine.SetActive(true); }
            g_main_context_iteration(nullptr, FALSE);
        }
    }
}
} // namespace

int main() {
    try {
        const Folder folder;
        Keys(); Kits(folder.path); Notes(folder.path); DrumsAndLoops(folder.path); WithoutKit(folder.path);
        WithoutDevice(folder.path); AfterALongPause(folder.path); EndsAtAnyMoment(folder.path);
        std::cout << "music engine: ok\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << "music engine: " << error.what() << "\n"; return 1; }
}
